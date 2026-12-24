// BIOS PS2 của Game Center: kernel phía EE (luồng, semaphore, ngắt, bảng syscall).
// Mã do dự án tự viết, không dùng mã của Sony. Số hiệu syscall và bố cục các struct tham số là giao diện
// công khai mà mọi game PS2 dùng (xem tài liệu ps2sdk), phải giữ đúng để game chạy được.
#include "ee_hw.h"
#include "ee_kernel.h"

#define MAX_THREADS 256
#define MAX_SEMAS 256
#define MAX_HANDLERS 128
#define IDLE_PRIORITY 128
#define PRIORITY_COUNT 129 // 0..127 cho game (0 cao nhất), 128 cho luồng rỗi
#define RAM_SIZE 0x02000000u

enum
{
	THS_RUN = 0x01,
	THS_READY = 0x02,
	THS_WAIT = 0x04,
	THS_SUSPEND = 0x08,
	THS_DORMANT = 0x10,
};

enum
{
	WAIT_NONE = 0,
	WAIT_SLEEP = 1,
	WAIT_SEMA = 2,
};

typedef struct Thread
{
	Frame frame;
	struct Thread* next;
	struct Thread* prev;
	u32 used;
	s32 status;
	u32 func;
	u32 stack;
	u32 stackSize;
	u32 gp;
	s32 initPriority;
	s32 priority;
	u32 attr;
	u32 option;
	s32 waitType;
	s32 waitId;
	s32 wakeupCount;
} __attribute__((aligned(16))) Thread;

typedef struct
{
	Thread* head;
	Thread* tail;
} Queue;

typedef struct
{
	u32 used;
	s32 count;
	s32 maxCount;
	s32 initCount;
	u32 attr;
	u32 option;
	s32 waitThreads;
	Queue waiters;
} Sema;

// Một hàm xử lý ngắt do game đăng ký; các hàm cùng nguyên nhân ngắt nối thành danh sách
typedef struct Handler
{
	u32 used;
	u32 func;
	u32 gp;
	u32 arg;
	struct Handler* next;
} Handler;

// Struct tham số của game (giao diện công khai)
typedef struct
{
	s32 status;
	u32 func;
	u32 stack;
	s32 stackSize;
	u32 gp;
	s32 initPriority;
	s32 currentPriority;
	u32 attr;
	u32 option;
	u32 waitType;
	u32 waitId;
	u32 wakeupCount;
} ThreadParam;

typedef struct
{
	s32 count;
	s32 maxCount;
	s32 initCount;
	s32 waitThreads;
	u32 attr;
	u32 option;
} SemaParam;

static Thread g_threads[MAX_THREADS];
static Sema g_semas[MAX_SEMAS];
static Handler g_handlers[MAX_HANDLERS];
static Handler* g_intcHandlers[16];
static Handler* g_dmacHandlers[16];
static Queue g_ready[PRIORITY_COUNT];
static Thread* g_current;
static u32 g_heapEnd;
static u32 g_gsImr;
static u32 g_vsyncFlag1;
static u32 g_vsyncFlag2;
static u32 g_intcEnabled; // các ngắt INTC mà game đã bật bằng EnableIntc
#define KERNEL_INTC (1u << INTC_VBLANK_START) // ngắt kernel luôn nhận (nhịp tim gỡ lỗi)
static u32 g_unknownLogged[8];
static u32 g_osdConfig = 0x00010000; // thiết lập của máy: ngôn ngữ tiếng Anh, màn hình 4:3
static u32 g_syscallCount[0x100]; // thống kê gỡ lỗi: số lần gọi từng syscall
static u32 g_rpcLast[4]; // gỡ lỗi: lời gọi RPC gần nhất (client, số hàm, địa chỉ nhận, cỡ nhận)
static u32 g_rpcCalls;
static u32 g_intcCount[16]; // gỡ lỗi: số lần mỗi nguồn ngắt INTC xảy ra
static u32 g_dmacCount[16];
static u32 g_customSyscalls[0x100]; // hàm do game cài bằng SetSyscall, 0 = không có
static u8 g_idleStack[1024] __attribute__((aligned(16)));

// Tham số dòng lệnh của chương trình đang chạy (ExecPS2 chép vào, InitMainThread trao lại cho crt0 của game)
#define EXEC_MAX_ARGS 16
static s32 g_execArgc;
static u32 g_execArgOffsets[EXEC_MAX_ARGS];
static char g_execArgText[256];

extern u8 _data_rom[], _data_start[], _data_end[], _bss_start[], _bss_end[];

#define ARG(f, n) ((f)->gpr[REG_A0 + (n)].w[0])

// ---- Tiện ích ----

static void setReg(Frame* f, int reg, u32 value)
{
	u32 sign = (value & 0x80000000u) ? 0xFFFFFFFFu : 0;
	f->gpr[reg].w[0] = value;
	f->gpr[reg].w[1] = sign;
	f->gpr[reg].w[2] = 0;
	f->gpr[reg].w[3] = 0;
}

static void setResult(Frame* f, s32 value)
{
	setReg(f, REG_V0, (u32)value);
}

static void queuePush(Queue* q, Thread* t)
{
	t->next = 0;
	t->prev = q->tail;
	if(q->tail)
		q->tail->next = t;
	else
		q->head = t;
	q->tail = t;
}

static void queueRemove(Queue* q, Thread* t)
{
	if(t->prev)
		t->prev->next = t->next;
	else
		q->head = t->next;
	if(t->next)
		t->next->prev = t->prev;
	else
		q->tail = t->prev;
	t->next = t->prev = 0;
}

static s32 threadId(Thread* t)
{
	return (s32)(t - g_threads);
}

// id 0 nghĩa là luồng đang chạy; trả về 0 nếu id không hợp lệ
static Thread* threadFromId(u32 id)
{
	if(id == 0) return g_current;
	if(id >= MAX_THREADS || !g_threads[id].used) return 0;
	return &g_threads[id];
}

static void makeReady(Thread* t)
{
	t->status = THS_READY;
	t->waitType = WAIT_NONE;
	queuePush(&g_ready[t->priority], t);
}

// Luồng đang chạy vẫn nằm trong hàng sẵn sàng; gỡ ra khi nó chờ, bị treo hoặc kết thúc
static void unready(Thread* t)
{
	queueRemove(&g_ready[t->priority], t);
}

// Thôi chờ: sẵn sàng trở lại, trừ khi đang bị treo
static void releaseWait(Thread* t)
{
	if(t->status & THS_SUSPEND)
	{
		t->status = THS_SUSPEND;
		t->waitType = WAIT_NONE;
	}
	else
		makeReady(t);
}

// Chọn luồng sẵn sàng có độ ưu tiên cao nhất làm luồng chạy
static void schedule(void)
{
	for(int priority = 0; priority < PRIORITY_COUNT; priority++)
	{
		Thread* next = g_ready[priority].head;
		if(!next) continue;
		if(next != g_current)
		{
			if(g_current->status == THS_RUN) g_current->status = THS_READY;
			g_current = next;
		}
		next->status = THS_RUN;
		g_frame = &next->frame;
		return;
	}
}

static void clearFrame(Frame* f)
{
	u32* words = (u32*)f;
	for(u32 i = 0; i < sizeof(Frame) / 4; i++) words[i] = 0;
}

// Chuẩn bị ngữ cảnh để luồng bắt đầu chạy từ đầu hàm của nó
static void resetThread(Thread* t, u32 arg)
{
	clearFrame(&t->frame);
	t->frame.epc = t->func;
	t->frame.status = SR_USER;
	t->frame.fcr31 = 0x01000001;
	setReg(&t->frame, REG_SP, (t->stack + t->stackSize - 0x20) & ~15u);
	setReg(&t->frame, REG_GP, t->gp);
	setReg(&t->frame, REG_RA, (u32)ee_thread_exit_stub);
	setReg(&t->frame, REG_A0, arg);
	t->priority = t->initPriority;
	t->wakeupCount = 0;
	t->waitType = WAIT_NONE;
}

// Gỡ lỗi: vòng nhớ 24 syscall gần nhất (số hiệu có dấu, luồng, nơi gọi, độ sâu lồng)
#define TRACE_SIZE 24
static u32 g_trace[TRACE_SIZE][4];
static u32 g_traceNext;

static void fatal(const char* what, Frame* f, u32 cause)
{
	bootPrint("KERNEL EE DUNG: ");
	bootPrint(what);
	bootPrint(" cause=");
	bootPrintHex(cause);
	bootPrint(" epc=");
	bootPrintHex(f->epc);
	bootPrint(" ra=");
	bootPrintHex(f->gpr[REG_RA].w[0]);
	bootPrint(" v1=");
	bootPrintHex(f->gpr[REG_V1].w[0]);
	bootPrint(" sp=");
	bootPrintHex(f->gpr[REG_SP].w[0]);
	bootPrint(" luong=");
	bootPrintDec(g_current ? (s32)(g_current - g_threads) : -1);
	bootPrint(" ham=");
	bootPrintHex(g_current ? g_current->func : 0);
	bootPrint(" long=");
	bootPrintDec((s32)g_nest);
	bootPrint(" khung=");
	bootPrintHex((u32)f);
	if(g_current)
	{
		bootPrint(" ngan xep luong=");
		bootPrintHex(g_current->stack);
		bootPrint("+");
		bootPrintHex(g_current->stackSize);
		bootPrint(" uu tien=");
		bootPrintDec(g_current->priority);
	}
	bootPrint("\nkernel: thanh ghi:");
	for(u32 i = 0; i < 32; i++)
	{
		bootPrint(" ");
		bootPrintHex(f->gpr[i].w[0]);
	}
	bootPrint(" status=");
	bootPrintHex(f->status);
	bootPrint("\nkernel: syscall gan nhat (so@luong:noi goi/long):");
	for(u32 i = 0; i < TRACE_SIZE; i++)
	{
		const u32* entry = g_trace[(g_traceNext + i) % TRACE_SIZE];
		bootPrint(" ");
		bootPrintHex(entry[0]);
		bootPrint("@");
		bootPrintDec((s32)entry[1]);
		bootPrint(":");
		bootPrintHex(entry[2]);
		bootPrint("/");
		bootPrintDec((s32)entry[3]);
	}
	bootPrint("\n");
	for(;;)
	{
	}
}

// ---- Luồng ----

static void sysCreateThread(Frame* f)
{
	const ThreadParam* param = (const ThreadParam*)ARG(f, 0);
	if(param->initPriority < 0 || param->initPriority >= IDLE_PRIORITY)
	{
		setResult(f, -1);
		return;
	}
	for(u32 id = 1; id < MAX_THREADS; id++)
	{
		Thread* t = &g_threads[id];
		if(t->used) continue;
		t->used = 1;
		t->status = THS_DORMANT;
		t->func = param->func;
		t->stack = param->stack;
		t->stackSize = (u32)param->stackSize;
		t->gp = param->gp;
		t->initPriority = param->initPriority;
		t->priority = param->initPriority;
		t->attr = param->attr;
		t->option = param->option;
		t->waitType = WAIT_NONE;
		t->wakeupCount = 0;
		setResult(f, (s32)id);
		return;
	}
	setResult(f, -1);
}

static void sysDeleteThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || t->status != THS_DORMANT)
	{
		setResult(f, -1);
		return;
	}
	t->used = 0;
	setResult(f, threadId(t));
}

static void sysStartThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || t->status != THS_DORMANT)
	{
		setResult(f, -1);
		return;
	}
	resetThread(t, ARG(f, 1));
	makeReady(t);
	setResult(f, threadId(t));
}

static void sysExitThread(Frame* f)
{
	unready(g_current);
	g_current->status = THS_DORMANT;
}

static void sysExitDeleteThread(Frame* f)
{
	unready(g_current);
	g_current->status = THS_DORMANT;
	g_current->used = 0;
}

// Gỡ một luồng khỏi hàng nó đang nằm (sẵn sàng hoặc chờ semaphore)
static void detachThread(Thread* t)
{
	if(t->status == THS_READY || t->status == THS_RUN)
		unready(t);
	else if((t->status & THS_WAIT) && t->waitType == WAIT_SEMA)
	{
		Sema* sema = &g_semas[t->waitId];
		queueRemove(&sema->waiters, t);
		sema->waitThreads--;
	}
}

static void sysTerminateThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || t->status == THS_DORMANT)
	{
		setResult(f, -1);
		return;
	}
	detachThread(t);
	t->status = THS_DORMANT;
	setResult(f, threadId(t));
}

static void sysChangeThreadPriority(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	s32 priority = (s32)ARG(f, 1);
	if(!t || priority < 0 || priority >= IDLE_PRIORITY || t->status == THS_DORMANT)
	{
		setResult(f, -1);
		return;
	}
	s32 old = t->priority;
	if(t->status == THS_READY || t->status == THS_RUN)
	{
		unready(t);
		t->priority = priority;
		queuePush(&g_ready[priority], t);
	}
	else
		t->priority = priority;
	setResult(f, old);
}

static void sysRotateThreadReadyQueue(Frame* f)
{
	s32 priority = (s32)ARG(f, 0);
	if(priority < 0 || priority >= IDLE_PRIORITY)
	{
		setResult(f, -1);
		return;
	}
	Thread* head = g_ready[priority].head;
	if(head && head->next)
	{
		queueRemove(&g_ready[priority], head);
		queuePush(&g_ready[priority], head);
		if(head == g_current) head->status = THS_READY;
	}
	setResult(f, priority);
}

static void sysReleaseWaitThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || !(t->status & THS_WAIT))
	{
		setResult(f, -1);
		return;
	}
	detachThread(t);
	setResult(&t->frame, -1);
	releaseWait(t);
	setResult(f, threadId(t));
}

static void sysGetThreadId(Frame* f)
{
	setResult(f, threadId(g_current));
}

static void sysReferThreadStatus(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	ThreadParam* out = (ThreadParam*)ARG(f, 1);
	if(!t)
	{
		setResult(f, -1);
		return;
	}
	if(out)
	{
		out->status = t->status;
		out->func = t->func;
		out->stack = t->stack;
		out->stackSize = (s32)t->stackSize;
		out->gp = t->gp;
		out->initPriority = t->initPriority;
		out->currentPriority = t->priority;
		out->attr = t->attr;
		out->option = t->option;
		out->waitType = (u32)t->waitType;
		out->waitId = (u32)t->waitId;
		out->wakeupCount = (u32)t->wakeupCount;
	}
	setResult(f, t->status);
}

static void sysSleepThread(Frame* f)
{
	Thread* t = g_current;
	setResult(f, threadId(t));
	if(t->wakeupCount > 0)
	{
		t->wakeupCount--;
		return;
	}
	unready(t);
	t->status = THS_WAIT;
	t->waitType = WAIT_SLEEP;
	t->waitId = 0;
}

static void sysWakeupThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || t->status == THS_DORMANT)
	{
		setResult(f, -1);
		return;
	}
	if((t->status & THS_WAIT) && t->waitType == WAIT_SLEEP)
		releaseWait(t);
	else
		t->wakeupCount++;
	setResult(f, threadId(t));
}

static void sysCancelWakeupThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t)
	{
		setResult(f, -1);
		return;
	}
	setResult(f, t->wakeupCount);
	t->wakeupCount = 0;
}

static void sysSuspendThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || t->status == THS_DORMANT || (t->status & THS_SUSPEND))
	{
		setResult(f, -1);
		return;
	}
	if(t->status & THS_WAIT)
		t->status = THS_WAIT | THS_SUSPEND;
	else
	{
		unready(t);
		t->status = THS_SUSPEND;
	}
	setResult(f, threadId(t));
}

static void sysResumeThread(Frame* f)
{
	Thread* t = threadFromId(ARG(f, 0));
	if(!t || t == g_current || !(t->status & THS_SUSPEND))
	{
		setResult(f, -1);
		return;
	}
	if(t->status & THS_WAIT)
		t->status = THS_WAIT;
	else
		makeReady(t);
	setResult(f, threadId(t));
}

// InitMainThread(gp, stack, stackSize, args, root): crt0 của game gọi để khai báo ngăn xếp của luồng chính.
// Trả về đỉnh ngăn xếp. stack == -1 nghĩa là đặt ngăn xếp ở cuối RAM.
static void sysInitMainThread(Frame* f)
{
	Thread* t = g_current;
	u32 stack = ARG(f, 1);
	u32 size = ARG(f, 2);
	if(stack == 0xFFFFFFFFu) stack = RAM_SIZE - size;
	t->gp = ARG(f, 0);
	t->stack = stack;
	t->stackSize = size;

	// Vùng tham số của crt0: số tham số, 16 con trỏ, rồi 256 byte chữ
	u32* args = (u32*)ARG(f, 3);
	if(args)
	{
		char* text = (char*)(args + 1 + EXEC_MAX_ARGS);
		for(u32 i = 0; i < sizeof(g_execArgText); i++) text[i] = g_execArgText[i];
		args[0] = (u32)g_execArgc;
		for(s32 i = 0; i < g_execArgc; i++) args[1 + i] = (u32)(text + g_execArgOffsets[i]);
	}
	setResult(f, (s32)((stack + size - 0x20) & ~15u));
}

// InitHeap(start, size): size == -1 nghĩa là vùng heap kéo tới đáy ngăn xếp của luồng chính
static void sysInitHeap(Frame* f)
{
	u32 start = ARG(f, 0);
	u32 size = ARG(f, 1);
	g_heapEnd = (size == 0xFFFFFFFFu) ? g_current->stack : start + size;
	setResult(f, (s32)g_heapEnd);
}

static void sysEndOfHeap(Frame* f)
{
	setResult(f, (s32)g_heapEnd);
}

// ---- Semaphore ----

static Sema* semaFromId(u32 id)
{
	if(id >= MAX_SEMAS || !g_semas[id].used) return 0;
	return &g_semas[id];
}

static void sysCreateSema(Frame* f)
{
	const SemaParam* param = (const SemaParam*)ARG(f, 0);
	for(u32 id = 0; id < MAX_SEMAS; id++)
	{
		Sema* sema = &g_semas[id];
		if(sema->used) continue;
		sema->used = 1;
		sema->count = param->initCount;
		sema->maxCount = param->maxCount;
		sema->initCount = param->initCount;
		sema->attr = param->attr;
		sema->option = param->option;
		sema->waitThreads = 0;
		sema->waiters.head = sema->waiters.tail = 0;
		setResult(f, (s32)id);
		return;
	}
	setResult(f, -1);
}

static void sysDeleteSema(Frame* f)
{
	Sema* sema = semaFromId(ARG(f, 0));
	if(!sema)
	{
		setResult(f, -1);
		return;
	}
	// Các luồng đang chờ được thả ra với kết quả lỗi
	while(sema->waiters.head)
	{
		Thread* t = sema->waiters.head;
		queueRemove(&sema->waiters, t);
		setResult(&t->frame, -1);
		releaseWait(t);
	}
	sema->used = 0;
	setResult(f, (s32)ARG(f, 0));
}

static void sysSignalSema(Frame* f)
{
	Sema* sema = semaFromId(ARG(f, 0));
	if(!sema)
	{
		setResult(f, -1);
		return;
	}
	setResult(f, (s32)ARG(f, 0));
	if(sema->waiters.head)
	{
		Thread* t = sema->waiters.head;
		queueRemove(&sema->waiters, t);
		sema->waitThreads--;
		releaseWait(t);
	}
	else if(sema->count < sema->maxCount)
		sema->count++;
	else
		setResult(f, -1);
}

static void sysWaitSema(Frame* f)
{
	Sema* sema = semaFromId(ARG(f, 0));
	if(!sema)
	{
		setResult(f, -1);
		return;
	}
	setResult(f, (s32)ARG(f, 0));
	if(sema->count > 0)
	{
		sema->count--;
		return;
	}
	Thread* t = g_current;
	unready(t);
	t->status = THS_WAIT;
	t->waitType = WAIT_SEMA;
	t->waitId = (s32)ARG(f, 0);
	queuePush(&sema->waiters, t);
	sema->waitThreads++;
}

static void sysPollSema(Frame* f)
{
	Sema* sema = semaFromId(ARG(f, 0));
	if(!sema || sema->count <= 0)
	{
		setResult(f, -1);
		return;
	}
	sema->count--;
	setResult(f, (s32)ARG(f, 0));
}

static void sysReferSemaStatus(Frame* f)
{
	Sema* sema = semaFromId(ARG(f, 0));
	SemaParam* out = (SemaParam*)ARG(f, 1);
	if(!sema)
	{
		setResult(f, -1);
		return;
	}
	out->count = sema->count;
	out->maxCount = sema->maxCount;
	out->initCount = sema->initCount;
	out->waitThreads = sema->waitThreads;
	out->attr = sema->attr;
	out->option = sema->option;
	setResult(f, (s32)ARG(f, 0));
}

// ---- Ngắt ----

// AddIntcHandler(cause, func, next, arg): next == 0 chèn lên đầu danh sách, -1 nối vào cuối,
// số khác là id của hàm sẽ đứng ngay sau hàm mới. Trả về id của hàm mới.
static void addHandler(Frame* f, Handler** lists)
{
	u32 cause = ARG(f, 0);
	u32 before = ARG(f, 2);
	if(cause >= 16)
	{
		setResult(f, -1);
		return;
	}
	for(u32 id = 1; id < MAX_HANDLERS; id++)
	{
		Handler* h = &g_handlers[id];
		if(h->used) continue;
		h->used = 1;
		h->func = ARG(f, 1);
		h->arg = ARG(f, 3);
		h->gp = f->gpr[REG_GP].w[0];
		Handler** link = &lists[cause];
		if(before != 0)
		{
			while(*link && (before == 0xFFFFFFFFu || (u32)(*link - g_handlers) != before)) link = &(*link)->next;
		}
		h->next = *link;
		*link = h;
		setResult(f, (s32)id);
		return;
	}
	setResult(f, -1);
}

// RemoveIntcHandler(cause, id): trả về số hàm còn lại của nguyên nhân ngắt đó
static void removeHandler(Frame* f, Handler** lists)
{
	u32 cause = ARG(f, 0);
	u32 id = ARG(f, 1);
	if(cause >= 16 || id == 0 || id >= MAX_HANDLERS || !g_handlers[id].used)
	{
		setResult(f, -1);
		return;
	}
	s32 remaining = 0;
	s32 found = 0;
	for(Handler** link = &lists[cause]; *link;)
	{
		if(*link == &g_handlers[id])
		{
			*link = g_handlers[id].next;
			g_handlers[id].used = 0;
			found = 1;
		}
		else
		{
			remaining++;
			link = &(*link)->next;
		}
	}
	setResult(f, found ? remaining : -1);
}

static void sysAddIntcHandler(Frame* f)
{
#ifdef GC_KERNEL_DEBUG
	bootPrint("kernel: AddIntcHandler nguon ");
	bootPrintHex(ARG(f, 0));
	bootPrint(" ham ");
	bootPrintHex(ARG(f, 1));
	bootPrint("\n");
#endif
	addHandler(f, g_intcHandlers);
}

static void sysRemoveIntcHandler(Frame* f)
{
	removeHandler(f, g_intcHandlers);
}

static void sysAddDmacHandler(Frame* f)
{
#ifdef GC_KERNEL_DEBUG
	bootPrint("kernel: AddDmacHandler kenh ");
	bootPrintHex(ARG(f, 0));
	bootPrint(" ham ");
	bootPrintHex(ARG(f, 1));
	bootPrint("\n");
#endif
	addHandler(f, g_dmacHandlers);
}

static void sysRemoveDmacHandler(Frame* f)
{
	removeHandler(f, g_dmacHandlers);
}

// Thanh ghi che ngắt của phần cứng đảo bit khi ghi 1, nên chỉ ghi khi trạng thái cần đổi.
// Trả về 1 nếu có đổi, 0 nếu đã sẵn như vậy.
static void setIntcMask(Frame* f, int enable)
{
	u32 bit = 1u << (ARG(f, 0) & 15);
	static u32 logged;
	if(logged < 24)
	{
		logged++;
		bootPrint(enable ? "kernel: EnableIntc nguon " : "kernel: DisableIntc nguon ");
		bootPrintHex(ARG(f, 0));
		bootPrint("\n");
	}
	if(((g_intcEnabled & bit) != 0) == (enable != 0))
	{
		setResult(f, 0);
		return;
	}
	g_intcEnabled ^= bit;
	// Kernel tự giữ một số ngắt luôn mở (KERNEL_INTC); phần cứng chỉ đổi khi trạng thái thật cần đổi
	u32 wanted = (g_intcEnabled | KERNEL_INTC) & bit;
	if((REG32(EE_INTC_MASK) & bit) != wanted) REG32(EE_INTC_MASK) = bit;
	setResult(f, 1);
}

static void setDmacMask(Frame* f, int enable)
{
	u32 bit = 0x10000u << (ARG(f, 0) & 15);
	u32 enabled = REG32(EE_DMAC_STAT) & bit;
	if((enabled != 0) == (enable != 0))
	{
		setResult(f, 0);
		return;
	}
	REG32(EE_DMAC_STAT) = bit;
	setResult(f, 1);
}

static void sysEnableIntc(Frame* f)
{
	setIntcMask(f, 1);
}

static void sysDisableIntc(Frame* f)
{
	setIntcMask(f, 0);
}

static void sysEnableDmac(Frame* f)
{
	setDmacMask(f, 1);
}

static void sysDisableDmac(Frame* f)
{
	setDmacMask(f, 0);
}

// ---- Hẹn giờ (alarm) ----
// SetAlarm(time, func, arg): sau `time` dòng quét ngang, kernel gọi func(id, time, arg) trong ngữ cảnh ngắt, một lần.
// Đồng hồ là bộ đếm 3 của EE (đếm dòng quét ngang, 16 bit, chạy liên tục); ngắt so sánh của nó báo lần hẹn gần nhất.

#define MAX_ALARMS 64
typedef struct
{
	u32 used;
	u32 deadline; // giá trị bộ đếm (16 bit) lúc tới hẹn
	u32 time;
	u32 func;
	u32 arg;
	u32 gp;
} Alarm;
static Alarm g_alarms[MAX_ALARMS];

// Đặt giá trị so sánh của bộ đếm vào lần hẹn gần nhất; không còn lần hẹn nào thì che ngắt của bộ đếm
static void alarmProgram(void)
{
	u32 now = REG32(EE_T3_COUNT) & 0xFFFF;
	u32 nearest = 0x10000;
	for(u32 i = 0; i < MAX_ALARMS; i++)
	{
		if(!g_alarms[i].used) continue;
		u32 left = (g_alarms[i].deadline - now) & 0xFFFF;
		// Lần hẹn đã lỡ (bộ đếm vượt qua trong lúc đang xử lý) được coi là tới hẹn ngay
		if(left >= 0x8000) left = 1;
		if(left < nearest) nearest = left;
	}
	u32 masked = !(REG32(EE_INTC_MASK) & (1u << INTC_TIMER3));
	if(nearest == 0x10000)
	{
		if(!masked) REG32(EE_INTC_MASK) = 1u << INTC_TIMER3;
		return;
	}
	if(nearest == 0) nearest = 1;
	REG32(EE_T3_COMP) = (now + nearest) & 0xFFFF;
	if(masked) REG32(EE_INTC_MASK) = 1u << INTC_TIMER3;
}

static void sysSetAlarm(Frame* f)
{
	u32 time = ARG(f, 0) & 0xFFFF;
	for(u32 i = 0; i < MAX_ALARMS; i++)
	{
		Alarm* a = &g_alarms[i];
		if(a->used) continue;
		a->used = 1;
		a->time = time;
		a->deadline = ((REG32(EE_T3_COUNT) & 0xFFFF) + (time ? time : 1)) & 0xFFFF;
		a->func = ARG(f, 1);
		a->arg = ARG(f, 2);
		a->gp = f->gpr[REG_GP].w[0];
		alarmProgram();
		setResult(f, (s32)i);
		return;
	}
	setResult(f, -1);
}

static void sysReleaseAlarm(Frame* f)
{
	u32 id = ARG(f, 0);
	if(id >= MAX_ALARMS || !g_alarms[id].used)
	{
		setResult(f, -1);
		return;
	}
	g_alarms[id].used = 0;
	alarmProgram();
	setResult(f, 0);
}

// Ngắt của bộ đếm 3: gọi hàm của mọi lần hẹn đã tới
static void alarmInterrupt(void)
{
	REG32(EE_T3_MODE) = TIMER_CLOCK_HBLANK | TIMER_ENABLE | TIMER_COMPARE_IRQ | TIMER_COMPARE_FLAG | TIMER_OVERFLOW_FLAG;
	u32 now = REG32(EE_T3_COUNT) & 0xFFFF;
	for(u32 i = 0; i < MAX_ALARMS; i++)
	{
		Alarm* a = &g_alarms[i];
		if(!a->used || ((now - a->deadline) & 0xFFFF) >= 0x8000) continue;
		// Giải phóng trước khi gọi: hàm của game được phép đặt lại chính lần hẹn này
		a->used = 0;
		ee_call_user3(a->func, i, a->time, a->gp, a->arg);
	}
	alarmProgram();
}

// Gọi lần lượt các hàm của game cho một nguyên nhân ngắt; hàm trả về -1 thì dừng chuỗi
static void runHandlers(Handler* h, u32 cause)
{
	while(h)
	{
		Handler* next = h->next;
		if(ee_call_user(h->func, cause, h->arg, h->gp) == -1) break;
		h = next;
	}
}

static void doInterrupt(u32 cause)
{
	if(cause & SR_IM_INTC)
	{
		u32 pending = REG32(EE_INTC_STAT) & REG32(EE_INTC_MASK);
		for(u32 line = 0; line < 16; line++)
		{
			if(!(pending & (1u << line))) continue;
			REG32(EE_INTC_STAT) = 1u << line;
			g_intcCount[line]++;
			if(line == INTC_VBLANK_START)
			{
#ifdef GC_KERNEL_DEBUG
				// Chỉ khi dựng với -DGC_KERNEL_DEBUG: nhịp tim và thống kê gỡ lỗi, in ra nhật ký của BIOS
				static u32 beats, printed, reports;
				beats++;
#ifdef GC_FORCE_DISPLAY
				// THỬ NGHIỆM gỡ lỗi: sau 2400 lần quét dọc, ép mạch hiển thị 1 của GS đọc vùng nhớ hình ở địa chỉ 0, 640x448
				if(beats > 2400)
				{
					REG32(0xB2000000u) = 0x00008025u; // PMODE: bật mạch 1
					REG32(0xB2000004u) = 0;
					REG32(0xB2000070u) = 10u << 9;    // DISPFB1: bộ nhớ hình từ 0, rộng 640, 32 bit
					REG32(0xB2000074u) = 0;
					REG32(0xB2000080u) = 632u | (50u << 12) | (3u << 23); // DISPLAY1: vị trí và độ phóng
					REG32(0xB2000084u) = 2559u | (447u << 12);
				}
#endif
				// Thống kê gỡ lỗi: cứ 600 lần quét dọc in số lần gọi từng syscall trong quãng đó (6 lần đầu)
				if(beats % 600 == 0 && reports < 6)
				{
					reports++;
					bootPrint("kernel: RPC gan nhat: client ");
					bootPrintHex(g_rpcLast[0]);
					bootPrint(" ham ");
					bootPrintHex(g_rpcLast[1]);
					bootPrint(" so loi goi ");
					bootPrintDec((s32)g_rpcCalls);
					bootPrint(" ket qua:");
					for(u32 i = 0; i < 4 && i * 4 < g_rpcLast[3]; i++)
					{
						bootPrint(" ");
						bootPrintHex(((const u32*)(g_rpcLast[2] & 0x01FFFFFFu))[i]);
					}
					bootPrint("\n");
					g_rpcCalls = 0;
					if(reports == 6)
					{
						// Gỡ lỗi: trạng thái mọi luồng (1 chạy, 2 sẵn sàng, 4 chờ, 8 treo, 0x10 đã dừng), kiểu chờ (1 ngủ, 2 semaphore)
						for(u32 id = 1; id < MAX_THREADS; id++)
						{
							Thread* t = &g_threads[id];
							if(!t->used || t->status == THS_DORMANT) continue;
							bootPrint("kernel: luong ");
							bootPrintDec((s32)id);
							bootPrint(" tt=");
							bootPrintDec(t->status);
							bootPrint(" uu tien=");
							bootPrintDec(t->priority);
							bootPrint(" cho=");
							bootPrintDec(t->waitType);
							bootPrint("/");
							bootPrintDec(t->waitId);
							bootPrint(" epc=");
							bootPrintHex(t->frame.epc);
							bootPrint(" ra=");
							bootPrintHex(t->frame.gpr[REG_RA].w[0]);
							bootPrint(" ham=");
							bootPrintHex(t->func);
							bootPrint(" danh thuc=");
							bootPrintDec(t->wakeupCount);
							// Các từ trên ngăn xếp trông giống địa chỉ mã của game: chuỗi lời gọi gần đúng
							if(id >= 1)
							{
								bootPrint(" ngan xep:");
								const u32* stack = (const u32*)(t->frame.gpr[REG_SP].w[0] & 0x01FFFFFCu);
								u32 shown = 0;
								for(u32 k = 0; k < 160 && shown < 14 && (u32)(stack + k) < RAM_SIZE; k++)
								{
									u32 word = stack[k];
									if(word < 0x00100000u || word >= 0x00400000u || (word & 3)) continue;
									bootPrint(" ");
									bootPrintHex(word);
									shown++;
								}
							}
							bootPrint("\n");
						}
						for(u32 id = 0; id < MAX_SEMAS; id++)
						{
							Sema* sema = &g_semas[id];
							if(!sema->used || !sema->waiters.head) continue;
							bootPrint("kernel: semaphore ");
							bootPrintDec((s32)id);
							bootPrint(" dem=");
							bootPrintDec(sema->count);
							bootPrint(" so luong cho=");
							bootPrintDec(sema->waitThreads);
							bootPrint("\n");
						}
					}
					if(reports == 3)
					{
						// Danh sách module IOP đã nạp: chuỗi phần đầu 0x30 byte, bắt đầu từ SYSMEM ở 0x800
						bootPrint("kernel: module IOP:");
						u32 header = 0x800;
						for(u32 n = 0; n < 40 && header && header < 0x200000; n++)
						{
							const volatile u32* h = (const volatile u32*)(EE_IOP_RAM + header);
							u32 name = h[1];
							bootPrint(" ");
							char text[2] = {0, 0};
							for(u32 c = 0; c < 12 && name && name < 0x200000; c++)
							{
								text[0] = (char)REG8(EE_IOP_RAM + name + c);
								if(text[0] < ' ') break;
								bootPrint(text);
							}
							bootPrint("@");
							bootPrintHex(h[6]);
							bootPrint("+");
							bootPrintHex(h[7] + h[8] + h[9]);
							header = h[0];
						}
						bootPrint("\n");
					}
					// Gỡ lỗi: bộ giải mã hình (IPU) và hai kênh DMA của nó (3 = lấy dữ liệu ra, 4 = đưa dữ liệu vào)
					bootPrint("kernel: IPU CMD=");
					bootPrintHex(REG32(0xB0002000u));
					bootPrint(" CTRL=");
					bootPrintHex(REG32(0xB0002010u));
					bootPrint(" BP=");
					bootPrintHex(REG32(0xB0002020u));
					bootPrint(" D3 CHCR=");
					bootPrintHex(REG32(0xB000B000u));
					bootPrint(" QWC=");
					bootPrintHex(REG32(0xB000B020u));
					bootPrint(" D4 CHCR=");
					bootPrintHex(REG32(0xB000B400u));
					bootPrint(" MADR=");
					bootPrintHex(REG32(0xB000B410u));
					bootPrint(" QWC=");
					bootPrintHex(REG32(0xB000B420u));
					bootPrint(" TADR=");
					bootPrintHex(REG32(0xB000B430u));
					bootPrint("\n");
					bootPrint("kernel: thong ke ngat INTC:");
					for(u32 i = 0; i < 16; i++)
					{
						if(!g_intcCount[i]) continue;
						bootPrint(" ");
						bootPrintDec((s32)i);
						bootPrint("x");
						bootPrintDec((s32)g_intcCount[i]);
						g_intcCount[i] = 0;
					}
					bootPrint(" DMAC:");
					for(u32 i = 0; i < 16; i++)
					{
						if(!g_dmacCount[i]) continue;
						bootPrint(" ");
						bootPrintDec((s32)i);
						bootPrint("x");
						bootPrintDec((s32)g_dmacCount[i]);
						g_dmacCount[i] = 0;
					}
					bootPrint(" MASK=");
					bootPrintHex(REG32(EE_INTC_MASK));
					bootPrint(" DSTAT=");
					bootPrintHex(REG32(EE_DMAC_STAT));
					bootPrint("\n");
					bootPrint("kernel: thong ke syscall:");
					for(u32 i = 0; i < 0x100; i++)
					{
						if(!g_syscallCount[i]) continue;
						bootPrint(" ");
						bootPrintHex(i);
						bootPrint("x");
						bootPrintDec((s32)g_syscallCount[i]);
						g_syscallCount[i] = 0;
					}
					bootPrint("\n");
				}
				if(beats % 60 == 0 && printed < 20)
				{
					printed++;
					bootPrint("kernel: nhip, luong ");
					bootPrintDec(threadId(g_current));
					bootPrint(" dang o ");
					bootPrintHex(g_frame->epc);
					bootPrint(" ra=");
					bootPrintHex(g_frame->gpr[REG_RA].w[0]);
					// Ô gỡ lỗi của module GCIOP phía IOP: số syscall, dịch vụ cuối, nơi gọi cuối, số ngắt; rồi EPC và Cause của ngoại lệ cuối
					bootPrint(" iop:");
					static const u32 probes[] = {0x7E0, 0x7E4, 0x7E8, 0x7EC, 0x404, 0x40C};
					for(u32 i = 0; i < sizeof(probes) / 4; i++)
					{
						bootPrint(" ");
						bootPrintHex(REG32(EE_IOP_RAM + probes[i]));
					}
					bootPrint("\n");
				}
#endif
			}
			// Bộ đếm 3 là đồng hồ hẹn giờ của kernel
			if(line == INTC_TIMER3)
			{
				alarmInterrupt();
				continue;
			}
			// Ngắt mà game chưa bật thì chỉ kernel dùng
			if(!(g_intcEnabled & (1u << line))) continue;
			if(line == INTC_VBLANK_START)
			{
				// SetVSyncFlag: game nhờ kernel đặt cờ vào lần bắt đầu quét dọc kế tiếp. Chỉ đặt MỘT lần rồi quên hai con trỏ:
				// game thường đưa địa chỉ biến cục bộ trên ngăn xếp, ghi tiếp ở các lần quét dọc sau sẽ đè lên ngăn xếp
				// của hàm khác (từng làm hỏng địa chỉ trả về của luồng phát phim).
				if(g_vsyncFlag1) *(volatile u32*)g_vsyncFlag1 = 1;
				if(g_vsyncFlag2)
				{
					((volatile u32*)g_vsyncFlag2)[0] = (REG32(GS_CSR) >> 13) & 1;
					((volatile u32*)g_vsyncFlag2)[1] = 0;
				}
				g_vsyncFlag1 = 0;
				g_vsyncFlag2 = 0;
			}
			runHandlers(g_intcHandlers[line], line);
		}
	}
	if(cause & SR_IM_DMAC)
	{
		u32 stat = REG32(EE_DMAC_STAT);
		u32 pending = stat & (stat >> 16) & 0x63FF;
		static u32 logged;
		if(logged < 8)
		{
			logged++;
			bootPrint("kernel: ngat DMAC, STAT=");
			bootPrintHex(stat);
			bootPrint("\n");
		}
		for(u32 channel = 0; channel < 16; channel++)
		{
			if(!(pending & (1u << channel))) continue;
			REG32(EE_DMAC_STAT) = 1u << channel;
			g_dmacCount[channel]++;
			runHandlers(g_dmacHandlers[channel], channel);
		}
	}
}

// ---- GS và linh tinh ----

static void sysSetGsCrt(Frame* f)
{
	// SetGsCrt(interlace, mode, ffmd): lập trình mạch tạo tín hiệu hình của GS cho chế độ được chọn.
	// mode: 2 = NTSC, 3 = PAL, 0 = theo vùng của máy (ROM này khai vùng Mỹ nên là NTSC); các số khác là chế độ quét liên tục.
	// Giá trị thanh ghi là các giá trị chuẩn của từng chế độ theo tài liệu công khai về phần cứng PS2.
	// Quan trọng với game: bit FIELD của GS chỉ đổi qua lại mỗi lần quét dọc khi SMODE1 có mã chế độ màu (bit 13-14)
	// khác 0 và bit thấp nhất của SYNCV bật; trình phát phim dựa vào bit đó để hiện dòng chẵn / dòng lẻ.
	u32 interlace = ARG(f, 0) & 1;
	u32 mode = ARG(f, 1) & 0xFF;
	u32 frameMode = ARG(f, 2) & 1;
	if(mode == 0) mode = 2;
	if(mode == 2 || mode == 3)
	{
		int pal = (mode == 3);
		REG32(GS_SMODE1) = pal ? 0x00836504u : 0x00834504u;
		REG32(GS_SMODE1 + 4) = 0x00000074u;
		// Số dòng chờ trước xung đồng bộ là lẻ khi quét xen kẽ, chẵn khi không
		REG32(GS_SYNCV) = (pal ? 0x02101400u : 0x01A01800u) | (interlace ? 1u : (pal ? 4u : 2u));
		REG32(GS_SYNCV + 4) = pal ? 0x00A90005u : 0x00C78006u;
	}
	else
	{
		REG32(GS_SMODE1) = 0;
		REG32(GS_SMODE1 + 4) = 0;
		REG32(GS_SYNCV) = 0;
		REG32(GS_SYNCV + 4) = 0;
	}
	REG32(GS_SMODE2) = interlace | (frameMode << 1);
	REG32(GS_SMODE2 + 4) = 0;
}

static void sysGsGetIMR(Frame* f)
{
	setResult(f, (s32)g_gsImr);
}

static void sysGsPutIMR(Frame* f)
{
	u32 old = g_gsImr;
	g_gsImr = ARG(f, 0);
	REG32(GS_IMR) = g_gsImr;
	setResult(f, (s32)old);
}

static void sysSetVSyncFlag(Frame* f)
{
	g_vsyncFlag1 = ARG(f, 0);
	g_vsyncFlag2 = ARG(f, 1);
}

static void sysFlushCache(Frame* f)
{
	setResult(f, 0);
}

static void sysGetMemorySize(Frame* f)
{
	setResult(f, (s32)RAM_SIZE);
}

static void sysMachineType(Frame* f)
{
	setResult(f, 0);
}

// SetOsdConfigParam / GetOsdConfigParam: thiết lập của máy (ngôn ngữ, kiểu màn hình) dưới dạng một từ 32 bit
static void sysSetOsdConfigParam(Frame* f)
{
	g_osdConfig = *(const u32*)ARG(f, 0);
}

static void sysGetOsdConfigParam(Frame* f)
{
	*(u32*)ARG(f, 0) = g_osdConfig;
}

static void sysExit(Frame* f)
{
	fatal("chuong trinh goi Exit", f, 0);
}

// SetSyscall(number, func): game cài hàm của chính nó làm syscall; hàm đó chạy ở chế độ kernel
static void sysSetSyscall(Frame* f)
{
	u32 number = ARG(f, 0) & 0xFF;
	g_customSyscalls[number] = ARG(f, 1);
	bootPrint("kernel: SetSyscall 0x");
	bootPrintHex(number);
	bootPrint(" -> ");
	bootPrintHex(ARG(f, 1));
	bootPrint("\n");
	setResult(f, 0);
}

// ---- SIF: đường truyền giữa EE và IOP ----

// Một yêu cầu gửi dữ liệu sang IOP (struct tham số của SifSetDma, giao diện công khai)
typedef struct
{
	u32 src;
	u32 dest;
	s32 size;
	s32 attr;
} SifTransfer;

#define SIF_MAX_TRANSFERS 32
#define SIF_ATTR_INT_O 0x04 // báo ngắt phía IOP khi nhận xong
#define SIF_ATTR_ERT 0x40

static u32 g_sifTags[SIF_MAX_TRANSFERS * 8] __attribute__((aligned(16)));
static u32 g_sifHeaders[SIF_MAX_TRANSFERS * 4] __attribute__((aligned(16)));
// Bản sao của các khối nhỏ (gói lệnh SIF): thư viện của game dùng lại bộ đệm gói ngay sau khi SifSetDma trả về,
// trong khi DMA còn đang chạy, nên kernel phải gửi từ bản sao của mình
#define SIF_COPY_SIZE 128
static u8 g_sifCopies[SIF_MAX_TRANSFERS][SIF_COPY_SIZE] __attribute__((aligned(16)));
static u32 g_sifRegs[32];
static u32 g_sifLogCount;

// SifSetDma(transfers, count): gửi các khối dữ liệu sang IOP qua DMA kênh 6.
// Mỗi khối là một thẻ DMA 16 byte: hai từ đầu cho EE (số quadword, địa chỉ nguồn), hai từ sau được phần cứng
// chuyển nguyên sang IOP làm tiêu đề (địa chỉ đích trong RAM của IOP kèm cờ, số từ 32 bit).
static void sysSifSetDma(Frame* f)
{
	const SifTransfer* transfers = (const SifTransfer*)ARG(f, 0);
	u32 count = ARG(f, 1);
	if(count == 0 || count > SIF_MAX_TRANSFERS)
	{
		setResult(f, 0);
		return;
	}
	// Chỉ có một bộ thẻ: chờ lần gửi trước xong đã
	if(REG32(EE_D6_CHCR) & DMA_CHCR_START) bootPrint("kernel: SifSetDma cho lan gui truoc\n");
	while(REG32(EE_D6_CHCR) & DMA_CHCR_START)
	{
	}
	for(u32 i = 0; i < count; i++)
	{
		const SifTransfer* t = &transfers[i];
		u32* tag = &g_sifTags[i * 8];
		u32* header = &g_sifHeaders[i * 4];
		u32 quadwords = ((u32)t->size + 15) / 16;
		u32 flags = 0;
		if(t->attr & SIF_ATTR_INT_O) flags |= 0x40000000u;
		if(t->attr & SIF_ATTR_ERT) flags |= 0x80000000u;
		// Thẻ kiểu "ref" (3): dữ liệu nằm ở địa chỉ ghi trong thẻ; thẻ cuối kiểu "refe" (0) kết thúc chuỗi
		// Phía IOP đọc mỗi khối thành một tiêu đề 16 byte (địa chỉ đích kèm cờ, số từ 32 bit, hai từ trống) rồi tới dữ liệu,
		// nên mỗi khối gồm hai thẻ: thẻ đầu trỏ tới tiêu đề do kernel dựng, thẻ sau trỏ tới dữ liệu của game.
		header[0] = (t->dest & 0x00FFFFFFu) | flags;
		header[1] = quadwords * 4;
		header[2] = 0;
		header[3] = 0;
		tag[0] = 1 | 0x30000000u;
		tag[1] = (u32)header & 0x1FFFFFFFu;
		tag[2] = 0;
		tag[3] = 0;
		tag[4] = quadwords | ((i + 1 < count) ? 0x30000000u : 0);
		tag[5] = t->src & 0x1FFFFFFFu;
		if(t->size > 0 && quadwords * 16 <= SIF_COPY_SIZE)
		{
			const u8* from = (const u8*)t->src;
			for(u32 k = 0; k < quadwords * 16; k++) g_sifCopies[i][k] = k < (u32)t->size ? from[k] : 0;
			tag[5] = (u32)g_sifCopies[i] & 0x1FFFFFFFu;
		}
		tag[6] = 0;
		tag[7] = 0;
		// Gỡ lỗi RPC: in mỗi lần gắn dịch vụ, và mỗi cặp (dịch vụ, số hàm) lần đầu được gọi
		if(t->size >= 0x38 && (t->dest & 0xFFFFFF) == (g_sifRegs[0] & 0xFFFFFF))
		{
			const u32* packet = (const u32*)t->src;
			static u32 seen[48][2];
			static u32 seenCount;
			if(packet[2] == 0x8000000Au)
			{
				g_rpcLast[0] = packet[7];
				g_rpcLast[1] = packet[8];
				g_rpcLast[2] = packet[10];
				g_rpcLast[3] = packet[11];
				g_rpcCalls++;
				// Gỡ lỗi: lệnh đọc luồng của ổ đĩa (hàm 9) - in dữ liệu gửi kèm (khối ngay trước gói lệnh), 16 lần đầu
				static u32 streamLogged;
				// Kết quả của lần đọc luồng trước (số sector nhận được): in mỗi khi giá trị đổi, kèm số thứ tự lời gọi
				static u32 streamCalls, lastResult = 0xFFFFFFFFu, changes;
				if(packet[8] == 9)
				{
					u32 result = *(const u32*)(packet[10] & 0x01FFFFFFu);
					streamCalls++;
					if(result != lastResult && changes < 60)
					{
						changes++;
						lastResult = result;
						bootPrint("kernel: doc luong lan ");
						bootPrintDec((s32)streamCalls);
						bootPrint(": ket qua lan truoc = ");
						bootPrintHex(result);
						bootPrint("\n");
					}
				}
				if(packet[8] == 9 && i > 0 && streamLogged < 4)
				{
					streamLogged++;
					const u32* sent = (const u32*)transfers[i - 1].src;
					bootPrint("kernel: lenh doc luong:");
					for(u32 k = 0; k < 5; k++)
					{
						bootPrint(" ");
						bootPrintHex(sent[k]);
					}
					bootPrint(" nhan o ");
					bootPrintHex(packet[10]);
					bootPrint("\n");
				}
			}
			if(packet[2] == 0x80000009u)
			{
				bootPrint("kernel: RPC gan dich vu ");
				bootPrintHex(packet[8]);
				bootPrint(" client ");
				bootPrintHex(packet[7]);
				bootPrint("\n");
			}
			else if(packet[2] == 0x8000000Au)
			{
				u32 known = 0;
				for(u32 k = 0; k < seenCount; k++)
					if(seen[k][0] == packet[7] && seen[k][1] == packet[8]) known = 1;
				if(!known && seenCount < 48)
				{
					seen[seenCount][0] = packet[7];
					seen[seenCount][1] = packet[8];
					seenCount++;
					bootPrint("kernel: RPC goi lan dau, client ");
					bootPrintHex(packet[7]);
					bootPrint(" ham ");
					bootPrintHex(packet[8]);
					bootPrint(" gui ");
					bootPrintHex(packet[9]);
					bootPrint(" nhan ");
					bootPrintHex(packet[11]);
					bootPrint("\n");
				}
			}
		}
		if(g_sifLogCount < 24)
		{
			g_sifLogCount++;
			const u32* data = (const u32*)t->src;
			bootPrint("kernel: SifSetDma dich=");
			bootPrintHex(t->dest);
			bootPrint(" co=");
			bootPrintHex((u32)t->size);
			bootPrint(" attr=");
			bootPrintHex((u32)t->attr);
			bootPrint(" du lieu:");
			for(u32 j = 0; j < 6 && j * 4 < (u32)t->size; j++)
			{
				bootPrint(" ");
				bootPrintHex(data[j]);
			}
			bootPrint("\n");
		}
	}
	REG32(EE_D6_QWC) = 0;
	REG32(EE_D6_TADR) = (u32)g_sifTags & 0x1FFFFFFFu;
	REG32(EE_D6_CHCR) = 0x185; // chuỗi thẻ, bắt đầu
	setResult(f, 1);
}

// SifDmaStat(id): âm = đã gửi xong
static void sysSifDmaStat(Frame* f)
{
	setResult(f, (REG32(EE_D6_CHCR) & DMA_CHCR_START) ? 1 : -1);
}

// SifSetDChain: bật kênh nhận từ IOP (kênh 5); địa chỉ ghi do thẻ của IOP quyết định
static void sysSifSetDChain(Frame* f)
{
	REG32(EE_D5_CHCR) = 0;
	REG32(EE_D5_QWC) = 0;
	REG32(EE_D5_CHCR) = 0x184;
}

static void logSifReg(const char* what, u32 reg, u32 value)
{
	static u32 lastReg = 0xFFFFFFFFu, lastValue, count;
	if(count >= 40 || (reg == lastReg && value == lastValue)) return;
	count++;
	lastReg = reg;
	lastValue = value;
	bootPrint(what);
	bootPrintHex(reg);
	bootPrint(" = ");
	bootPrintHex(value);
	bootPrint("\n");
}

// SifSetReg / SifGetReg: số 1-4 là thanh ghi phần cứng dùng chung với IOP; số có bit 31 là ô nhớ kernel giữ hộ thư viện
static void sysSifSetReg(Frame* f)
{
	u32 reg = ARG(f, 0);
	u32 value = ARG(f, 1);
	logSifReg("kernel: SifSetReg ", reg, value);
	if(reg == 1)
		REG32(EE_SIF_MSCOM) = value;
	else if(reg == 3)
		REG32(EE_SIF_MSFLG) = value;
	else if(reg == 4)
		REG32(EE_SIF_SMFLG) = value;
	else if(reg & 0x80000000u)
		g_sifRegs[reg & 31] = value;
	setResult(f, 0);
}

static void sysSifGetReg(Frame* f)
{
	u32 reg = ARG(f, 0);
	u32 value = 0;
	if(reg == 1)
		value = REG32(EE_SIF_MSCOM);
	else if(reg == 2)
		value = REG32(EE_SIF_SMCOM);
	else if(reg == 3)
		value = REG32(EE_SIF_MSFLG);
	else if(reg == 4)
		value = REG32(EE_SIF_SMFLG);
	else if(reg & 0x80000000u)
		value = g_sifRegs[reg & 31];
	logSifReg("kernel: SifGetReg ", reg, value);
	setResult(f, (s32)value);
}

// ---- Chạy chương trình ----

// ExecPS2(entry, gp, argc, argv): bỏ hết luồng, semaphore và hàm xử lý ngắt của chương trình cũ,
// rồi chạy chương trình mới trong luồng chính.
// Bỏ mọi thứ chương trình đang chạy đã tạo (luồng khác, semaphore, hàm xử lý ngắt, syscall tự cài, lần hẹn giờ)
// trước khi chạy chương trình mới
static void dropProgramState(void)
{
	for(u32 id = 2; id < MAX_THREADS; id++)
	{
		Thread* t = &g_threads[id];
		if(!t->used || t == g_current) continue;
		detachThread(t);
		t->used = 0;
	}
	for(u32 id = 0; id < MAX_SEMAS; id++) g_semas[id].used = 0;
	for(u32 id = 0; id < MAX_HANDLERS; id++) g_handlers[id].used = 0;
	for(u32 id = 0; id < MAX_ALARMS; id++) g_alarms[id].used = 0;
	for(u32 i = 0; i < 0x100; i++) g_customSyscalls[i] = 0;
	for(u32 i = 0; i < 16; i++) g_intcHandlers[i] = g_dmacHandlers[i] = 0;
	REG32(EE_INTC_MASK) = REG32(EE_INTC_MASK);
	REG32(EE_INTC_MASK) = 1u << INTC_VBLANK_START; // kernel luôn nhận ngắt quét dọc (nhịp tim gỡ lỗi)
	REG32(EE_DMAC_STAT) = REG32(EE_DMAC_STAT) & 0xFFFF0000u;
	g_vsyncFlag1 = g_vsyncFlag2 = 0;
	g_intcEnabled = 0;
}

// Chép tham số dòng lệnh vào vùng nhớ của kernel; `first` (nếu có) đứng trước các tham số của nơi gọi
static void copyExecArgs(const char* first, s32 argc, const u32* argv)
{
	u32 used = 0;
	if(argc > EXEC_MAX_ARGS - 2) argc = EXEC_MAX_ARGS - 2;
	if(argc < 0 || !argv) argc = 0;
	g_execArgc = 0;
	for(s32 i = first ? -1 : 0; i < argc; i++)
	{
		const char* text = i < 0 ? first : (const char*)argv[i];
		u32 length = 0;
		while(text[length]) length++;
		if(used + length + 1 > sizeof(g_execArgText)) break;
		g_execArgOffsets[g_execArgc] = used;
		for(u32 j = 0; j <= length; j++) g_execArgText[used + j] = text[j];
		used += length + 1;
		g_execArgc++;
	}
}

static void loadEeload(void);
#define EELOAD_ADDRESS 0x00082000u
#define EELOAD_AREA 0x20000u

// LoadExecPS2(file, argc, argv): bỏ chương trình đang chạy, nạp và chạy file ELF khác trên đĩa.
// Kernel chạy lại trình nạp game (EELOAD) với dòng lệnh "EELOAD <file> <tham số...>".
static u32 g_loadArgv[EXEC_MAX_ARGS];
static char g_loadFile[128];
static char g_loaderName[] = "EELOAD";
static void sysLoadExecPS2(Frame* f)
{
	const char* file = (const char*)ARG(f, 0);
	u32 length = 0;
	while(file[length] && length + 1 < sizeof(g_loadFile))
	{
		g_loadFile[length] = file[length];
		length++;
	}
	g_loadFile[length] = 0;
	// Chép tham số trước khi đụng tới bộ nhớ của chương trình cũ
	copyExecArgs(g_loadFile, (s32)ARG(f, 1), (const u32*)ARG(f, 2));
	dropProgramState();
	loadEeload();

	// Trình nạp chạy ở chế độ người dùng nên con trỏ đưa cho nó phải là địa chỉ vùng thấp của cùng bộ nhớ đó
	g_loadArgv[0] = (u32)g_loaderName & 0x1FFFFFFFu;
	for(s32 i = 0; i < g_execArgc; i++) g_loadArgv[1 + i] = (u32)(g_execArgText + g_execArgOffsets[i]) & 0x1FFFFFFFu;
	Thread* t = g_current;
	unready(t);
	t->func = EELOAD_ADDRESS;
	t->gp = 0;
	t->stack = 0x000F0000u;
	t->stackSize = 0x10000;
	t->initPriority = 1;
	resetThread(t, (u32)g_execArgc + 1);
	setReg(&t->frame, REG_A1, (u32)g_loadArgv & 0x1FFFFFFFu);
	makeReady(t);
	bootPrint("kernel: LoadExecPS2 ");
	bootPrint(g_loadFile);
	bootPrint("\n");
}

static void sysExecPS2(Frame* f)
{
	u32 entry = ARG(f, 0);
	u32 gp = ARG(f, 1);
	s32 argc = (s32)ARG(f, 2);
	const u32* argv = (const u32*)ARG(f, 3);

	// Chép tham số trước khi đụng tới bộ nhớ của chương trình cũ
	copyExecArgs(0, argc, argv);

	dropProgramState();

	// Luồng đang gọi trở thành luồng chính của chương trình mới, ưu tiên cao nhất.
	// Ngăn xếp tạm ở cuối RAM; crt0 của game sẽ khai báo ngăn xếp thật qua InitMainThread.
	Thread* t = g_current;
	unready(t);
	t->func = entry;
	t->gp = gp;
	t->stack = RAM_SIZE - 0x1000;
	t->stackSize = 0x1000;
	t->initPriority = 0;
	resetThread(t, (u32)g_execArgc);
	setReg(&t->frame, REG_A1, 0);
	makeReady(t);
	bootPrint("kernel: ExecPS2 ");
	bootPrintHex(entry);
	bootPrint("\n");
}

// ---- Các syscall nhỏ còn lại ----

// ResetEE(mask): đưa các khối phần cứng của EE về trạng thái đầu. Bit: 0 DMAC, 1 VU1, 2 VIF1, 3 GIF, 4 VU0, 5 VIF0, 6 IPU.
static void sysResetEE(Frame* f)
{
	u32 mask = ARG(f, 0);
	if(mask & 0x01)
	{
		// Dừng mọi kênh DMA và xóa cờ ngắt của chúng; giữ bộ điều khiển bật
		static const u32 channels[] = {0xB0008000u, 0xB0009000u, 0xB000A000u, 0xB000B000u, 0xB000B400u,
		                               0xB000C000u, 0xB000C400u, 0xB000C800u, 0xB000D000u, 0xB000D400u};
		for(u32 i = 0; i < sizeof(channels) / 4; i++) REG32(channels[i]) = 0;
		REG32(EE_DMAC_STAT) = REG32(EE_DMAC_STAT) & 0xFFFFu;
		REG32(EE_D_CTRL) = 1;
	}
	if(mask & 0x04) REG32(0xB0003C10u) = 1; // VIF1_FBRST: khởi động lại
	if(mask & 0x08) REG32(0xB0003000u) = 1; // GIF_CTRL: khởi động lại
	if(mask & 0x20) REG32(0xB0003810u) = 1; // VIF0_FBRST
	if(mask & 0x40) REG32(0xB0002010u) = 0x40000000u; // IPU_CTRL: khởi động lại
	setResult(f, 0);
}

static u8 g_osdConfig2[16];
static void sysSetOsdConfigParam2(Frame* f)
{
	const u8* from = (const u8*)ARG(f, 0);
	u32 size = ARG(f, 1), offset = ARG(f, 2);
	for(u32 i = 0; i < size && offset + i < sizeof(g_osdConfig2); i++) g_osdConfig2[offset + i] = from[i];
	setResult(f, 0);
}

static void sysGetOsdConfigParam2(Frame* f)
{
	u8* to = (u8*)ARG(f, 0);
	u32 size = ARG(f, 1), offset = ARG(f, 2);
	for(u32 i = 0; i < size; i++) to[i] = offset + i < sizeof(g_osdConfig2) ? g_osdConfig2[offset + i] : 0;
	setResult(f, 0);
}

// Các syscall không có việc gì để làm trong BIOS này: bật / tắt đổi luồng (kernel không đổi luồng giữa chừng một
// syscall), cấu hình CPU, bộ hẹn giờ theo chu kỳ CPU (chỉ thư viện đo thời gian chạy dùng), in ra cổng gỡ lỗi,
// giao thức gỡ lỗi DECI2, chế độ PS1
static void sysNothing(Frame* f)
{
	setResult(f, 0);
}

// ---- Bảng syscall ----

typedef void (*SyscallFn)(Frame*);

static const SyscallFn g_syscalls[0x80] = {
    [0x01] = sysResetEE,
    [0x02] = sysSetGsCrt,
    [0x04] = sysExit,
    [0x06] = sysLoadExecPS2,
    [0x07] = sysExecPS2,
    [0x10] = sysAddIntcHandler,
    [0x11] = sysRemoveIntcHandler,
    [0x12] = sysAddDmacHandler,
    [0x13] = sysRemoveDmacHandler,
    [0x14] = sysEnableIntc,
    [0x15] = sysDisableIntc,
    [0x16] = sysEnableDmac,
    [0x17] = sysDisableDmac,
    [0x18] = sysSetAlarm,
    [0x19] = sysReleaseAlarm,
    [0x1A] = sysEnableIntc,
    [0x1B] = sysDisableIntc,
    [0x1C] = sysEnableDmac,
    [0x1D] = sysDisableDmac,
    [0x1E] = sysSetAlarm,
    [0x1F] = sysReleaseAlarm,
    [0x27] = sysNothing,
    [0x28] = sysNothing,
    [0x20] = sysCreateThread,
    [0x21] = sysDeleteThread,
    [0x22] = sysStartThread,
    [0x23] = sysExitThread,
    [0x24] = sysExitDeleteThread,
    [0x25] = sysTerminateThread,
    [0x26] = sysTerminateThread,
    [0x29] = sysChangeThreadPriority,
    [0x2A] = sysChangeThreadPriority,
    [0x2B] = sysRotateThreadReadyQueue,
    [0x2C] = sysRotateThreadReadyQueue,
    [0x2D] = sysReleaseWaitThread,
    [0x2E] = sysReleaseWaitThread,
    [0x2F] = sysGetThreadId,
    [0x30] = sysReferThreadStatus,
    [0x31] = sysReferThreadStatus,
    [0x32] = sysSleepThread,
    [0x33] = sysWakeupThread,
    [0x34] = sysWakeupThread,
    [0x35] = sysCancelWakeupThread,
    [0x36] = sysCancelWakeupThread,
    [0x37] = sysSuspendThread,
    [0x38] = sysSuspendThread,
    [0x39] = sysResumeThread,
    [0x3A] = sysResumeThread,
    [0x3C] = sysInitMainThread,
    [0x3D] = sysInitHeap,
    [0x3E] = sysEndOfHeap,
    [0x40] = sysCreateSema,
    [0x41] = sysDeleteSema,
    [0x42] = sysSignalSema,
    [0x43] = sysSignalSema,
    [0x44] = sysWaitSema,
    [0x45] = sysPollSema,
    [0x46] = sysPollSema,
    [0x47] = sysReferSemaStatus,
    [0x48] = sysReferSemaStatus,
    [0x49] = sysDeleteSema,
    [0x4A] = sysSetOsdConfigParam,
    [0x4B] = sysGetOsdConfigParam,
    [0x64] = sysFlushCache,
    [0x66] = sysNothing,
    [0x67] = sysNothing,
    [0x68] = sysFlushCache,
    [0x6A] = sysNothing,
    [0x6B] = sysNothing,
    [0x6C] = sysSetOsdConfigParam2,
    [0x6D] = sysGetOsdConfigParam2,
    [0x70] = sysGsGetIMR,
    [0x71] = sysGsPutIMR,
    [0x72] = sysGsPutIMR,
    [0x73] = sysSetVSyncFlag,
    [0x74] = sysSetSyscall,
    [0x75] = sysNothing,
    [0x76] = sysSifDmaStat,
    [0x77] = sysSifSetDma,
    [0x78] = sysSifSetDChain,
    [0x79] = sysSifSetReg,
    [0x7A] = sysSifGetReg,
    [0x7C] = sysNothing,
    [0x7D] = sysNothing,
    [0x7E] = sysMachineType,
    [0x7F] = sysGetMemorySize,
};

static void doSyscall(Frame* f)
{
	// Số hiệu nằm ở $v1; bản gọi từ trong hàm xử lý ngắt (tên có chữ i ở đầu) dùng số âm
	s32 number = (s32)f->gpr[REG_V1].w[0];
	if(number < 0) number = -number;
	g_trace[g_traceNext][0] = f->gpr[REG_V1].w[0];
	g_trace[g_traceNext][1] = (u32)(g_current - g_threads);
	g_trace[g_traceNext][2] = f->gpr[REG_RA].w[0]; // nơi gọi hàm bọc syscall
	g_trace[g_traceNext][3] = g_nest;
	g_traceNext = (g_traceNext + 1) % TRACE_SIZE;
	g_syscallCount[number & 0xFF]++;
	if(number < 0x100 && g_customSyscalls[number])
	{
		// Ghi lại vài chục lần gọi đầu để biết thư viện trong game dùng các syscall tự cài ra sao
		static u32 logged;
		u32 a0 = ARG(f, 0), a1 = ARG(f, 1), a2 = ARG(f, 2);
		// Gỡ lỗi: in TRƯỚC khi gọi (trừ ba syscall dùng lúc khởi tạo), phòng khi hàm của game không quay về
		static u32 preLogged;
		if(number != 0x83 && number != 0x5A && number != 0x5B && preLogged < 16)
		{
			preLogged++;
			bootPrint("kernel: sap goi syscall tu cai 0x");
			bootPrintHex((u32)number);
			bootPrint("(");
			bootPrintHex(a0);
			bootPrint(", ");
			bootPrintHex(a1);
			bootPrint(", ");
			bootPrintHex(a2);
			bootPrint(") ham ");
			bootPrintHex(g_customSyscalls[number]);
			bootPrint(" tu ");
			bootPrintHex(f->gpr[REG_RA].w[0]);
			bootPrint(" long=");
			bootPrintDec((s32)g_nest);
			bootPrint("\n");
		}
		ee_call_frame(g_customSyscalls[number], f);
		// Các syscall hẹn giờ do game tự cài (0xFC-0xFF) và 0x08 được ghi thêm 12 lần nữa
		static u32 alarmLogged;
		int isAlarm = (number >= 0xFC || number == 0x08) && alarmLogged < 12;
		if(isAlarm) alarmLogged++;
		if(logged < 40 || isAlarm)
		{
			logged++;
			bootPrint("kernel: syscall tu cai 0x");
			bootPrintHex((u32)number);
			bootPrint("(");
			bootPrintHex(a0);
			bootPrint(", ");
			bootPrintHex(a1);
			bootPrint(", ");
			bootPrintHex(a2);
			bootPrint(") = ");
			bootPrintHex(f->gpr[REG_V0].w[0]);
			bootPrint(" tai ");
			bootPrintHex(f->epc - 4);
			bootPrint("\n");
		}
		return;
	}
	if(number < 0x80 && g_syscalls[number])
	{
		g_syscalls[number](f);
		return;
	}
	// Syscall chưa viết: ghi nhật ký một lần cho mỗi số hiệu rồi trả về 0
	u32 index = (u32)number & 0xFF;
	if(!(g_unknownLogged[index >> 5] & (1u << (index & 31))))
	{
		g_unknownLogged[index >> 5] |= 1u << (index & 31);
		bootPrint("kernel: syscall chua viet 0x");
		bootPrintHex((u32)number);
		bootPrint(" tai ");
		bootPrintHex(f->epc - 4);
		bootPrint("\n");
	}
	setResult(f, 0);
}

static void relayIopLog(void);

// Gỡ lỗi: lịch sử 8 ngoại lệ gần nhất đến từ mã của luồng (luồng, nguyên nhân, EPC, $ra, $sp, $v1)
// (trình chạy thử tìm cấu trúc này trong RAM theo hai từ đánh dấu để in lịch sử khi chính lõi giả lập sập)
#define HISTORY_SIZE 16
static struct
{
	u32 magic[2];
	u32 next;
	u32 entries[HISTORY_SIZE][6];
} g_hist;
#define g_history g_hist.entries
#define g_historyNext g_hist.next

static void printHistory(void)
{
	bootPrint("kernel: lich su ngoai le (luong cause epc ra sp v1):");
	for(u32 i = 0; i < HISTORY_SIZE; i++)
	{
		const u32* entry = g_history[(g_historyNext + i) % HISTORY_SIZE];
		bootPrint("\nkernel:   ");
		bootPrintDec((s32)entry[0]);
		for(u32 k = 1; k < 6; k++)
		{
			bootPrint(" ");
			bootPrintHex(entry[k]);
		}
	}
	bootPrint("\n");
}

Frame* ee_exception(Frame* frame, u32 cause)
{
	relayIopLog();
	{
		// (ngoại lệ lồng trong kernel - syscall của hàm xử lý ngắt - được ghi với số luồng cộng 100 cho mỗi mức lồng)
		u32* entry = g_history[g_historyNext];
		g_historyNext = (g_historyNext + 1) % HISTORY_SIZE;
		entry[0] = (u32)(g_current - g_threads) + (g_nest - 1) * 100;
		entry[1] = cause;
		entry[2] = frame->epc;
		entry[3] = frame->gpr[REG_RA].w[0];
		entry[4] = frame->gpr[REG_SP].w[0];
		entry[5] = frame->gpr[REG_V1].w[0];
	}
	if(g_nest == 1)
	{
		// Mã của luồng game chỉ nằm trong 0x100000..0x2000000; luồng rỗi (số 0) chạy vòng lặp rỗi của kernel
		u32 epc = frame->epc;
		// (đoạn thoát luồng của kernel nằm trong vùng mã kernel 0x80001000..0x80010000; mã kernel mà thư viện trong game
		// tự chép nằm ở 0x80070000..0x80080000)
		int inRom = epc >= 0x80001000u && epc < 0x80010000u;
		int inGameKernelCode = epc >= 0x80070000u && epc < 0x80080000u;
		if(g_current != &g_threads[0] && (epc < 0x00082000u || epc >= RAM_SIZE) && !inRom && !inGameKernelCode)
		{
			printHistory();
			fatal("luong chay o dia chi bat thuong", frame, cause);
		}
	}
	u32 code = (cause >> 2) & 31;
	if(code == 8)
	{
		frame->epc += 4;
		doSyscall(frame);
	}
	else if(code == 0)
		doInterrupt(cause);
	else
	{
		printHistory();
		fatal("ngoai le khong xu ly", frame, cause);
	}

	// Chỉ đổi luồng khi ngoại lệ này đến từ mã của luồng; ngoại lệ lồng trong kernel quay về đúng chỗ cũ
	if(g_nest == 1)
	{
		schedule();
		return g_frame;
	}
	return frame;
}

// ---- Luồng rỗi ----

// Chép những gì mã phía IOP mới ghi vào nhật ký của nó sang nhật ký chung
static void relayIopLog(void)
{
	static u32 read;
	volatile u32* header = (volatile u32*)EE_IOP_LOG;
	if(header[0] != IOP_LOG_MAGIC) return;
	u32 written = header[1];
	if(written < read) read = 0; // IOP vừa lập lại nhật ký (sau khi khởi động lại)
	if(written - read > IOP_LOG_SIZE) read = written - IOP_LOG_SIZE;
	char text[2] = {0, 0};
	for(; read != written; read++)
	{
		text[0] = (char)REG8(EE_IOP_LOG + 8 + read % IOP_LOG_SIZE);
		bootPrint(text);
	}
}

// Luồng rỗi chạy khi không còn luồng nào sẵn sàng: mã của nó được ghi vào RAM lúc khởi động (xem ee_kernel_start)
#define IDLE_LOOP_ADDRESS 0x80081FC0u

// ---- Khởi động ----

// Đặt ở mỗi vectơ ngoại lệ một đoạn nhảy tới ee_exc_entry
static void installVector(u32 address)
{
	volatile u32* code = (volatile u32*)address;
	u32 target = (u32)ee_exc_entry;
	code[0] = 0x3C1A0000u | (target >> 16);    // lui $k0, phần cao
	code[1] = 0x375A0000u | (target & 0xFFFF); // ori $k0, $k0, phần thấp
	code[2] = 0x03400008u;                     // jr $k0
	code[3] = 0;
}

// Tìm một file trong ROM theo bảng thư mục (mỗi mục 16 byte: tên 10 byte, cỡ thông tin phụ 2 byte, cỡ file 4 byte;
// các file nằm nối nhau từ đầu ROM, mỗi file bắt đầu ở bội số của 16). Trả về địa chỉ, 0 nếu không có.
static const u8* romFind(const char* name, u32* size)
{
	const u8* rom = (const u8*)0xBFC00000u;
	const u8* entry = rom;
	while(!(entry[0] == 'R' && entry[1] == 'E' && entry[2] == 'S' && entry[3] == 'E' && entry[4] == 'T' && entry[5] == 0))
	{
		entry += 16;
		if(entry >= rom + 0x400000) return 0;
	}
	u32 offset = 0;
	for(; entry[0]; entry += 16)
	{
		u32 fileSize = (u32)entry[12] | ((u32)entry[13] << 8) | ((u32)entry[14] << 16) | ((u32)entry[15] << 24);
		u32 i = 0;
		while(i < 10 && name[i] && entry[i] == (u8)name[i]) i++;
		if(i < 10 ? (name[i] == 0 && entry[i] == 0) : (name[i] == 0))
		{
			*size = fileSize;
			return rom + offset;
		}
		offset += (fileSize + 15) & ~15u;
	}
	return 0;
}

// Trình nạp game: chép từ ROM vào RAM ở 0x82000
static void loadEeload(void)
{
	u32 loaderSize = 0;
	const u8* loader = romFind("EELOAD", &loaderSize);
	if(!loader || loaderSize > EELOAD_AREA)
	{
		bootPrint("kernel: khong co EELOAD trong ROM\n");
		for(;;)
		{
		}
	}
	u8* loaderRam = (u8*)(0x80000000u + EELOAD_ADDRESS);
	for(u32 i = 0; i < EELOAD_AREA; i++) loaderRam[i] = i < loaderSize ? loader[i] : 0;
}

void ee_kernel_start(void)
{
	// Biến có giá trị đầu được chép từ ROM sang RAM, phần còn lại xóa về 0
	for(u32 i = 0; i < (u32)(_data_end - _data_start); i++) _data_start[i] = _data_rom[i];
	for(u8* p = _bss_start; p < _bss_end; p++) *p = 0;

	bootPrint("Game Center PS2 BIOS: kernel EE khoi dong\n");
	g_hist.magic[0] = 0x54534948u;
	g_hist.magic[1] = 0x2159524Fu;

	ee_set_status(SR_CU0 | SR_CU1 | SR_CU2 | SR_EXL);

	// Bảng TLB: bộ nhớ đệm nhanh (scratchpad) ở 0x70000000 và hai vùng soi gương của 32 MB RAM ở 0x20000000
	// (không qua cache) và 0x30000000. Thư viện trong game đọc vùng nhận SIF qua 0x20000000.
	// Mỗi mục dùng trang 16 MB: nửa chẵn và nửa lẻ của mục phủ đủ 32 MB.
	ee_tlb_write(0, 0x00006000u, 0x70000000u, 0x80000007u, 0x00000007u);
	ee_tlb_write(1, 0x01FFE000u, 0x20000000u, 0x00000017u, 0x00040017u);
	ee_tlb_write(2, 0x01FFE000u, 0x30000000u, 0x0000003Fu, 0x0004003Fu);
	// Vùng địa chỉ người dùng thấp (0..0x1FFFFFFF) cũng chỉ tồn tại khi có mục TLB, như trên máy thật. Core PCSX2 từ
	// 11/12/2026 làm đúng như vậy (trước đó tự ánh xạ sẵn): thiếu các mục này thì trình nạp game ở 0x82000 gây TLB miss
	// ngay lệnh đầu tiên và mọi game đứng ở màn hình đen.
	ee_tlb_write(3, 0x01FFE000u, 0x00000000u, 0x0000001Fu, 0x0004001Fu); // 32 MB RAM, qua cache
	ee_tlb_write(4, 0x01FFE000u, 0x10000000u, 0x00400017u, 0x00440017u); // thanh ghi EE, bộ nhớ VU
	ee_tlb_write(5, 0x01FFE000u, 0x12000000u, 0x00480017u, 0x004C0017u); // thanh ghi GS
	ee_tlb_write(6, 0x01FFE000u, 0x1E000000u, 0x00780017u, 0x007C0017u); // ROM
	installVector(0x80000000u);
	installVector(0x80000080u);
	installVector(0x80000100u);
	installVector(0x80000180u);
	installVector(0x80000200u);

	// Che hết ngắt và xóa các cờ đang treo (ghi lại chính giá trị đọc được sẽ đảo các bit che đang bật về 0)
	REG32(EE_INTC_MASK) = REG32(EE_INTC_MASK);
	REG32(EE_INTC_MASK) = 1u << INTC_VBLANK_START; // kernel luôn nhận ngắt quét dọc (nhịp tim gỡ lỗi)
	REG32(EE_INTC_STAT) = REG32(EE_INTC_STAT);
	REG32(EE_DMAC_STAT) = REG32(EE_DMAC_STAT);
	REG32(EE_D_CTRL) = REG32(EE_D_CTRL) | 1; // bật bộ điều khiển DMA
	// Báo cho IOP biết phía EE đã sẵn sàng dùng SIF: SIFMAN của game chờ cờ này mỗi lần IOP khởi động
	REG32(EE_SIF_MSFLG) = 0x10000;

	// Luồng rỗi (id 0): chạy khi không còn luồng nào sẵn sàng
	Thread* idle = &g_threads[0];
	idle->used = 1;
	// Vòng lặp rỗi đặt trong RAM ở đúng 0x81FC0 với dạng "6 lệnh nop + nhảy không điều kiện về đầu": đó là chỗ và dạng
	// của vòng lặp rỗi trong kernel máy thật, và bộ dịch mã arm64 của core PCSX2 chỉ nhận ra vòng lặp rỗi ở địa chỉ này để
	// tua thẳng đồng hồ tới sự kiện kế tiếp. Vòng lặp ở chỗ khác bị giả lập từng vòng (vài trăm nghìn vòng mỗi khung hình).
	u32* idleCode = (u32*)IDLE_LOOP_ADDRESS;
	for(u32 i = 0; i < 6; i++) idleCode[i] = 0;
	idleCode[6] = 0x1000FFF9u; // beq $zero, $zero, về đầu vòng lặp
	idleCode[7] = 0;
	idle->func = IDLE_LOOP_ADDRESS;
	idle->stack = (u32)g_idleStack;
	idle->stackSize = sizeof(g_idleStack);
	idle->initPriority = IDLE_PRIORITY;
	resetThread(idle, 0);
	idle->frame.status = SR_IDLE;
	makeReady(idle);

	loadEeload();
	// Bộ đếm 3 chạy liên tục theo dòng quét ngang: đồng hồ của các lần hẹn giờ (ngắt của nó còn che cho tới lần hẹn đầu)
	REG32(EE_T3_COUNT) = 0;
	REG32(EE_T3_MODE) = TIMER_CLOCK_HBLANK | TIMER_ENABLE | TIMER_COMPARE_IRQ | TIMER_COMPARE_FLAG | TIMER_OVERFLOW_FLAG;

	// Luồng chính (id 1): chạy trình nạp game ở chế độ người dùng
	Thread* mainThread = &g_threads[1];
	mainThread->used = 1;
	mainThread->func = EELOAD_ADDRESS;
	mainThread->stack = 0x000F0000u;
	mainThread->stackSize = 0x10000;
	mainThread->initPriority = 1;
	resetThread(mainThread, 0);
	makeReady(mainThread);

	g_current = mainThread;
	mainThread->status = THS_RUN;
	g_frame = &mainThread->frame;
	ee_resume(g_frame);
}
