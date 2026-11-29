// BIOS PS2 của Game Center: khởi động lại IOP bằng ảnh IOPRP trên đĩa game. Mã do dự án tự viết, không dùng mã của Sony.
//
// Game ra lệnh "rom0:UDNL cdrom0:\...\IOPRPxxx.IMG": IOP phải khởi động lại, dùng các module trong ảnh đó (của game)
// thay cho module cùng tên trong ROM. Việc ở đây: đọc ảnh từ đĩa, lập danh sách module theo thứ tự khởi động
// (ưu tiên ảnh của game, thiếu thì lấy trong ROM của BIOS), nạp SYSMEM và LOADCORE rồi trao quyền cho LOADCORE;
// LOADCORE tự nạp các module còn lại.
//
// Giao diện với SYSMEM / LOADCORE (struct ResetData, phần đầu 0x30 byte trước mỗi module, định dạng IRX) là giao diện
// nhị phân của các module đó; dữ kiện lấy từ tài liệu và mã nguồn mở của dự án ps2sdk, mã ở đây viết lại từ đầu.
#include "iop_hw.h"

void iopPrint(const char* text);
void iopPrintHex(u32 value, int digits);
int iopReadSectors(u32 lsn, u32 count, void* buffer);

#define SECTOR 2048u
#define ROM_BASE 0xBFC00000u

// Bố trí RAM của IOP (2 MB) sau khi khởi động lại
#define SYSMEM_START 0x00000800u // SYSMEM nạp ở đây; từ đó trở lên do SYSMEM quản lý
#define IMAGE_BUFFER 0x001B0000u // ảnh IOPRP đọc từ đĩa, kèm ResetData và danh sách module ở cuối
#define IMAGE_MAX 0x00048000u
#define MAX_MODULES 32

// Dữ liệu trao cho LOADCORE
typedef struct
{
	u32 memSizeMb;       // cỡ RAM tính bằng MB
	u32 bootMode;        // 3 = khởi động lại bằng ảnh cập nhật
	const char* command; // dòng lệnh của trình cập nhật, không dùng
	u32 startAddress;    // nơi SYSMEM được nạp
	u32 imageBuffer;     // vùng chứa ảnh IOPRP, LOADCORE giữ chỗ rồi tự giải phóng
	u32 imageBufferSize;
	u32 moduleCount;
	const void** modules; // con trỏ tới từng file module, kết thúc bằng 0
} ResetData;

// Phần đầu 0x30 byte mà LOADCORE chờ sẵn ngay trước mỗi module đã nạp
typedef struct
{
	u32 next;
	const char* name;
	u16 version;
	u16 newFlags;
	u16 id;
	u16 flags;
	u32 entry;
	u32 gp;
	u32 textStart;
	u32 textSize;
	u32 dataSize;
	u32 bssSize;
	u32 unused[2];
} ModuleHeader;

// Thứ tự khởi động. GCIOP, GCVBLANK, GCSIFINI là module của BIOS; các tên khác tìm trong ảnh của game trước.
static const char* const g_bootOrder[] = {
    "SYSMEM", "LOADCORE", "GCIOP", "TIMEMANI", "SYSCLIB", "THREADMAN", "GCVBLANK", "IOMAN", "MODLOAD", "ROMDRV",
    "STDIO", "SIFMAN", "SIFCMD", "GCSIFINI", "LOADFILE", "CDVDMAN", "CDVDFSV", "FILEIO", "EESYNC", 0};

static u32 read32(const u8* p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u32 read16(const u8* p)
{
	return (u32)p[0] | ((u32)p[1] << 8);
}

static char upper(char c)
{
	return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

// ---- Đĩa: tìm file theo đường dẫn kiểu "cdrom0:\THUMUC\TEN.EXT;1" ----

static u8 g_sector[SECTOR] __attribute__((aligned(16)));

static int sameName(const u8* entry, u32 entryLen, const char* name, u32 nameLen)
{
	for(u32 i = 0; i < entryLen; i++)
		if(entry[i] == ';') entryLen = i;
	for(u32 i = 0; i < nameLen; i++)
		if(name[i] == ';') nameLen = i;
	if(entryLen != nameLen) return 0;
	for(u32 i = 0; i < nameLen; i++)
		if(upper((char)entry[i]) != upper(name[i])) return 0;
	return 1;
}

static int discFind(const char* path, u32* lsn, u32* size)
{
	iopPrint("IOP: discFind bat dau\n");
	for(const char* p = path; *p; p++)
	{
		if(*p == ':')
		{
			path = p + 1;
			break;
		}
	}
	if(iopReadSectors(16, 1, g_sector) != 0) return -1;
	iopPrint("IOP: da doc sector 16\n");
	u32 dirLsn = read32(g_sector + 156 + 2);
	u32 dirSize = read32(g_sector + 156 + 10);
	while(*path)
	{
		while(*path == '\\' || *path == '/') path++;
		u32 length = 0;
		while(path[length] > ' ' && path[length] != '\\' && path[length] != '/') length++;
		if(length == 0) break;
		int found = 0;
		for(u32 offset = 0; offset < dirSize && !found; offset += SECTOR)
		{
			if(iopReadSectors(dirLsn + offset / SECTOR, 1, g_sector) != 0) return -1;
			for(u32 pos = 0; pos < SECTOR;)
			{
				u32 recordLength = g_sector[pos];
				if(recordLength == 0) break;
				if(sameName(g_sector + pos + 33, g_sector[pos + 32], path, length))
				{
					dirLsn = read32(g_sector + pos + 2);
					dirSize = read32(g_sector + pos + 10);
					found = 1;
					break;
				}
				pos += recordLength;
			}
		}
		if(!found) return -1;
		path += length;
	}
	*lsn = dirLsn;
	*size = dirSize;
	return 0;
}

// ---- Tìm file trong một ảnh có bảng thư mục kiểu ROM (ROM của BIOS hoặc ảnh IOPRP) ----

static const u8* imageFind(const u8* image, u32 imageSize, const char* name)
{
	const u8* entry = image;
	while(!(entry[0] == 'R' && entry[1] == 'E' && entry[2] == 'S' && entry[3] == 'E' && entry[4] == 'T' && entry[5] == 0))
	{
		entry += 16;
		if(entry + 16 > image + imageSize) return 0;
	}
	u32 offset = 0;
	for(; entry[0]; entry += 16)
	{
		u32 i = 0;
		while(i < 10 && name[i] && entry[i] == (u8)name[i]) i++;
		if(i < 10 ? (name[i] == 0 && entry[i] == 0) : (name[i] == 0)) return image + offset;
		offset += (read32(entry + 12) + 15) & ~15u;
	}
	return 0;
}

// ---- Nạp một module định dạng IRX (ELF định vị lại được) vào địa chỉ cho trước ----

typedef struct
{
	u32 entry;
	u32 textStart;
	u32 memorySize;
} LoadedModule;

#define R_MIPS_32 2
#define R_MIPS_26 4
#define R_MIPS_HI16 5
#define R_MIPS_LO16 6

static u32 loadWord(u32 address)
{
	return read32((const u8*)address);
}

static void storeWord(u32 address, u32 value)
{
	u8* p = (u8*)address;
	p[0] = (u8)value;
	p[1] = (u8)(value >> 8);
	p[2] = (u8)(value >> 16);
	p[3] = (u8)(value >> 24);
}

static int loadIrx(const u8* file, u32 textStart, LoadedModule* out)
{
	if(file[0] != 0x7F || file[1] != 'E' || file[2] != 'L' || file[3] != 'F') return -1;
	const u8* programHeaders = file + read32(file + 0x1C);
	if(read16(file + 0x2C) < 2 || read32(programHeaders) != 0x70000080u) return -1;
	// Đoạn đầu mô tả module: [0] vị trí tên/phiên bản, [4] điểm vào, [8] gp, [12] cỡ mã, [16] cỡ dữ liệu, [20] cỡ vùng xóa 0
	const u8* info = file + read32(programHeaders + 4);
	const u8* load = programHeaders + 32;
	u32 fileSize = read32(load + 16);
	u32 memorySize = read32(load + 20);
	const u8* source = file + read32(load + 4);
	u8* dest = (u8*)textStart;
	for(u32 i = 0; i < fileSize; i++) dest[i] = source[i];
	for(u32 i = fileSize; i < memorySize; i++) dest[i] = 0;

	// Định vị lại: mọi địa chỉ trong file tính từ 0, cộng thêm địa chỉ nạp
	const u8* sections = file + read32(file + 0x20);
	u32 sectionCount = read16(file + 0x30);
	for(u32 s = 0; s < sectionCount; s++)
	{
		const u8* section = sections + s * 40;
		if(read32(section + 4) != 9) continue; // chỉ bảng định vị lại kiểu REL
		const u8* relocs = file + read32(section + 16);
		u32 count = read32(section + 20) / 8;
		for(u32 r = 0; r < count; r++)
		{
			u32 address = textStart + read32(relocs + r * 8);
			u32 type = relocs[r * 8 + 4];
			u32 word = loadWord(address);
			if(type == R_MIPS_32)
				storeWord(address, word + textStart);
			else if(type == R_MIPS_26)
				storeWord(address, (word & 0xFC000000u) | (((word & 0x03FFFFFFu) + (textStart >> 2)) & 0x03FFFFFFu));
			else if(type == R_MIPS_HI16 && r + 1 < count)
			{
				// Nửa cao đi kèm nửa thấp ở mục kế tiếp: ghép lại, cộng địa chỉ nạp, rồi tách nửa cao (có nhớ)
				u32 low = loadWord(textStart + read32(relocs + (r + 1) * 8));
				u32 value = (word << 16) + (u32)(s32)(short)(low & 0xFFFF) + textStart;
				storeWord(address, (word & 0xFFFF0000u) | (((value + 0x8000u) >> 16) & 0xFFFF));
			}
			else if(type == R_MIPS_LO16)
				storeWord(address, (word & 0xFFFF0000u) | ((word + textStart) & 0xFFFF));
		}
	}

	out->textStart = textStart;
	out->entry = textStart + read32(info + 4);
	out->memorySize = memorySize;

	ModuleHeader* header = (ModuleHeader*)(textStart - 0x30);
	for(u32 i = 0; i < sizeof(ModuleHeader) / 4; i++) ((u32*)header)[i] = 0;
	u32 identity = read32(info);
	if(identity != 0xFFFFFFFFu)
	{
		header->name = (const char*)loadWord(textStart + identity);
		header->version = (u16)read16((const u8*)(textStart + identity + 4));
	}
	header->entry = out->entry;
	header->gp = textStart + read32(info + 8);
	header->textStart = textStart;
	header->textSize = read32(info + 12);
	header->dataSize = read32(info + 16);
	header->bssSize = read32(info + 20);
	return 0;
}

// ---- Khởi động lại ----

void iop_reboot(const char* command)
{
	// Dòng lệnh có dạng "rom0:UDNL <đường dẫn ảnh>": lấy phần sau dấu cách
	const char* path = command;
	while(*path && *path != ' ') path++;
	while(*path == ' ') path++;

	u32 lsn, size;
	iopPrint("IOP: tim file ");
	iopPrint(path);
	iopPrint("\n");
	if(discFind(path, &lsn, &size) != 0 || size > IMAGE_MAX - 0x1000)
	{
		iopPrint("IOP: khong tim thay anh IOPRP tren dia: ");
		iopPrint(path);
		iopPrint("\n");
		return;
	}
	u8* image = (u8*)IMAGE_BUFFER;
	u32 sectors = (size + SECTOR - 1) / SECTOR;
	for(u32 done = 0; done < sectors;)
	{
		u32 chunk = sectors - done > 64 ? 64 : sectors - done;
		if(iopReadSectors(lsn + done, chunk, image + done * SECTOR) != 0)
		{
			iopPrint("IOP: doc anh IOPRP that bai\n");
			return;
		}
		done += chunk;
	}
	iopPrint("IOP: da doc anh IOPRP, co ");
	iopPrintHex(size, 8);
	iopPrint("\n");

	// ResetData và danh sách module nằm ngay sau ảnh, trong cùng vùng mà LOADCORE sẽ giữ chỗ
	ResetData* reset = (ResetData*)(((u32)image + size + 15) & ~15u);
	const void** modules = (const void**)(reset + 1);
	u32 count = 0;
	for(u32 i = 0; g_bootOrder[i] && count < MAX_MODULES; i++)
	{
		const u8* file = imageFind(image, size, g_bootOrder[i]);
		if(!file) file = imageFind((const u8*)ROM_BASE, 0x400000, g_bootOrder[i]);
		if(!file)
		{
			iopPrint("IOP: thieu module ");
			iopPrint(g_bootOrder[i]);
			iopPrint("\n");
			continue;
		}
		modules[count++] = file;
	}
	modules[count] = 0;
	reset->memSizeMb = 2;
	reset->bootMode = 3;
	reset->command = 0;
	reset->startAddress = SYSMEM_START;
	reset->imageBuffer = IMAGE_BUFFER;
	reset->imageBufferSize = (((u32)(modules + count + 1) - (u32)image) + 0xFF) & ~0xFFu;
	reset->moduleCount = count;
	reset->modules = modules;

	// Tắt mọi ngắt và mọi kênh DMA: các module mới sẽ tự bật lại thứ chúng cần
	REG32(IOP_I_MASK) = 0;
	REG32(IOP_DMA10_CHCR) = 0;
	REG32(IOP_DMA_PCR) = 0;
	REG32(IOP_DMA_PCR2) = 0;
	REG32(IOP_DMA_DICR) = 0;
	REG32(IOP_DMA_DICR2) = 0;

	// SYSMEM: nhận cỡ RAM tính bằng byte, trả về địa chỉ trống đầu tiên; LOADCORE nạp ngay tại đó
	LoadedModule sysmem, loadcore;
	if(loadIrx((const u8*)modules[0], SYSMEM_START + 0x30, &sysmem) != 0)
	{
		iopPrint("IOP: SYSMEM khong phai IRX\n");
		return;
	}
	u32 freeStart = ((u32 (*)(u32))sysmem.entry)(reset->memSizeMb << 20);
	iopPrint("IOP: SYSMEM chay xong, vung trong tu ");
	iopPrintHex(freeStart, 8);
	iopPrint("\n");
	if(loadIrx((const u8*)modules[1], (freeStart & 0x1FFFFFFFu) + 0x30, &loadcore) != 0)
	{
		iopPrint("IOP: LOADCORE khong phai IRX\n");
		return;
	}
	reset->startAddress = sysmem.textStart;
	iopPrint("IOP: trao quyen cho LOADCORE\n");
	((void (*)(ResetData*))loadcore.entry)(reset);
	iopPrint("IOP: LOADCORE tra ve (khong mong doi)\n");
	for(;;)
	{
	}
}
