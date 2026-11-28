// BIOS PS2 của Game Center: phần khởi động phía IOP. Mã do dự án tự viết, không dùng mã của Sony.
// IOP là CPU R3000 (MIPS I): các file iop_*.c được dịch riêng cho MIPS I và không gọi sang mã của EE.
#include "iop_hw.h"
#include "mailbox.h"

struct IopLog
{
	u32 magic;
	u32 written;
	char text[IOP_LOG_SIZE];
};

#define LOG ((volatile struct IopLog*)IOP_LOG_ADDR)

static void putChar(char c)
{
	LOG->text[LOG->written % IOP_LOG_SIZE] = c;
	LOG->written++;
}

static void print(const char* text)
{
	while(*text) putChar(*text++);
}

static void printHex(u32 value, int digits)
{
	static const char table[] = "0123456789abcdef";
	for(int shift = (digits - 1) * 4; shift >= 0; shift -= 4) putChar(table[(value >> shift) & 15]);
}

static u8 g_sector[2048] __attribute__((aligned(16)));

// Đọc các sector 2048 byte từ đĩa vào RAM của IOP, chờ tới khi xong. Trả về 0 nếu được.
static int readSectors(u32 lsn, u32 count, void* buffer)
{
	while(!(REG8(CDVD_NREADY) & 0x40))
	{
	}
	REG8(CDVD_INTR_STAT) = 1;

	REG32(IOP_DMA_PCR) |= 0x8000; // bật kênh 3
	REG32(IOP_DMA3_MADR) = (u32)buffer & 0x1FFFFF;
	REG32(IOP_DMA3_BCR) = (count << 16) | (2048 / 4);
	REG32(IOP_DMA3_CHCR) = 0x41000200;

	// Tham số: số sector bắt đầu (4 byte), số sector (4 byte), số lần thử lại, tốc độ (0 = tự chọn), kiểu sector (0 = 2048 byte)
	for(int i = 0; i < 4; i++) REG8(CDVD_NREADY) = (u8)(lsn >> (i * 8));
	for(int i = 0; i < 4; i++) REG8(CDVD_NREADY) = (u8)(count >> (i * 8));
	REG8(CDVD_NREADY) = 0;
	REG8(CDVD_NREADY) = 0;
	REG8(CDVD_NREADY) = 0;
	REG8(CDVD_NCMD) = CDVD_NCMD_READ;

	while(!(REG8(CDVD_INTR_STAT) & 1))
	{
	}
	REG8(CDVD_INTR_STAT) = 1;
	return REG8(CDVD_ERROR) ? -1 : 0;
}

static u32 g_eeReceive; // vùng nhận gói lệnh phía EE, do EE báo trong gói khởi tạo

// Gửi một gói lệnh SIF (số từ 32 bit cho trước) sang vùng nhận của EE, chờ gửi xong
static void sifSend(const u32* packet, u32 words)
{
	volatile u32* tag = (volatile u32*)(0xA0000000u + IOP_SIF_SEND);
	volatile u32* body = tag + 4;
	for(u32 i = 0; i < words; i++) body[i] = packet[i];
	// Thẻ của IOP: địa chỉ dữ liệu kèm cờ kết thúc, số từ; tiếp theo là thẻ cho EE: số quadword kèm cờ báo ngắt, địa chỉ đích
	tag[0] = (IOP_SIF_SEND + 16) | 0xC0000000u;
	tag[1] = words;
	tag[2] = ((words + 3) / 4) | 0x80000000u;
	tag[3] = g_eeReceive & 0x1FFFFFFFu;
	REG32(IOP_DMA_PCR2) |= 0x800;
	REG32(IOP_DMA9_TADR) = IOP_SIF_SEND;
	REG32(IOP_DMA9_CHCR) = 0x01000701;
	while(REG32(IOP_DMA9_CHCR) & IOP_DMA_START)
	{
	}
}

// Xử lý một gói lệnh SIF vừa nhận từ EE
static void sifHandle(const u32* packet)
{
	u32 command = packet[2];
	u32 option = packet[3];
	if(command == SIF_CMD_INIT && option == 0)
	{
		g_eeReceive = packet[4];
		print("IOP: SIF khoi tao, vung nhan cua EE = ");
		printHex(g_eeReceive, 8);
		print("\n");
	}
	else if(command == SIF_CMD_INIT)
	{
		// Thư viện RPC của game chờ ô trạng thái số 0 khác 0 thì mới chạy tiếp
		u32 reply[6] = {0x18, 0, SIF_CMD_SET_SREG, 0, 0, 1};
		sifSend(reply, 6);
		print("IOP: SIF RPC khoi tao, da tra loi\n");
	}
	else if(command == SIF_CMD_RESET)
	{
		print("IOP: lenh khoi dong lai IOP: ");
		print((const char*)(packet + 6));
		print("\n");
	}
	else
	{
		print("IOP: goi SIF chua xu ly, lenh ");
		printHex(command, 8);
		print(" ");
		printHex(option, 8);
		print(" du lieu:");
		for(int i = 4; i < 10; i++)
		{
			print(" ");
			printHex(packet[i], 8);
		}
		print("\n");
	}
}

void iop_boot(void)
{
	LOG->written = 0;
	LOG->magic = IOP_LOG_MAGIC;
	print("IOP: khoi dong, loai dia 0x");
	printHex(REG8(CDVD_DISC_TYPE), 2);
	print("\n");

	// Sector 16 của đĩa ISO 9660 là bảng mô tả đĩa: tên đĩa nằm ở byte 40, dài 32 byte
	if(readSectors(16, 1, g_sector) == 0)
	{
		print("IOP: doc duoc sector 16, ten dia: ");
		for(int i = 40; i < 72; i++) putChar((char)g_sector[i]);
		print("\n");
	}
	else
		print("IOP: doc sector 16 THAT BAI\n");

	// Phục vụ trình nạp game phía EE: đọc sector theo yêu cầu vào vùng đệm
	volatile u32* mailbox = (volatile u32*)(0xA0000000u + MAILBOX_OFFSET);
	mailbox[MAILBOX_COMMAND / 4] = 0;
	mailbox[MAILBOX_READY / 4] = MAILBOX_MAGIC;
	// SIF: báo cho EE biết IOP đã sẵn sàng và gói lệnh gửi vào đâu, rồi chờ gói đầu tiên trên DMA kênh 10
	REG32(IOP_SIF_SMCOM) = IOP_SIF_RECEIVE;
	REG32(IOP_SIF_SMFLG) = 0x10000 | 0x20000 | 0x40000;
	REG32(IOP_DMA_PCR2) |= 0x8000;
	REG32(IOP_DMA10_BCR) = 32;
	REG32(IOP_DMA10_CHCR) = 0x41000300;

	for(;;)
	{
		// Gói từ EE đã tới: ghi lại vài từ đầu rồi chờ gói kế
		if(!(REG32(IOP_DMA10_CHCR) & IOP_DMA_START))
		{
			sifHandle((const u32*)(0xA0000000u + IOP_SIF_RECEIVE));
			REG32(IOP_DMA10_CHCR) = 0x41000300;
		}
		if(mailbox[MAILBOX_COMMAND / 4] != MAILBOX_CMD_READ) continue;
		u32 count = mailbox[MAILBOX_COUNT / 4];
		if(count > MAILBOX_MAX_SECTORS) count = MAILBOX_MAX_SECTORS;
		mailbox[MAILBOX_RESULT / 4] = (u32)readSectors(mailbox[MAILBOX_LSN / 4], count, (void*)(0xA0000000u + MAILBOX_DATA_OFFSET));
		mailbox[MAILBOX_COMMAND / 4] = 0;
	}
}
