// BIOS PS2 của Game Center: chương trình tự thử kernel EE, chạy như luồng chính ở chế độ người dùng.
// Chỉ gọi kernel qua syscall, như một game. In "selftest: XONG" nếu mọi bước đúng; trả về số phép kiểm sai.
#include "ee_hw.h"
#include "ee_kernel.h"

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

static u8 g_workerStack[0x2000] __attribute__((aligned(16)));
static s32 g_semaWorker;
static s32 g_semaVblank;
static volatile s32 g_vblankCount;
static volatile s32 g_workerSteps;
static s32 g_failures;

static void check(const char* what, s32 got, s32 want)
{
	bootPrint(got == want ? "  dung: " : "  SAI:  ");
	bootPrint(what);
	bootPrint(" = ");
	bootPrintDec(got);
	if(got != want)
	{
		bootPrint(" (mong doi ");
		bootPrintDec(want);
		bootPrint(")");
		g_failures++;
	}
	bootPrint("\n");
}

// Luồng phụ, ưu tiên thấp hơn luồng chính: chỉ chạy khi luồng chính đang chờ
static void worker(u32 arg)
{
	g_workerSteps = (s32)arg;
	ee_sys(0x42, (u32)g_semaWorker, 0, 0, 0); // SignalSema: luồng chính chạy lại ngay
	g_workerSteps++;
	ee_sys(0x33, 1, 0, 0, 0); // WakeupThread(luồng chính)
	g_workerSteps++;
	// Trả về: rơi vào đoạn gọi ExitThread của kernel
}

// Hàm xử lý ngắt quét dọc: chạy trong kernel, gọi syscall bản "i"
static s32 onVblank(u32 cause, u32 arg)
{
	g_vblankCount++;
	ee_sys(-0x43, arg, 0, 0, 0); // iSignalSema
	return 0;
}

// Hàm hẹn giờ: chạy trong kernel khi tới hẹn, nhận (id, thời gian đã hẹn, tham số)
static volatile s32 g_alarmCalls, g_alarmId, g_alarmTime;
static void onAlarm(s32 id, u32 time, u32 arg)
{
	g_alarmCalls++;
	g_alarmId = id;
	g_alarmTime = (s32)time;
	ee_sys(-0x43, arg, 0, 0, 0); // iSignalSema
}

s32 ee_selftest_main(void)
{
	bootPrint("selftest: bat dau\n");
	check("GetThreadId", ee_sys(0x2F, 0, 0, 0, 0), 1);
	check("GetMemorySize", ee_sys(0x7F, 0, 0, 0, 0), 0x02000000);

	SemaParam semaParam = {0, 1, 0, 0, 0, 0};
	g_semaWorker = ee_sys(0x40, (u32)&semaParam, 0, 0, 0);
	g_semaVblank = ee_sys(0x40, (u32)&semaParam, 0, 0, 0);
	check("CreateSema thu hai", g_semaVblank, g_semaWorker + 1);
	check("PollSema khi dem bang 0", ee_sys(0x45, (u32)g_semaWorker, 0, 0, 0), -1);

	ThreadParam threadParam = {0, (u32)worker, (u32)g_workerStack, sizeof(g_workerStack), 0, 2, 0, 0, 0};
	s32 workerId = ee_sys(0x20, (u32)&threadParam, 0, 0, 0);
	check("CreateThread", workerId, 2);
	check("StartThread", ee_sys(0x22, (u32)workerId, 100, 0, 0), workerId);
	check("luong phu chua chay khi luong chinh con chay", g_workerSteps, 0);

	// Chờ semaphore: luồng chính nhường, luồng phụ chạy tới SignalSema rồi bị luồng chính giành lại
	check("WaitSema", ee_sys(0x44, (u32)g_semaWorker, 0, 0, 0), g_semaWorker);
	check("luong phu dung ngay sau SignalSema", g_workerSteps, 100);

	// Ngủ: luồng phụ chạy tiếp, gọi WakeupThread
	check("SleepThread", ee_sys(0x32, 0, 0, 0, 0), 1);
	check("luong phu dung ngay sau WakeupThread", g_workerSteps, 101);
	check("ChangeThreadPriority tra ve uu tien cu", ee_sys(0x29, 0, 3, 0, 0), 1);
	check("luong phu chay het khi luong chinh ha uu tien", g_workerSteps, 102);
	check("ReferThreadStatus luong phu da ngu", ee_sys(0x30, (u32)workerId, 0, 0, 0), 0x10);
	check("DeleteThread", ee_sys(0x21, (u32)workerId, 0, 0, 0), workerId);

	// Ngắt quét dọc: hàm xử lý báo semaphore, luồng chính chờ 5 lần
	s32 handlerId = ee_sys(0x10, INTC_VBLANK_START, (u32)onVblank, 0, (u32)g_semaVblank);
	check("AddIntcHandler", handlerId > 0, 1);
	check("EnableIntc", ee_sys(0x14, INTC_VBLANK_START, 0, 0, 0), 1);
	check("EnableIntc lan hai", ee_sys(0x14, INTC_VBLANK_START, 0, 0, 0), 0);
	for(int i = 0; i < 5; i++) ee_sys(0x44, (u32)g_semaVblank, 0, 0, 0);
	check("so lan ngat quet doc sau 5 lan cho", g_vblankCount, 5);
	check("DisableIntc", ee_sys(0x15, INTC_VBLANK_START, 0, 0, 0), 1);
	check("RemoveIntcHandler", ee_sys(0x11, INTC_VBLANK_START, (u32)handlerId, 0, 0), 0);

	// Hẹn giờ: 100 dòng quét ngang (chưa tới nửa khung hình); hàm hẹn giờ báo semaphore cho luồng chính
	s32 alarmId = ee_sys(0x18, 100, (u32)onAlarm, (u32)g_semaVblank, 0);
	check("SetAlarm", alarmId >= 0, 1);
	ee_sys(0x44, (u32)g_semaVblank, 0, 0, 0);
	check("ham hen gio duoc goi mot lan", g_alarmCalls, 1);
	check("ham hen gio nhan dung id", g_alarmId == alarmId, 1);
	check("ham hen gio nhan dung thoi gian", g_alarmTime, 100);
	check("ReleaseAlarm lan hen da xong", ee_sys(0x19, (u32)alarmId, 0, 0, 0), -1);
	alarmId = ee_sys(0x18, 30000, (u32)onAlarm, (u32)g_semaVblank, 0);
	check("ReleaseAlarm lan hen chua toi", ee_sys(0x19, (u32)alarmId, 0, 0, 0), 0);
	check("ham hen gio khong bi goi them", g_alarmCalls, 1);

	bootPrint(g_failures ? "selftest: CO LOI\n" : "selftest: XONG\n");
	return g_failures;
}
