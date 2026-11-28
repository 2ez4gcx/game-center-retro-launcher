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

void iopPutChar(char c)
{
	LOG->text[LOG->written % IOP_LOG_SIZE] = c;
	LOG->written++;
}

void iopPrint(const char* text)
{
	while(*text) iopPutChar(*text++);
}

void iopPrintHex(u32 value, int digits)
{
	static const char table[] = "0123456789abcdef";
	for(int shift = (digits - 1) * 4; shift >= 0; shift -= 4) iopPutChar(table[(value >> shift) & 15]);
}

static u8 g_sector[2048] __attribute__((aligned(16)));

// Đọc các sector 2048 byte từ đĩa vào RAM của IOP, chờ tới khi xong. Trả về 0 nếu được.
int iopReadSectors(u32 lsn, u32 count, void* buffer)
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

void iop_reboot(const char* command);

static u32 g_eeReceive; // vùng nhận gói lệnh phía EE, do EE báo trong gói khởi tạo

// Gửi sang EE trong một lần: (tùy chọn) một khối dữ liệu tới địa chỉ bất kỳ của EE, rồi một gói lệnh SIF tới vùng nhận của EE.
// Mỗi khối là một thẻ 16 byte: địa chỉ dữ liệu trong RAM của IOP kèm cờ, số từ; rồi thẻ cho EE: số quadword kèm cờ, địa chỉ đích.
// Chỉ khối cuối mang cờ kết thúc và báo ngắt, để hàm xử lý phía EE chạy đúng một lần khi mọi thứ đã tới nơi.
static void sifSend(const u32* packet, u32 words, u32 dataAddress, u32 dataBytes, u32 eeDataAddress)
{
	volatile u32* tag = (volatile u32*)(0xA0000000u + IOP_SIF_SEND);
	volatile u32* body = tag + 8;
	for(u32 i = 0; i < words; i++) body[i] = packet[i];
	u32 first = IOP_SIF_SEND + 16;
	if(dataBytes)
	{
		u32 dataWords = (dataBytes + 3) / 4;
		tag[0] = dataAddress & 0x00FFFFFFu;
		tag[1] = dataWords;
		tag[2] = ((dataWords + 3) / 4) | 0x10000000u;
		tag[3] = eeDataAddress & 0x1FFFFFFFu;
		first = IOP_SIF_SEND;
	}
	tag[4] = (IOP_SIF_SEND + 32) | 0xC0000000u;
	tag[5] = words;
	tag[6] = ((words + 3) / 4) | 0x80000000u;
	tag[7] = g_eeReceive & 0x1FFFFFFFu;
	REG32(IOP_DMA_PCR2) |= 0x800;
	REG32(IOP_DMA9_TADR) = first;
	REG32(IOP_DMA9_CHCR) = 0x01000701;
	while(REG32(IOP_DMA9_CHCR) & IOP_DMA_START)
	{
	}
}

// ---- RPC: game (phía EE) gọi dịch vụ chạy phía IOP ----
// Giao thức là của thư viện SIF RPC trong game: "gắn" (0x80000009) tới một dịch vụ theo số hiệu, rồi "gọi" (0x8000000A)
// với số hàm và dữ liệu; IOP báo xong bằng gói 0x80000008.

#define SIF_CMD_RPC_END 0x80000008u
#define SIF_CMD_RPC_BIND 0x80000009u
#define SIF_CMD_RPC_CALL 0x8000000Au

// Vùng đệm trong RAM của IOP: game gửi dữ liệu của lời gọi vào RPC_BUFFER, kết quả dựng ở RPC_RESULT
#define RPC_BUFFER 0x00014000u
#define RPC_RESULT 0x00018000u
#define RPC_RESULT_MAX 0x4000u

// Một dịch vụ: nhận số hàm và dữ liệu gửi, ghi kết quả; trả về 0 nếu biết hàm này
static int rpcService(u32 service, u32 function, const u32* send, u32 sendSize, u32* result, u32 resultSize)
{
	(void)service;
	(void)function;
	(void)send;
	(void)sendSize;
	(void)result;
	(void)resultSize;
	return -1;
}

static void rpcEnd(const u32* packet, u32 command, u32 server, u32 resultBytes, u32 eeResultAddress)
{
	u32 reply[12] = {0x30, 0, SIF_CMD_RPC_END, 0, packet[4], packet[5], packet[6], packet[7], command, server, RPC_BUFFER, RPC_BUFFER};
	sifSend(reply, 12, RPC_RESULT, resultBytes, eeResultAddress);
}

static void rpcBind(const u32* packet)
{
	u32 service = packet[8];
	iopPrint("IOP: RPC gan dich vu ");
	iopPrintHex(service, 8);
	iopPrint("\n");
	// "Con trỏ dịch vụ" trả về cho game chỉ để game gửi lại trong mỗi lời gọi: dùng luôn số hiệu dịch vụ
	rpcEnd(packet, SIF_CMD_RPC_BIND, service, 0, 0);
}

static void rpcCall(const u32* packet)
{
	u32 function = packet[8];
	u32 sendSize = packet[9];
	u32 eeResult = packet[10];
	u32 resultSize = packet[11];
	u32 service = packet[13];
	const u32* send = (const u32*)(0xA0000000u + RPC_BUFFER);
	u32* result = (u32*)(0xA0000000u + RPC_RESULT);
	if(resultSize > RPC_RESULT_MAX) resultSize = RPC_RESULT_MAX;
	for(u32 i = 0; i < (resultSize + 3) / 4; i++) result[i] = 0;
	if(rpcService(service, function, send, sendSize, result, resultSize) != 0)
	{
		iopPrint("IOP: RPC chua viet: dich vu ");
		iopPrintHex(service, 8);
		iopPrint(" ham ");
		iopPrintHex(function, 8);
		iopPrint(" gui ");
		iopPrintHex(sendSize, 4);
		iopPrint(" nhan ");
		iopPrintHex(resultSize, 4);
		iopPrint(" du lieu:");
		for(u32 i = 0; i < 6 && i * 4 < sendSize; i++)
		{
			iopPrint(" ");
			iopPrintHex(send[i], 8);
		}
		iopPrint("\n");
	}
	rpcEnd(packet, SIF_CMD_RPC_CALL, service, resultSize, eeResult);
}

// Xử lý một gói lệnh SIF vừa nhận từ EE
static void sifHandle(const u32* packet)
{
	u32 command = packet[2];
	u32 option = packet[3];
	if(command == SIF_CMD_INIT && option == 0)
	{
		g_eeReceive = packet[4];
		iopPrint("IOP: SIF khoi tao, vung nhan cua EE = ");
		iopPrintHex(g_eeReceive, 8);
		iopPrint("\n");
	}
	else if(command == SIF_CMD_INIT)
	{
		// Thư viện RPC của game chờ ô trạng thái số 0 khác 0 thì mới chạy tiếp
		u32 reply[6] = {0x18, 0, SIF_CMD_SET_SREG, 0, 0, 1};
		sifSend(reply, 6, 0, 0, 0);
		iopPrint("IOP: SIF RPC khoi tao, da tra loi\n");
	}
	else if(command == SIF_CMD_RPC_BIND)
		rpcBind(packet);
	else if(command == SIF_CMD_RPC_CALL)
		rpcCall(packet);
	else if(command == SIF_CMD_RESET)
	{
		iopPrint("IOP: lenh khoi dong lai IOP: ");
		iopPrint((const char*)(packet + 6));
		iopPrint("\n");
		iop_reboot((const char*)(packet + 6));
	}
	else
	{
		iopPrint("IOP: goi SIF chua xu ly, lenh ");
		iopPrintHex(command, 8);
		iopPrint(" ");
		iopPrintHex(option, 8);
		iopPrint(" du lieu:");
		for(int i = 4; i < 10; i++)
		{
			iopPrint(" ");
			iopPrintHex(packet[i], 8);
		}
		iopPrint("\n");
	}
}

void iop_boot(void)
{
	LOG->written = 0;
	LOG->magic = IOP_LOG_MAGIC;
	iopPrint("IOP: khoi dong, loai dia 0x");
	iopPrintHex(REG8(CDVD_DISC_TYPE), 2);
	iopPrint("\n");

	// Sector 16 của đĩa ISO 9660 là bảng mô tả đĩa: tên đĩa nằm ở byte 40, dài 32 byte
	if(iopReadSectors(16, 1, g_sector) == 0)
	{
		iopPrint("IOP: doc duoc sector 16, ten dia: ");
		for(int i = 40; i < 72; i++) iopPutChar((char)g_sector[i]);
		iopPrint("\n");
	}
	else
		iopPrint("IOP: doc sector 16 THAT BAI\n");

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
		mailbox[MAILBOX_RESULT / 4] = (u32)iopReadSectors(mailbox[MAILBOX_LSN / 4], count, (void*)(0xA0000000u + MAILBOX_DATA_OFFSET));
		mailbox[MAILBOX_COMMAND / 4] = 0;
	}
}

// Ngoại lệ của IOP trong lúc vectơ còn nằm trong ROM (xem reset.S)
void iop_rom_exception(u32 cause, u32 epc, u32 ra)
{
	iopPrint("IOP: NGOAI LE cause=");
	iopPrintHex(cause, 8);
	iopPrint(" epc=");
	iopPrintHex(epc, 8);
	iopPrint(" ra=");
	iopPrintHex(ra, 8);
	iopPrint("\n");
}
