// Trình chạy thử core libretro không giao diện (Windows): nạp core, chạy N khung hình, in log của core ra stdout.
// Dùng để thử BIOS PS2 của dự án với core PCSX2 mà không cần mở app.
//   runcore <core.dll> <thư mục system> <thư mục save> <số khung> [game|-] [ảnh.bmp] [khóa=giá trị ...]
// Thiết lập core (ví dụ pcsx2_fastboot=enabled) truyền ở cuối dòng lệnh.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include "libretro.h"

static const char* g_system;
static const char* g_save;
static char** g_opts;
static int g_optCount;
static enum retro_pixel_format g_format = RETRO_PIXEL_FORMAT_0RGB1555;
static uint32_t* g_frame;
static unsigned g_width, g_height;
static long g_frames, g_videoFrames;

// Nhật ký của BIOS: BIOS ghi chữ vào một vùng RAM cố định của EE, trình chạy thử đọc ra sau mỗi khung hình
// (core PCSX2 bản libretro không in những gì máy khách ghi ra cổng nối tiếp).
#define GUEST_LOG_ADDR 0x60000
#define GUEST_LOG_MAGIC 0x47434C47u
#define GUEST_LOG_SIZE 0xFFF8u
static uint8_t* g_ram;
static uint32_t g_logRead;

static void pumpGuestLog(void)
{
	if(!g_ram) return;
	const uint32_t* header = (const uint32_t*)(g_ram + GUEST_LOG_ADDR);
	if(header[0] != GUEST_LOG_MAGIC) return;
	uint32_t written = header[1];
	if(written - g_logRead > GUEST_LOG_SIZE) g_logRead = written - GUEST_LOG_SIZE;
	for(; g_logRead != written; g_logRead++) putchar(g_ram[GUEST_LOG_ADDR + 8 + g_logRead % GUEST_LOG_SIZE]);
	fflush(stdout);
}

static void logPrint(enum retro_log_level level, const char* fmt, ...)
{
	static const char* names[] = {"DBG", "INF", "WRN", "ERR"};
	va_list args;
	va_start(args, fmt);
	printf("[%s] ", names[level & 3]);
	vprintf(fmt, args);
	va_end(args);
	fflush(stdout);
}

static bool environment(unsigned cmd, void* data)
{
	switch(cmd)
	{
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
		((struct retro_log_callback*)data)->log = logPrint;
		return true;
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
		*(const char**)data = g_system;
		return true;
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
		*(const char**)data = g_save;
		return true;
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
		g_format = *(enum retro_pixel_format*)data;
		return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE:
	{
		struct retro_variable* var = (struct retro_variable*)data;
		size_t keyLen = strlen(var->key);
		var->value = NULL;
		for(int i = 0; i < g_optCount; i++)
		{
			if(!strncmp(g_opts[i], var->key, keyLen) && g_opts[i][keyLen] == '=')
			{
				var->value = g_opts[i] + keyLen + 1;
				return true;
			}
		}
		return false;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
		*(bool*)data = false;
		return true;
	case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
	case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
	case RETRO_ENVIRONMENT_SET_GEOMETRY:
	case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
		return true;
	default:
		return false;
	}
}

static void videoRefresh(const void* data, unsigned width, unsigned height, size_t pitch)
{
	g_videoFrames++;
	if(!data || g_format != RETRO_PIXEL_FORMAT_XRGB8888) return;
	if(width != g_width || height != g_height)
	{
		free(g_frame);
		g_frame = (uint32_t*)malloc((size_t)width * height * 4);
		g_width = width;
		g_height = height;
	}
	for(unsigned y = 0; y < height; y++)
		memcpy(g_frame + (size_t)y * width, (const uint8_t*)data + y * pitch, (size_t)width * 4);
}

static void audioSample(int16_t left, int16_t right) {}
static size_t audioBatch(const int16_t* data, size_t frames) { return frames; }
static void inputPoll(void) {}
// Tham số "press=<nút>@<khung>[,<nút>@<khung>...]": giữ một nút của tay cầm 1 trong 8 khung hình kể từ khung đã cho.
// <nút> là số hiệu nút của libretro (3 = START, 0 = nút dưới / X của PS2, 8 = nút phải / tròn của PS2).
static long g_frameNow;
static int16_t inputState(unsigned port, unsigned device, unsigned index, unsigned id)
{
	if(port != 0 || device != RETRO_DEVICE_JOYPAD) return 0;
	// Core hỏi mọi nút một lần bằng mặt nạ bit: gom từ các lần hỏi từng nút
	if(id == RETRO_DEVICE_ID_JOYPAD_MASK)
	{
		int16_t mask = 0;
		for(unsigned button = 0; button < 16; button++)
			if(inputState(port, device, index, button)) mask |= (int16_t)(1 << button);
		return mask;
	}
	for(int o = 0; o < g_optCount; o++)
	{
		if(strncmp(g_opts[o], "press=", 6)) continue;
		for(const char* p = g_opts[o] + 6; *p;)
		{
			char* end;
			long button = strtol(p, &end, 10);
			long frame = (*end == '@') ? strtol(end + 1, &end, 10) : -1;
			if(button == (long)id && g_frameNow >= frame && g_frameNow < frame + 8) return 1;
			p = (*end == ',') ? end + 1 : end;
			if(end == p && *p) break;
		}
	}
	return 0;
}

static void saveBmp(const char* path)
{
	if(!g_frame) return;
	FILE* f = fopen(path, "wb");
	if(!f) return;
	uint32_t size = g_width * g_height * 4;
	uint8_t header[54] = {'B', 'M'};
	*(uint32_t*)(header + 2) = 54 + size;
	*(uint32_t*)(header + 10) = 54;
	*(uint32_t*)(header + 14) = 40;
	*(int32_t*)(header + 18) = (int32_t)g_width;
	*(int32_t*)(header + 22) = -(int32_t)g_height;
	*(uint16_t*)(header + 26) = 1;
	*(uint16_t*)(header + 28) = 32;
	*(uint32_t*)(header + 34) = size;
	fwrite(header, 1, sizeof(header), f);
	fwrite(g_frame, 1, size, f);
	fclose(f);
}

// Bắt lỗi truy cập bộ nhớ trong tiến trình: in khung hình đang chạy, địa chỉ lệnh lỗi so với đầu file core, địa chỉ bị truy cập
#ifdef _WIN32
static HMODULE g_core;
static LONG WINAPI crashFilter(EXCEPTION_POINTERS* info)
{
	const EXCEPTION_RECORD* record = info->ExceptionRecord;
	if(record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
	uintptr_t address = (uintptr_t)record->ExceptionAddress;
	MEMORY_BASIC_INFORMATION region;
	// Lõi giả lập tự dùng lỗi truy cập cho fastmem / vùng mã dịch; chỉ báo khi không ai xử lý (bộ lọc cuối cùng)
	printf("\n== SAP: khung %ld, lenh tai %p (core + 0x%llx), truy cap %p (%s)\n", g_frameNow, (void*)address,
	       (unsigned long long)(address - (uintptr_t)g_core), (void*)record->ExceptionInformation[1],
	       record->ExceptionInformation[0] == 1 ? "ghi" : "doc");
	if(VirtualQuery((void*)address, &region, sizeof(region))) printf("== vung nho chua lenh: goc %p\n", region.AllocationBase);
	// Thanh ghi và mã máy quanh lệnh lỗi: đủ để đoán lỗi nằm trong mã dịch của CPU nào
	const CONTEXT* c = info->ContextRecord;
	printf("== rax=%llx rbx=%llx rcx=%llx rdx=%llx rsi=%llx rdi=%llx rbp=%llx rsp=%llx\n", c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi,
	       c->Rdi, c->Rbp, c->Rsp);
	printf("== r8=%llx r9=%llx r10=%llx r11=%llx r12=%llx r13=%llx r14=%llx r15=%llx\n", c->R8, c->R9, c->R10, c->R11, c->R12,
	       c->R13, c->R14, c->R15);
	printf("== ma may:");
	for(int i = -32; i < 32; i++) printf("%s%02x", i == 0 ? " | " : " ", ((const unsigned char*)address)[i]);
	printf("\n== ngan xep:");
	for(int i = 0; i < 12; i++) printf(" %llx", ((const unsigned long long*)c->Rsp)[i]);
	printf("\n");
	if(g_ram)
	{
		// Ngăn xếp của luồng máy khách quanh con trỏ ngăn xếp (rsi thường giữ $sp của máy khách trong mã dịch)
		uint32_t sp = (uint32_t)c->Rsi & 0x01FFFFF0;
		printf("== RAM may khach quanh %08x:", sp);
		for(int i = 0; i < 96 && sp + i * 4 < 0x02000000; i++) printf("%s%08x", i % 8 == 0 ? "\n==   " : " ", *(uint32_t*)(g_ram + sp + i * 4));
		printf("\n");
		// Lịch sử ngoại lệ của kernel (tìm theo hai từ đánh dấu)
		for(uint32_t a = 0; a < 0x100000; a += 4)
		{
			const uint32_t* h = (const uint32_t*)(g_ram + a);
			if(h[0] != 0x54534948u || h[1] != 0x2159524Fu) continue;
			printf("== lich su ngoai le (luong cause epc ra sp v1), moi nhat o cuoi:\n");
			for(uint32_t i = 0; i < 16; i++)
			{
				const uint32_t* e = h + 3 + ((h[2] + i) % 16) * 6;
				printf("==   %u %08x %08x %08x %08x %08x\n", e[0], e[1], e[2], e[3], e[4], e[5]);
			}
			break;
		}
	}
	pumpGuestLog();
	fflush(stdout);
	return EXCEPTION_CONTINUE_SEARCH;
}

#define SYM(name) GetProcAddress(core, name)
#else
#define SYM(name) dlsym(core, name)
#endif

// Tham số "save=<khung>:<file>": ghi trạng thái máy sau khung đã cho; "load=<file>": nạp trạng thái trước khung đầu tiên.
// Dùng để chép một điểm gần chỗ lỗi từ máy này sang máy khác (cùng phiên bản core).
static void stateFile(void* core, const char* path, int load)
{
	size_t size = ((size_t (*)(void))SYM("retro_serialize_size"))();
	FILE* f = fopen(path, load ? "rb" : "wb");
	// Cỡ trạng thái đổi theo lúc chạy: khi nạp thì đọc theo cỡ file
	if(load && f)
	{
		fseek(f, 0, SEEK_END);
		size = (size_t)ftell(f);
		fseek(f, 0, SEEK_SET);
	}
	void* data = malloc(size);
	bool ok = false;
	if(f && data)
	{
		if(load)
		{
			size_t got = fread(data, 1, size, f);
			ok = ((bool (*)(const void*, size_t))SYM("retro_unserialize"))(data, got);
		}
		else if(((bool (*)(void*, size_t))SYM("retro_serialize"))(data, size))
			ok = fwrite(data, 1, size, f) == size;
	}
	if(f) fclose(f);
	free(data);
	printf("== %s trang thai %s (%zu byte): %s\n", load ? "nap" : "ghi", path, size, ok ? "duoc" : "THAT BAI");
	fflush(stdout);
}

static double nowSeconds(void)
{
#ifdef _WIN32
	return (double)GetTickCount64() / 1000.0;
#else
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
#endif
}

int main(int argc, char** argv)
{
	if(argc < 5)
	{
		fprintf(stderr, "runcore <core.dll> <system> <save> <frames> [game|-] [out.bmp|-] [key=value ...]\n");
		return 2;
	}
#ifdef _WIN32
	HMODULE core = LoadLibraryA(argv[1]);
	g_core = core;
	SetUnhandledExceptionFilter(crashFilter);
	if(!core)
	{
		fprintf(stderr, "Khong nap duoc core %s (loi %lu)\n", argv[1], GetLastError());
		return 2;
	}
#else
	void* core = dlopen(argv[1], RTLD_NOW);
	if(!core)
	{
		fprintf(stderr, "Khong nap duoc core %s (%s)\n", argv[1], dlerror());
		return 2;
	}
#endif
	g_system = argv[2];
	g_save = argv[3];
	g_frames = atol(argv[4]);
	const char* game = (argc > 5 && strcmp(argv[5], "-")) ? argv[5] : NULL;
	const char* bmp = (argc > 6 && strcmp(argv[6], "-")) ? argv[6] : NULL;
	g_opts = argv + 7;
	g_optCount = argc > 7 ? argc - 7 : 0;

	((void (*)(retro_environment_t))SYM("retro_set_environment"))(environment);
	((void (*)(retro_video_refresh_t))SYM("retro_set_video_refresh"))(videoRefresh);
	((void (*)(retro_audio_sample_t))SYM("retro_set_audio_sample"))(audioSample);
	((void (*)(retro_audio_sample_batch_t))SYM("retro_set_audio_sample_batch"))(audioBatch);
	((void (*)(retro_input_poll_t))SYM("retro_set_input_poll"))(inputPoll);
	((void (*)(retro_input_state_t))SYM("retro_set_input_state"))(inputState);
	((void (*)(void))SYM("retro_init"))();

	struct retro_game_info info = {0};
	info.path = game;
	bool loaded = ((bool (*)(const struct retro_game_info*))SYM("retro_load_game"))(game ? &info : NULL);
	printf("== retro_load_game: %s\n", loaded ? "duoc" : "THAT BAI");
	fflush(stdout);
	if(!loaded) return 1;

	void (*run)(void) = (void (*)(void))SYM("retro_run");
	g_ram = (uint8_t*)((void* (*)(unsigned))SYM("retro_get_memory_data"))(RETRO_MEMORY_SYSTEM_RAM);
	// Nạp trạng thái sau vài khung hình đầu, khi máy ảo đã chạy
	for(int o = 0; o < g_optCount; o++)
	{
		if(strncmp(g_opts[o], "load=", 5)) continue;
		for(int i = 0; i < 5; i++) run();
		stateFile(core, g_opts[o] + 5, 1);
	}
	// Tham số "fps=<N>": cứ N khung hình in tốc độ chạy (khung hình mỗi giây thật)
	long fpsEvery = 0;
	for(int o = 0; o < g_optCount; o++)
		if(!strncmp(g_opts[o], "fps=", 4)) fpsEvery = atol(g_opts[o] + 4);
	double fpsStart = nowSeconds();
	for(long i = 0; i < g_frames; i++)
	{
		g_frameNow = i;
		run();
		pumpGuestLog();
		if(fpsEvery > 0 && (i + 1) % fpsEvery == 0)
		{
			double now = nowSeconds();
			printf("== khung %ld: %.1f khung/giay\n", i + 1, (double)fpsEvery / (now - fpsStart));
			fflush(stdout);
			fpsStart = now;
		}
		for(int o = 0; o < g_optCount; o++)
		{
			char* end;
			if(strncmp(g_opts[o], "save=", 5) || strtol(g_opts[o] + 5, &end, 10) != i + 1 || *end != ':') continue;
			stateFile(core, end + 1, 0);
		}
		// Tham số "shots=<N>": cứ N khung hình lưu một ảnh shot-<số khung>.bmp
		for(int o = 0; o < g_optCount; o++)
		{
			long every = strncmp(g_opts[o], "shots=", 6) ? 0 : atol(g_opts[o] + 6);
			if(every > 0 && (i + 1) % every == 0)
			{
				char name[64];
				snprintf(name, sizeof(name), "shot-%05ld.bmp", i + 1);
				saveBmp(name);
			}
		}
	}
	printf("== da chay %ld khung, core goi video %ld lan, khung cuoi %ux%u\n", g_frames, g_videoFrames, g_width, g_height);
	fflush(stdout);
	if(bmp) saveBmp(bmp);
	// Tham số "dump=<địa chỉ hex>:<số từ>": in các từ 32 bit trong RAM của EE sau khi chạy xong
	for(int i = 0; i < g_optCount && g_ram; i++)
	{
		if(strncmp(g_opts[i], "dump=", 5)) continue;
		char* end;
		unsigned long address = strtoul(g_opts[i] + 5, &end, 16) & 0x1FFFFFC;
		unsigned long words = (*end == ':') ? strtoul(end + 1, NULL, 0) : 16;
		for(unsigned long w = 0; w < words; w++)
		{
			if(w % 8 == 0) printf("%s%08lx:", w ? "\n" : "", address + w * 4);
			printf(" %08x", *(uint32_t*)(g_ram + address + w * 4));
		}
		printf("\n");
	}
	// Tham số "find=<từ hex>": liệt kê các địa chỉ trong RAM của EE (dưới 8 MB) chứa đúng từ 32 bit đó
	for(int i = 0; i < g_optCount && g_ram; i++)
	{
		if(strncmp(g_opts[i], "find=", 5)) continue;
		uint32_t wanted = (uint32_t)strtoul(g_opts[i] + 5, NULL, 16);
		printf("find %08x:", wanted);
		for(uint32_t address = 0x100000; address < 0x800000; address += 4)
			if(*(uint32_t*)(g_ram + address) == wanted) printf(" %08x", address);
		printf("\n");
	}
	fflush(stdout);
	// Thoát thẳng: không cần dọn core cho một lần chạy thử
#ifdef _WIN32
	TerminateProcess(GetCurrentProcess(), 0);
#else
	_exit(0);
#endif
	return 0;
}
