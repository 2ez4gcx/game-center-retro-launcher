// BIOS PS2 của Game Center: kernel phía EE. Mã do dự án tự viết, không dùng mã của Sony.
#pragma once

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

// Một thanh ghi 128 bit của EE; w[0] là 32 bit thấp
typedef struct
{
	u32 w[4];
} Reg128;

// Ngữ cảnh CPU lưu khi vào ngoại lệ. Bố cục phải khớp các hằng FRAME_* trong ee_vectors.S.
typedef struct Frame
{
	Reg128 gpr[32]; // 0x000
	u32 hi[2];      // 0x200
	u32 lo[2];      // 0x208
	u32 hi1[2];     // 0x210
	u32 lo1[2];     // 0x218
	u32 sa;         // 0x220
	u32 epc;        // 0x224
	u32 status;     // 0x228
	u32 fcr31;      // 0x22C
	u32 fpr[32];    // 0x230
} Frame;            // 0x2B0

enum
{
	REG_V0 = 2,
	REG_V1 = 3,
	REG_A0 = 4,
	REG_A1 = 5,
	REG_A2 = 6,
	REG_A3 = 7,
	REG_GP = 28,
	REG_SP = 29,
	REG_RA = 31,
};

// Thanh ghi Status của COP0
#define SR_IE 0x00000001u
#define SR_EXL 0x00000002u
#define SR_ERL 0x00000004u
#define SR_KSU_USER 0x00000010u
#define SR_IM_INTC 0x00000400u
#define SR_IM_DMAC 0x00000800u
#define SR_EIE 0x00010000u
#define SR_EDI 0x00020000u
#define SR_BEV 0x00400000u
#define SR_CU0 0x10000000u
#define SR_CU1 0x20000000u
#define SR_CU2 0x40000000u

// Status của chương trình thường: chế độ người dùng, mở ngắt INTC và DMAC, dùng được FPU và VU0, cho phép EI/DI.
// Có sẵn EXL vì ngữ cảnh luôn được phục hồi bằng lệnh eret (eret tự xóa EXL).
#define SR_USER (SR_CU0 | SR_CU1 | SR_CU2 | SR_EDI | SR_EIE | SR_IM_INTC | SR_IM_DMAC | SR_KSU_USER | SR_IE | SR_EXL)
// Status của luồng rỗi: như trên nhưng ở chế độ kernel
#define SR_IDLE (SR_CU0 | SR_CU1 | SR_CU2 | SR_EIE | SR_IM_INTC | SR_IM_DMAC | SR_IE | SR_EXL)

// Trong ee_vectors.S
extern u32 g_nest;      // độ sâu ngoại lệ lồng nhau; 0 = đang chạy mã của luồng
extern Frame* g_frame;  // ngữ cảnh của luồng đang chạy
void ee_exc_entry(void);
void ee_resume(Frame* frame) __attribute__((noreturn));
s32 ee_call_user(u32 func, u32 arg0, u32 arg1, u32 gp);
s32 ee_call_user3(u32 func, u32 arg0, u32 arg1, u32 gp, u32 arg2);
void ee_call_frame(u32 func, Frame* frame);
void ee_thread_exit_stub(void);
void ee_idle_loop(void);
u32 ee_get_status(void);
void ee_set_status(u32 value);
void ee_tlb_write(u32 index, u32 pageMask, u32 entryHi, u32 entryLo0, u32 entryLo1);

// Trong ee_user.S: gọi syscall từ mã chạy ở chế độ người dùng
s32 ee_sys(s32 number, u32 a0, u32 a1, u32 a2, u32 a3);

// Trong ee_log.c
void bootPrint(const char* text);
void bootPrintHex(u32 value);
void bootPrintDec(s32 value);

// Trong ee_kernel.c
void ee_kernel_start(void);
Frame* ee_exception(Frame* frame, u32 cause);

// Trong ee_selftest.c: chương trình tự thử, trình nạp game gọi trước khi nạp game
s32 ee_selftest_main(void);
