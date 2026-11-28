// BIOS PS2 của Game Center: trình nạp game (EELOAD). Mã do dự án tự viết, không dùng mã của Sony.
// Chạy ở chế độ người dùng như luồng chính: tìm file ELF của game trên đĩa (ISO 9660), nạp vào RAM rồi nhờ kernel chạy nó.
// Đọc đĩa qua hộp thư riêng với mã phía IOP của BIOS (mailbox.h).
#include "ee_hw.h"
#include "ee_kernel.h"
#include "mailbox.h"

#define SECTOR 2048u

// Tên chương trình mặc định. Phải là "rom0:OSDSYS", nằm ở địa chỉ chia hết cho 8 trong vùng của trình nạp:
// chế độ khởi động nhanh của lõi giả lập tìm chuỗi này và ghi tên file ELF của game đè lên.
static char g_program[256] __attribute__((aligned(8))) = "rom0:OSDSYS";
static char* g_argv[16];
static u8 g_sector[SECTOR] __attribute__((aligned(16)));

typedef struct
{
	u32 lsn;
	u32 size;
} DiscFile;

static volatile u32* mailbox(void)
{
	return (volatile u32*)(EE_IOP_RAM + MAILBOX_OFFSET);
}

// Đọc các sector từ đĩa vào bộ nhớ của EE
static int discRead(u32 lsn, u32 count, u8* dest)
{
	volatile u32* box = mailbox();
	while(box[MAILBOX_READY / 4] != MAILBOX_MAGIC)
	{
	}
	while(count)
	{
		u32 chunk = count > MAILBOX_MAX_SECTORS ? MAILBOX_MAX_SECTORS : count;
		box[MAILBOX_LSN / 4] = lsn;
		box[MAILBOX_COUNT / 4] = chunk;
		box[MAILBOX_COMMAND / 4] = MAILBOX_CMD_READ;
		while(box[MAILBOX_COMMAND / 4] != 0)
		{
		}
		if(box[MAILBOX_RESULT / 4] != 0) return -1;
		const volatile u8* src = (const volatile u8*)(EE_IOP_RAM + MAILBOX_DATA_OFFSET);
		for(u32 i = 0; i < chunk * SECTOR; i++) dest[i] = src[i];
		dest += chunk * SECTOR;
		lsn += chunk;
		count -= chunk;
	}
	return 0;
}

static u32 read32(const u8* p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static char upper(char c)
{
	return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

// So tên trong thư mục của đĩa với tên cần tìm, không phân biệt hoa thường, bỏ qua đuôi phiên bản ";1"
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

// Tìm một tên trong một thư mục của đĩa
static int findInDirectory(DiscFile dir, const char* name, u32 nameLen, DiscFile* out)
{
	for(u32 offset = 0; offset < dir.size; offset += SECTOR)
	{
		if(discRead(dir.lsn + offset / SECTOR, 1, g_sector) != 0) return -1;
		for(u32 pos = 0; pos < SECTOR;)
		{
			u32 length = g_sector[pos];
			if(length == 0) break;
			if(sameName(g_sector + pos + 33, g_sector[pos + 32], name, nameLen))
			{
				out->lsn = read32(g_sector + pos + 2);
				out->size = read32(g_sector + pos + 10);
				return 0;
			}
			pos += length;
		}
	}
	return -1;
}

// Tìm file theo đường dẫn kiểu "cdrom0:\THUMUC\TEN.EXT;1"
static int discFind(const char* path, DiscFile* out)
{
	for(const char* p = path; *p; p++)
	{
		if(*p == ':')
		{
			path = p + 1;
			break;
		}
	}
	// Bảng mô tả đĩa ở sector 16; mục của thư mục gốc nằm ở byte 156
	if(discRead(16, 1, g_sector) != 0) return -1;
	DiscFile current = {read32(g_sector + 156 + 2), read32(g_sector + 156 + 10)};
	while(*path)
	{
		while(*path == '\\' || *path == '/') path++;
		u32 length = 0;
		while(path[length] && path[length] != '\\' && path[length] != '/') length++;
		if(length == 0) break;
		if(findInDirectory(current, path, length, &current) != 0) return -1;
		path += length;
	}
	*out = current;
	return 0;
}

// Đọc một đoạn bất kỳ của file vào bộ nhớ
static int discReadBytes(DiscFile file, u32 offset, u32 size, u8* dest)
{
	while(size)
	{
		u32 inSector = offset % SECTOR;
		if(inSector == 0 && size >= SECTOR)
		{
			u32 sectors = size / SECTOR;
			if(discRead(file.lsn + offset / SECTOR, sectors, dest) != 0) return -1;
			dest += sectors * SECTOR;
			offset += sectors * SECTOR;
			size -= sectors * SECTOR;
			continue;
		}
		u32 part = SECTOR - inSector;
		if(part > size) part = size;
		if(discRead(file.lsn + offset / SECTOR, 1, g_sector) != 0) return -1;
		for(u32 i = 0; i < part; i++) dest[i] = g_sector[inSector + i];
		dest += part;
		offset += part;
		size -= part;
	}
	return 0;
}

// Không khởi động nhanh: đóng vai menu của máy, đọc SYSTEM.CNF trên đĩa để biết file cần chạy (dòng BOOT2 = ...)
static int readBootName(char* out, u32 outSize)
{
	static u8 text[SECTOR + 1];
	DiscFile file;
	if(discFind("cdrom0:\\SYSTEM.CNF;1", &file) != 0) return -1;
	u32 size = file.size > SECTOR ? SECTOR : file.size;
	if(discRead(file.lsn, 1, text) != 0) return -1;
	text[size] = 0;
	for(u32 i = 0; i + 5 < size; i++)
	{
		if(text[i] != 'B' || text[i + 1] != 'O' || text[i + 2] != 'O' || text[i + 3] != 'T' || text[i + 4] != '2') continue;
		i += 5;
		while(text[i] == ' ' || text[i] == '\t' || text[i] == '=') i++;
		u32 length = 0;
		while(text[i] > ' ' && length + 1 < outSize) out[length++] = (char)text[i++];
		out[length] = 0;
		return length ? 0 : -1;
	}
	return -1;
}

// Nạp file ELF vào đúng địa chỉ ghi trong nó; trả về địa chỉ bắt đầu chạy, 0 nếu lỗi
static u32 loadElf(DiscFile file)
{
	static u8 header[SECTOR];
	static u8 segments[32 * 16];
	if(discRead(file.lsn, 1, header) != 0) return 0;
	if(header[0] != 0x7F || header[1] != 'E' || header[2] != 'L' || header[3] != 'F') return 0;
	u32 entry = read32(header + 0x18);
	u32 tableOffset = read32(header + 0x1C);
	u32 entrySize = header[0x2A] | ((u32)header[0x2B] << 8);
	u32 entryCount = header[0x2C] | ((u32)header[0x2D] << 8);
	if(entrySize != 32 || entryCount == 0 || entryCount > 16) return 0;
	if(discReadBytes(file, tableOffset, entryCount * 32, segments) != 0) return 0;
	for(u32 i = 0; i < entryCount; i++)
	{
		const u8* segment = segments + i * 32;
		if(read32(segment) != 1) continue; // chỉ nạp đoạn loại PT_LOAD
		u32 offset = read32(segment + 4);
		u8* address = (u8*)read32(segment + 8);
		u32 fileSize = read32(segment + 16);
		u32 memorySize = read32(segment + 20);
		bootPrint("EELOAD: nap doan ");
		bootPrintHex((u32)address);
		bootPrint(" co ");
		bootPrintHex(fileSize);
		bootPrint("\n");
		if(discReadBytes(file, offset, fileSize, address) != 0) return 0;
		for(u32 j = fileSize; j < memorySize; j++) address[j] = 0;
	}
	return entry;
}

static int sameText(const char* a, const char* b)
{
	while(*a && *a == *b)
	{
		a++;
		b++;
	}
	return *a == *b;
}

void eeload_main(s32 argc, char** argv)
{
	bootPrint("EELOAD: bat dau\n");
	// Lần chạy đầu sau khi bật máy (không có tham số) thì tự thử kernel trước; các lần sau là do LoadExecPS2 gọi lại
	if(argc < 2) ee_selftest_main();

	const char* program = (argc >= 2) ? argv[1] : g_program;
	if(sameText(program, "rom0:OSDSYS"))
	{
		if(readBootName(g_program, sizeof(g_program)) != 0)
		{
			bootPrint("EELOAD: khong doc duoc SYSTEM.CNF tren dia\n");
			ee_sys(0x32, 0, 0, 0, 0);
		}
		program = g_program;
	}
	bootPrint("EELOAD: chuong trinh ");
	bootPrint(program);
	bootPrint("\n");

	DiscFile file;
	if(discFind(program, &file) != 0)
	{
		bootPrint("EELOAD: khong tim thay file tren dia\n");
		ee_sys(0x32, 0, 0, 0, 0);
	}
	u32 entry = loadElf(file);
	if(entry == 0)
	{
		bootPrint("EELOAD: file khong phai ELF hoac doc loi\n");
		ee_sys(0x32, 0, 0, 0, 0);
	}
	bootPrint("EELOAD: chay game tai ");
	bootPrintHex(entry);
	bootPrint("\n");
#ifdef GC_TEST_LOADEXEC
	// Thử LoadExecPS2: lần chạy đầu không chạy game ngay mà nhờ kernel nạp lại chính file đó
	if(argc < 2) ee_sys(0x06, (u32)program, 0, 0, 0);
#endif
	// Chương trình nhận tên file của nó rồi tới các tham số mà LoadExecPS2 chuyển tiếp
	s32 count = 1;
	g_argv[0] = (char*)program;
	for(s32 i = 2; i < argc && count < (s32)(sizeof(g_argv) / sizeof(g_argv[0])); i++) g_argv[count++] = argv[i];
	ee_sys(0x64, 0, 0, 0, 0);                         // FlushCache
	ee_sys(0x07, entry, 0, (u32)count, (u32)g_argv); // ExecPS2(entry, gp, argc, argv)
}
