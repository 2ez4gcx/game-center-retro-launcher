// Công cụ chạy trên máy tính: liệt kê thư viện mà các module IOP (IRX) trong một ảnh ROM / IOPRP xuất ra và nhập vào,
// kèm số thứ tự từng hàm. Dùng để biết BIOS phải cung cấp những hàm nào cho các module trên đĩa game.
//   irxinfo <ảnh có bảng thư mục ROMDIR, hoặc một file .irx>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMPORT_MAGIC 0x41E00000u
#define EXPORT_MAGIC 0x41C00000u

static uint32_t word(const uint8_t* p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Quét một module tìm bảng nhập (mỗi hàm là cặp lệnh "jr $ra" + "li $zero, số thứ tự") và bảng xuất
static void scanModule(const char* name, const uint8_t* data, uint32_t size)
{
	printf("== %s (%u byte)\n", name, size);
	for(uint32_t offset = 0; offset + 20 <= size; offset += 4)
	{
		uint32_t magic = word(data + offset);
		if(magic != IMPORT_MAGIC && magic != EXPORT_MAGIC) continue;
		if(word(data + offset + 4) != 0) continue;
		char library[9] = {0};
		memcpy(library, data + offset + 12, 8);
		uint32_t version = word(data + offset + 8) & 0xFFFF;
		if(magic == IMPORT_MAGIC)
		{
			printf("  nhap %-8s v%x.%02x:", library, version >> 8, version & 0xFF);
			for(uint32_t stub = offset + 20; stub + 8 <= size; stub += 8)
			{
				if(word(data + stub) != 0x03E00008u) break;
				printf(" %u", word(data + stub + 4) & 0xFFFF);
			}
			printf("\n");
		}
		else
		{
			uint32_t count = 0;
			for(uint32_t entry = offset + 20; entry + 4 <= size && word(data + entry) != 0; entry += 4) count++;
			printf("  XUAT %-8s v%x.%02x: %u ham\n", library, version >> 8, version & 0xFF, count);
		}
	}
}

int main(int argc, char** argv)
{
	if(argc < 2)
	{
		fprintf(stderr, "irxinfo <anh ROM / IOPRP hoac file .irx>\n");
		return 2;
	}
	FILE* file = fopen(argv[1], "rb");
	if(!file)
	{
		fprintf(stderr, "Khong mo duoc %s\n", argv[1]);
		return 1;
	}
	fseek(file, 0, SEEK_END);
	long size = ftell(file);
	fseek(file, 0, SEEK_SET);
	uint8_t* data = (uint8_t*)malloc((size_t)size);
	if(fread(data, 1, (size_t)size, file) != (size_t)size) return 1;
	fclose(file);

	// Tìm bảng thư mục: mục đầu tiên tên "RESET"
	long directory = -1;
	for(long offset = 0; offset + 16 <= size; offset += 16)
	{
		if(!memcmp(data + offset, "RESET\0\0\0\0\0", 10))
		{
			directory = offset;
			break;
		}
	}
	if(directory < 0)
	{
		scanModule(argv[1], data, (uint32_t)size);
		return 0;
	}
	uint32_t fileOffset = 0;
	for(long entry = directory; entry + 16 <= size && data[entry]; entry += 16)
	{
		char name[11] = {0};
		memcpy(name, data + entry, 10);
		uint32_t fileSize = word(data + entry + 12);
		if(fileSize >= 4 && fileOffset + fileSize <= (uint32_t)size && !memcmp(data + fileOffset, "\x7f" "ELF", 4))
			scanModule(name, data + fileOffset, fileSize);
		fileOffset += (fileSize + 15) & ~15u;
	}
	return 0;
}
