// BIOS PS2 của Game Center: module GCVBLANK. Mã do dự án tự viết, không dùng mã của Sony.
// Cung cấp thư viện "vblank" cho các module IOP trên đĩa game (module tay cầm đăng ký hàm chạy mỗi lần quét dọc).
// Nạp sau THREADMAN của game vì các hàm chờ dùng cờ sự kiện của nó.
// Tên thư viện, số thứ tự hàm và tham số là giao diện mà các module đó nhập vào; dữ kiện lấy từ tài liệu của dự án ps2sdk.
#include "iop_hw.h"

// Hàm nhập (xem iop_gcvblank_asm.S)
int RegisterLibraryEntries(void* table);
int RegisterIntrHandler(int irq, int mode, int (*handler)(void*), void* arg);
int EnableIntr(int irq);
int CpuSuspendIntr(int* state);
int CpuResumeIntr(int state);
int CreateEventFlag(void* param);
int iSetEventFlag(int id, u32 bits);
int iClearEventFlag(int id, u32 bits);
int WaitEventFlag(int id, u32 bits, int mode, u32* result);

#define IRQ_VBLANK_START 0
#define IRQ_VBLANK_END 11

// Bit của cờ sự kiện: đang trong quãng quét dọc / đang ngoài quãng quét dọc
#define EVENT_START 1
#define EVENT_END 2
#define WAIT_OR 1

#define MAX_HANDLERS 16

struct VblankHandler
{
	int (*function)(void*);
	void* arg;
	int priority;
};

// Hàng 0: bắt đầu quét dọc; hàng 1: kết thúc quét dọc. Mỗi hàng xếp theo độ ưu tiên tăng dần.
static struct VblankHandler g_handlers[2][MAX_HANDLERS];
static int g_handlerCount[2];
static int g_event = -1;

static int vblankInterrupt(void* arg)
{
	int which = (int)arg;
	if(g_event >= 0)
	{
		iClearEventFlag(g_event, which == 0 ? ~(u32)EVENT_END : ~(u32)EVENT_START);
		iSetEventFlag(g_event, which == 0 ? EVENT_START : EVENT_END);
	}
	for(int i = 0; i < g_handlerCount[which]; i++) g_handlers[which][i].function(g_handlers[which][i].arg);
	return 1;
}

// RegisterVblankHandler(startend, priority, handler, arg): startend 0 = lúc bắt đầu quét dọc, 1 = lúc kết thúc
static int registerVblankHandler(int startEnd, int priority, int (*handler)(void*), void* arg)
{
	int state;
	int which = startEnd ? 1 : 0;
	CpuSuspendIntr(&state);
	int count = g_handlerCount[which];
	if(count >= MAX_HANDLERS)
	{
		CpuResumeIntr(state);
		return -1;
	}
	int position = count;
	while(position > 0 && g_handlers[which][position - 1].priority > priority)
	{
		g_handlers[which][position] = g_handlers[which][position - 1];
		position--;
	}
	g_handlers[which][position].function = handler;
	g_handlers[which][position].arg = arg;
	g_handlers[which][position].priority = priority;
	g_handlerCount[which] = count + 1;
	CpuResumeIntr(state);
	return 0;
}

static int releaseVblankHandler(int startEnd, int (*handler)(void*))
{
	int state;
	int which = startEnd ? 1 : 0;
	int result = -1;
	CpuSuspendIntr(&state);
	for(int i = 0; i < g_handlerCount[which]; i++)
	{
		if(g_handlers[which][i].function != handler) continue;
		for(int j = i; j + 1 < g_handlerCount[which]; j++) g_handlers[which][j] = g_handlers[which][j + 1];
		g_handlerCount[which]--;
		result = 0;
		break;
	}
	CpuResumeIntr(state);
	return result;
}

static void waitEvent(u32 bits)
{
	u32 result;
	if(g_event >= 0) WaitEventFlag(g_event, bits, WAIT_OR, &result);
}

// Chờ tới lần bắt đầu / kết thúc quét dọc kế tiếp
static void waitVblankStart(void)
{
	waitEvent(EVENT_END);
	waitEvent(EVENT_START);
}

static void waitVblankEnd(void)
{
	waitEvent(EVENT_START);
	waitEvent(EVENT_END);
}

// Chờ tới khi đang ở trong / ở ngoài quãng quét dọc
static void waitVblank(void)
{
	waitEvent(EVENT_START);
}

static void waitNonVblank(void)
{
	waitEvent(EVENT_END);
}

static int returnZero(void)
{
	return 0;
}

struct ExportTable
{
	u32 magic;
	u32 next;
	u16 version;
	u16 flags;
	char name[8];
	void* functions[12];
};

int _module_start(void);
#define F(function) ((void*)(function))

static struct ExportTable g_vblankExports = {
    0x41C00000u, 0, 0x0101, 0, "vblank",
    {
        F(_module_start), F(returnZero), F(returnZero), F(returnZero),
        F(waitVblankStart), F(waitVblankEnd), F(waitVblank), F(waitNonVblank),
        F(registerVblankHandler), F(releaseVblankHandler),
        0,
    }};

int gcvblank_start(void)
{
	u32 eventParam[3] = {0, 0, 0}; // thuộc tính, tùy chọn, giá trị đầu
	g_event = CreateEventFlag(eventParam);
	RegisterIntrHandler(IRQ_VBLANK_START, 1, vblankInterrupt, (void*)0);
	RegisterIntrHandler(IRQ_VBLANK_END, 1, vblankInterrupt, (void*)1);
	EnableIntr(IRQ_VBLANK_START);
	EnableIntr(IRQ_VBLANK_END);
	RegisterLibraryEntries(&g_vblankExports);
	return 0;
}
