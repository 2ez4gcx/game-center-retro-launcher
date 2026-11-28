// BIOS PS2 của Game Center: nhật ký của BIOS. Mã do dự án tự viết, không dùng mã của Sony.
// Chữ được ghi vào một vùng RAM cố định để trình chạy thử (test/runcore.c) đọc ra,
// vì core PCSX2 bản libretro không in những gì ghi ra cổng nối tiếp của EE.
#include "ee_hw.h"
#include "ee_kernel.h"

#define LOG_MAGIC 0x47434C47u
#define LOG_SIZE 0xFFF8u

struct BootLog
{
	u32 magic;
	u32 written; // tổng số ký tự đã ghi, tăng mãi; vị trí ghi là written % LOG_SIZE
	char text[LOG_SIZE];
};

#define BOOT_LOG ((volatile struct BootLog*)EE_BOOT_LOG)

static void putChar(char c)
{
	volatile struct BootLog* log = BOOT_LOG;
	if(log->magic != LOG_MAGIC)
	{
		log->written = 0;
		log->magic = LOG_MAGIC;
	}
	log->text[log->written % LOG_SIZE] = c;
	log->written++;
	REG8(EE_SIO_TXFIFO) = (u8)c;
}

void bootPrint(const char* text)
{
	while(*text) putChar(*text++);
}

void bootPrintHex(u32 value)
{
	static const char digits[] = "0123456789abcdef";
	for(int shift = 28; shift >= 0; shift -= 4) putChar(digits[(value >> shift) & 15]);
}

void bootPrintDec(s32 value)
{
	char buffer[12];
	int length = 0;
	u32 rest = value < 0 ? (u32)(-value) : (u32)value;
	if(value < 0) putChar('-');
	do
	{
		buffer[length++] = (char)('0' + rest % 10);
		rest /= 10;
	} while(rest);
	while(length) putChar(buffer[--length]);
}
