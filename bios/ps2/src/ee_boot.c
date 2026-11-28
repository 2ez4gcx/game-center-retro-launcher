// BIOS PS2 của Game Center: phần khởi động phía EE, chạy thẳng từ ROM.
// Mã do dự án tự viết, không dùng mã của Sony.
#include "ee_hw.h"

// Nhật ký của BIOS: một vùng RAM cố định để trình chạy thử (test/runcore.c) đọc ra,
// vì core PCSX2 bản libretro không in những gì ghi ra cổng nối tiếp của EE.
#define LOG_MAGIC 0x47434C47u
#define LOG_SIZE 0xFFF8u

struct BootLog
{
	unsigned int magic;
	unsigned int written; // tổng số ký tự đã ghi, tăng mãi; vị trí ghi là written % LOG_SIZE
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
	REG8(EE_SIO_TXFIFO) = (unsigned char)c;
}

void bootPrint(const char* text)
{
	while(*text) putChar(*text++);
}

void bootPrintHex(unsigned int value)
{
	static const char digits[] = "0123456789abcdef";
	for(int shift = 28; shift >= 0; shift -= 4) putChar(digits[(value >> shift) & 15]);
}

void ee_boot(void)
{
	bootPrint("Game Center PS2 BIOS: EE khoi dong\n");
	for(;;)
	{
	}
}
