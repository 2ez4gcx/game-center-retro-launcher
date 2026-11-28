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
static u32 g_unknownLogged[8];
static u8 g_idleStack[1024] __attribute__((aligned(16)));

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
	addHandler(f, g_intcHandlers);
}

static void sysRemoveIntcHandler(Frame* f)
{
	removeHandler(f, g_intcHandlers);
}

static void sysAddDmacHandler(Frame* f)
{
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
	u32 enabled = REG32(EE_INTC_MASK) & bit;
	if((enabled != 0) == (enable != 0))
	{
		setResult(f, 0);
		return;
	}
	REG32(EE_INTC_MASK) = bit;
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
			if(line == INTC_VBLANK_START)
			{
				// SetVSyncFlag: game nhờ kernel đặt cờ mỗi lần bắt đầu quét dọc
				if(g_vsyncFlag1) *(volatile u32*)g_vsyncFlag1 = 1;
				if(g_vsyncFlag2)
				{
					((volatile u32*)g_vsyncFlag2)[0] = (REG32(GS_CSR) >> 13) & 1;
					((volatile u32*)g_vsyncFlag2)[1] = 0;
				}
			}
			runHandlers(g_intcHandlers[line], line);
		}
	}
	if(cause & SR_IM_DMAC)
	{
		u32 stat = REG32(EE_DMAC_STAT);
		u32 pending = stat & (stat >> 16) & 0x63FF;
		for(u32 channel = 0; channel < 16; channel++)
		{
			if(!(pending & (1u << channel))) continue;
			REG32(EE_DMAC_STAT) = 1u << channel;
			runHandlers(g_dmacHandlers[channel], channel);
		}
	}
}

// ---- GS và linh tinh ----

static void sysSetGsCrt(Frame* f)
{
	// Lõi giả lập tự lấy chế độ hình từ tham số của syscall này; kernel chỉ cần đặt kiểu quét
	REG32(GS_SMODE2) = (ARG(f, 0) & 1) | ((ARG(f, 2) & 1) << 1);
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

static void sysExit(Frame* f)
{
	fatal("chuong trinh goi Exit", f, 0);
}

// ---- Bảng syscall ----

typedef void (*SyscallFn)(Frame*);

static const SyscallFn g_syscalls[0x80] = {
    [0x02] = sysSetGsCrt,
    [0x04] = sysExit,
    [0x10] = sysAddIntcHandler,
    [0x11] = sysRemoveIntcHandler,
    [0x12] = sysAddDmacHandler,
    [0x13] = sysRemoveDmacHandler,
    [0x14] = sysEnableIntc,
    [0x15] = sysDisableIntc,
    [0x16] = sysEnableDmac,
    [0x17] = sysDisableDmac,
    [0x1A] = sysEnableIntc,
    [0x1B] = sysDisableIntc,
    [0x1C] = sysEnableDmac,
    [0x1D] = sysDisableDmac,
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
    [0x64] = sysFlushCache,
    [0x68] = sysFlushCache,
    [0x70] = sysGsGetIMR,
    [0x71] = sysGsPutIMR,
    [0x73] = sysSetVSyncFlag,
    [0x7E] = sysMachineType,
    [0x7F] = sysGetMemorySize,
};

static void doSyscall(Frame* f)
{
	// Số hiệu nằm ở $v1; bản gọi từ trong hàm xử lý ngắt (tên có chữ i ở đầu) dùng số âm
	s32 number = (s32)f->gpr[REG_V1].w[0];
	if(number < 0) number = -number;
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

Frame* ee_exception(Frame* frame, u32 cause)
{
	u32 code = (cause >> 2) & 31;
	if(code == 8)
	{
		frame->epc += 4;
		doSyscall(frame);
	}
	else if(code == 0)
		doInterrupt(cause);
	else
		fatal("ngoai le khong xu ly", frame, cause);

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
	if(written - read > IOP_LOG_SIZE) read = written - IOP_LOG_SIZE;
	char text[2] = {0, 0};
	for(; read != written; read++)
	{
		text[0] = (char)REG8(EE_IOP_LOG + 8 + read % IOP_LOG_SIZE);
		bootPrint(text);
	}
}

// Chạy khi không còn luồng nào sẵn sàng
static void idleMain(void)
{
	for(;;) relayIopLog();
}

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

void ee_kernel_start(void)
{
	// Biến có giá trị đầu được chép từ ROM sang RAM, phần còn lại xóa về 0
	for(u32 i = 0; i < (u32)(_data_end - _data_start); i++) _data_start[i] = _data_rom[i];
	for(u8* p = _bss_start; p < _bss_end; p++) *p = 0;

	bootPrint("Game Center PS2 BIOS: kernel EE khoi dong\n");

	ee_set_status(SR_CU0 | SR_CU1 | SR_CU2 | SR_EXL);
	installVector(0x80000000u);
	installVector(0x80000080u);
	installVector(0x80000100u);
	installVector(0x80000180u);
	installVector(0x80000200u);

	// Che hết ngắt và xóa các cờ đang treo (ghi lại chính giá trị đọc được sẽ đảo các bit che đang bật về 0)
	REG32(EE_INTC_MASK) = REG32(EE_INTC_MASK);
	REG32(EE_INTC_STAT) = REG32(EE_INTC_STAT);
	REG32(EE_DMAC_STAT) = REG32(EE_DMAC_STAT);

	// Luồng rỗi (id 0): chạy khi không còn luồng nào sẵn sàng
	Thread* idle = &g_threads[0];
	idle->used = 1;
	idle->func = (u32)idleMain;
	idle->stack = (u32)g_idleStack;
	idle->stackSize = sizeof(g_idleStack);
	idle->initPriority = IDLE_PRIORITY;
	resetThread(idle, 0);
	idle->frame.status = SR_IDLE;
	makeReady(idle);

	// Luồng chính (id 1): tạm thời chạy chương trình tự thử; sau này là trình nạp game
	Thread* mainThread = &g_threads[1];
	mainThread->used = 1;
	mainThread->func = (u32)ee_selftest_main;
	mainThread->stack = 0x00100000u;
	mainThread->stackSize = 0x4000;
	mainThread->initPriority = 1;
	resetThread(mainThread, 0);
	makeReady(mainThread);

	g_current = mainThread;
	mainThread->status = THS_RUN;
	g_frame = &mainThread->frame;
	ee_resume(g_frame);
}
