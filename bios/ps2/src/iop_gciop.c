// BIOS PS2 của Game Center: module GCIOP, phần C. Mã do dự án tự viết, không dùng mã của Sony.
// Cung cấp ba thư viện cho các module IOP trên đĩa game: intrman, dmacman, heaplib.
// Tên thư viện, số thứ tự từng hàm và ý nghĩa tham số là giao diện mà các module đó nhập vào (xem test/irxinfo.c để liệt kê);
// dữ kiện về giao diện lấy từ tài liệu và mã nguồn mở của dự án ps2sdk.
#include "iop_hw.h"

// Trong iop_gciop_asm.S
extern u8 gciop_vector[], gciop_vector_end[];
int gciop_on_interrupt_stack(void);
int gciop_is_interrupt_stack(void* sp);
u32 gciop_get_status(void);
void gciop_set_status(u32 value);
int RegisterLibraryEntries(void* table);
void* AllocSysMemory(int mode, u32 size, void* address);
int FreeSysMemory(void* address);

// Mã lỗi của kernel IOP mà các module chờ nhận
#define KE_ILLEGAL_CONTEXT (-100)
#define KE_ILLEGAL_INTRCODE (-101)
#define KE_CPUDI (-102)
#define KE_INTRDISABLE (-103)
#define KE_FOUND_HANDLER (-104)
#define KE_NOTFOUND_HANDLER (-105)

// ---- Nhật ký (cùng vùng nhớ với mã IOP trong ROM; kernel EE chép ra nhật ký chung) ----

struct IopLog
{
	u32 magic;
	u32 written;
	char text[IOP_LOG_SIZE];
};

#define LOG ((volatile struct IopLog*)IOP_LOG_ADDR)

static void print(const char* text)
{
	// LOADCORE của game lấp vùng nhớ trống bằng lệnh break lúc khởi động, xóa mất phần đầu nhật ký: lập lại nếu cần
	if(LOG->magic != IOP_LOG_MAGIC)
	{
		LOG->written = 0;
		LOG->magic = IOP_LOG_MAGIC;
	}
	while(*text)
	{
		LOG->text[LOG->written % IOP_LOG_SIZE] = *text++;
		LOG->written++;
	}
}

static void printHex(u32 value)
{
	static const char table[] = "0123456789abcdef";
	char text[9];
	for(int i = 0; i < 8; i++) text[i] = table[(value >> (28 - i * 4)) & 15];
	text[8] = 0;
	print(text);
}

static void printHex2(u32 value)
{
	static const char table[] = "0123456789abcdef";
	char text[3] = {table[(value >> 4) & 15], table[value & 15], 0};
	print(text);
}

void gciop_fatal(u32 cause, u32 epc, u32 ra)
{
	print("GCIOP: NGOAI LE KHONG XU LY cause=");
	printHex(cause);
	print(" epc=");
	printHex(epc);
	print(" ra=");
	printHex(ra);
	print("\n");
}

// Ghi lại vài chục lời gọi đầu vào các hàm của GCIOP, để biết module nào của game đã khởi động tới đâu
static void trace(const char* what, u32 a, u32 b)
{
	static u32 count;
	if(count >= 60) return;
	count++;
	print("GCIOP: ");
	print(what);
	print(" ");
	printHex(a);
	print(" ");
	printHex(b);
	print("\n");
}

// ---- intrman ----

// Bảng hàm xử lý ngắt nằm ở ô nhớ thấp cố định (0x480, mỗi mục 8 byte); hai bit thấp của con trỏ hàm là "kiểu" lúc đăng ký.
// Mục 0-0x1F: ngắt phần cứng theo số bit trong thanh ghi ngắt; 0x20-0x26: DMA kênh 0-6; 0x28-0x2D: DMA kênh 7-12
// (SIFMAN của game đăng ký 0x2A cho kênh 9, SIFCMD đăng ký 0x2B cho kênh 10).
struct HandlerEntry
{
	u32 handler;
	void* arg;
};

#define HANDLERS ((struct HandlerEntry*)0x480)
#define HANDLER_COUNT 0x30
#define IRQ_DMA 3
#define IRQ_HARDWARE_COUNT 26
#define IRQ_DMA_FIRST 0x20
#define IRQ_DMA_SECOND 0x28
#define IRQ_DMA_END 0x2E

typedef int (*IntrHandler)(void* arg);

static void* defaultNewContext(void* frame)
{
	return frame;
}

static int defaultShouldSwitch(void)
{
	return 0;
}

// Bộ quản lý luồng của game đăng ký hai hàm này: có cần đổi luồng không, và khung ngữ cảnh của luồng kế tiếp
void* (*gciop_new_context_callback)(void* frame) = defaultNewContext;
int (*gciop_should_switch_callback)(void) = defaultShouldSwitch;

// Thống kê gỡ lỗi: số lần mỗi ngắt xảy ra, và số lần hàm xử lý trả về 0 (ngắt bị che lại) hoặc không có hàm xử lý
static u32 g_irqCount[HANDLER_COUNT];
static u32 g_irqDropped[HANDLER_COUNT];

static int callHandler(u32 index)
{
	struct HandlerEntry entry = HANDLERS[index];
	g_irqCount[index]++;
	if(!entry.handler)
	{
		g_irqDropped[index]++;
		return 0;
	}
	int result = ((IntrHandler)(entry.handler & ~3u))(entry.arg);
	if(!result) g_irqDropped[index]++;
	return result;
}

static void printStatistics(void)
{
	print("GCIOP: thong ke ngat (so:lan/bi che):");
	for(u32 i = 0; i < HANDLER_COUNT; i++)
	{
		if(!g_irqCount[i] && !HANDLERS[i].handler) continue;
		print(" ");
		printHex2(i);
		print(":");
		printHex(g_irqCount[i]);
		print("/");
		printHex(g_irqDropped[i]);
		if(!HANDLERS[i].handler) print("!");
	}
	print(" MASK=");
	printHex(REG32(IOP_I_MASK));
	print(" DICR=");
	printHex(REG32(IOP_DMA_DICR));
	print(" DICR2=");
	printHex(REG32(IOP_DMA_DICR2));
	print("\n");
}

// Phần hợp ngữ gọi sau khi lưu ngữ cảnh: chạy hàm xử lý của các ngắt đang chờ, rồi trả về khung cần phục hồi
void* gciop_interrupt(void* frame, int nested)
{
	u32 pending = REG32(IOP_I_STAT) & REG32(IOP_I_MASK);
	for(u32 irq = 0; irq < IRQ_HARDWARE_COUNT; irq++)
	{
		u32 bit = 1u << irq;
		if(!(pending & bit)) continue;
		// Che ngắt này trong lúc xử lý và xóa cờ; hàm xử lý trả về khác 0 thì mở lại
		REG32(IOP_I_MASK) &= ~bit;
		REG32(IOP_I_STAT) = ~bit;
		if(callHandler(irq)) REG32(IOP_I_MASK) |= bit;
	}
	// Gỡ lỗi: nhớ các vị trí khác nhau của mã bị ngắt (lấy mẫu xem IOP đang chạy ở đâu)
	static u32 samples[12], sampleCount;
	u32 epc = ((u32*)frame)[0x8C / 4];
	u32 known = 0;
	for(u32 i = 0; i < sampleCount; i++)
		if(samples[i] == epc) known = 1;
	if(!known && sampleCount < 12) samples[sampleCount++] = epc;
	// Cứ 8192 lần ngắt in thống kê một lần (8 lần đầu)
	static u32 interrupts, reports;
	if((++interrupts & 0x1FFF) == 0 && reports < 8)
	{
		reports++;
		printStatistics();
		print("GCIOP: vi tri bi ngat:");
		for(u32 i = 0; i < sampleCount; i++)
		{
			print(" ");
			printHex(samples[i]);
		}
		print("\n");
		sampleCount = 0;
	}
	if(!nested && gciop_should_switch_callback()) return gciop_new_context_callback(frame);
	return frame;
}

// Ngắt DMA dùng chung một đường (số 3): xem kênh nào vừa xong rồi gọi hàm của kênh đó
static void dispatchDma(u32 reg, u32 firstIndex, u32 channels)
{
	u32 state = REG32(reg);
	for(u32 channel = 0; channel < channels; channel++)
	{
		u32 flag = 1u << (24 + channel);
		u32 enable = 1u << (16 + channel);
		if(!(state & flag)) continue; // xét theo cờ, không phụ thuộc bit cho phép của kênh
		// Ghi 1 vào cờ để xóa; các cờ khác ghi 0 để giữ nguyên
		REG32(reg) = (REG32(reg) & 0x00FFFFFFu) | flag;
		if(!callHandler(firstIndex + channel)) REG32(reg) = REG32(reg) & 0x00FFFFFFu & ~enable;
	}
}

static int dmaInterrupt(void* arg)
{
	(void)arg;
	dispatchDma(IOP_DMA_DICR, IRQ_DMA_FIRST, 7);
	dispatchDma(IOP_DMA_DICR2, IRQ_DMA_SECOND, 6);
	return 1;
}

static int queryIntrContext(void)
{
	return gciop_on_interrupt_stack();
}

static int cpuSuspendIntr(int* state)
{
	int old = (int)REG32(IOP_I_CTRL); // đọc xong công tắc tự tắt
	if(state) *state = old;
	return old ? 0 : KE_CPUDI;
}

static int cpuResumeIntr(int state)
{
	REG32(IOP_I_CTRL) = (u32)state;
	return 0;
}

static int registerIntrHandler(int irq, int mode, IntrHandler handler, void* arg)
{
	int state;
	trace("RegisterIntrHandler", (u32)irq, (u32)handler);
	if(queryIntrContext()) return KE_ILLEGAL_CONTEXT;
	if(irq < 0 || irq >= IRQ_DMA_END) return KE_ILLEGAL_INTRCODE;
	cpuSuspendIntr(&state);
	if(HANDLERS[irq].handler)
	{
		cpuResumeIntr(state);
		return KE_FOUND_HANDLER;
	}
	HANDLERS[irq].handler = (u32)handler | (irq < IRQ_DMA_FIRST ? ((u32)mode & 3) : 0);
	HANDLERS[irq].arg = arg;
	cpuResumeIntr(state);
	return 0;
}

static int releaseIntrHandler(int irq)
{
	int state;
	if(queryIntrContext()) return KE_ILLEGAL_CONTEXT;
	if(irq < 0 || irq >= IRQ_DMA_END) return KE_ILLEGAL_INTRCODE;
	cpuSuspendIntr(&state);
	if(!HANDLERS[irq].handler)
	{
		cpuResumeIntr(state);
		return KE_NOTFOUND_HANDLER;
	}
	HANDLERS[irq].handler = 0;
	cpuResumeIntr(state);
	return 0;
}

// Bật / tắt một ngắt; trả về trạng thái cũ (1 = đang bật) qua *wasEnabled
static int setIntrEnabled(int irq, int enable, int* wasEnabled)
{
	int state;
	// Byte thấp là số ngắt; byte kế tiếp là cờ phụ (bit 1: bật thêm ngắt theo thẻ của kênh DMA nhóm hai)
	u32 options = ((u32)irq >> 8) & 0xFF;
	irq &= 0xFF;
	if(irq < 0 || irq >= IRQ_DMA_END || (irq >= IRQ_HARDWARE_COUNT && irq < IRQ_DMA_FIRST)) return KE_ILLEGAL_INTRCODE;
	cpuSuspendIntr(&state);
	if(irq < IRQ_HARDWARE_COUNT)
	{
		u32 bit = 1u << irq;
		*wasEnabled = (REG32(IOP_I_MASK) & bit) != 0;
		if(enable)
			REG32(IOP_I_MASK) |= bit;
		else
			REG32(IOP_I_MASK) &= ~bit;
	}
	else
	{
		u32 reg = irq < IRQ_DMA_SECOND ? IOP_DMA_DICR : IOP_DMA_DICR2;
		u32 bit = 1u << (16 + (irq < IRQ_DMA_SECOND ? irq - IRQ_DMA_FIRST : irq - IRQ_DMA_SECOND));
		u32 value = REG32(reg) & 0x00FFFFFFu; // không đụng tới các cờ đang chờ
		*wasEnabled = (value & bit) != 0;
		if(enable && irq >= IRQ_DMA_SECOND && (options & 2)) value |= 1u << (irq - 33);
		REG32(reg) = enable ? (value | bit) : (value & ~bit);
		if(enable)
		{
			// Công tắc chung của ngắt DMA nằm ở thanh ghi nhóm một; đường ngắt số 3 phải mở
			REG32(IOP_DMA_DICR) = (REG32(IOP_DMA_DICR) & 0x007FFFFFu) | 0x00800000u;
			REG32(IOP_I_MASK) |= 1u << IRQ_DMA;
		}
	}
	cpuResumeIntr(state);
	return 0;
}

static int enableIntr(int irq)
{
	int was;
	trace("EnableIntr", (u32)irq, 0);
	return setIntrEnabled(irq, 1, &was);
}

static int disableIntr(int irq, int* result)
{
	int was = 0;
	int error = setIntrEnabled(irq, 0, &was);
	if(error) return error;
	if(result) *result = was ? irq : 0;
	return was ? 0 : KE_INTRDISABLE;
}

static int cpuDisableIntr(void)
{
	return REG32(IOP_I_CTRL) ? 0 : KE_CPUDI;
}

static int cpuEnableIntr(void)
{
	trace("CpuEnableIntr", 0, 0);
	// Cho phép ngắt trong CPU (bit cho phép chung và đường ngắt của bộ điều khiển ngắt), rồi bật công tắc chung
	gciop_set_status(gciop_get_status() | 0x404);
	REG32(IOP_I_CTRL) = 1;
	return 0;
}

static int cpuGetICtrl(void)
{
	return (int)REG32(IOP_I_CTRL);
}

static void cpuEnableICtrl(void)
{
	REG32(IOP_I_CTRL) = 1;
}

static int cpuInvokeInKmode(int (*function)(int, int, int), int a, int b, int c)
{
	// Trên PS2 mọi mã IOP đều chạy ở chế độ kernel sẵn
	return function(a, b, c);
}

static void setNewContextCallback(void* callback)
{
	trace("SetNewCtxCb", (u32)callback, 0);
	gciop_new_context_callback = (void* (*)(void*))callback;
}

static void resetNewContextCallback(void)
{
	gciop_new_context_callback = defaultNewContext;
}

static void setShouldSwitchCallback(void* callback)
{
	trace("SetShouldPreemptCb", (u32)callback, 0);
	gciop_should_switch_callback = (int (*)(void))callback;
}

static void resetShouldSwitchCallback(void)
{
	gciop_should_switch_callback = defaultShouldSwitch;
}

static int returnZero(void)
{
	return 0;
}

static u32 g_intrmanInternals[4];

static void* getIntrmanInternalData(void)
{
	return g_intrmanInternals;
}

// ---- dmacman: đọc / ghi thanh ghi của từng kênh DMA ----

static volatile u32* dmaChannel(int channel)
{
	return (volatile u32*)(channel < 7 ? 0xBF801080u + (u32)channel * 0x10 : 0xBF801500u + (u32)(channel - 7) * 0x10);
}

static void dmacSetMadr(int channel, u32 value)
{
	dmaChannel(channel)[0] = value;
}

static u32 dmacGetMadr(int channel)
{
	return dmaChannel(channel)[0];
}

static void dmacSetBcr(int channel, u32 value)
{
	dmaChannel(channel)[1] = value;
}

static u32 dmacGetBcr(int channel)
{
	return dmaChannel(channel)[1];
}

static void dmacSetChcr(int channel, u32 value)
{
	dmaChannel(channel)[2] = value;
}

static u32 dmacGetChcr(int channel)
{
	return dmaChannel(channel)[2];
}

static void dmacSetTadr(int channel, u32 value)
{
	dmaChannel(channel)[3] = value;
}

static u32 dmacGetTadr(int channel)
{
	return dmaChannel(channel)[3];
}

#define DMAC_REGISTER(name, address) \
	static void dmacSet##name(u32 value) \
	{ \
		REG32(address) = value; \
	} \
	static u32 dmacGet##name(void) \
	{ \
		return REG32(address); \
	}

DMAC_REGISTER(Dpcr, IOP_DMA_PCR)
DMAC_REGISTER(Dpcr2, IOP_DMA_PCR2)
DMAC_REGISTER(Dpcr3, 0xBF8015F0u)
DMAC_REGISTER(Dicr, IOP_DMA_DICR)
DMAC_REGISTER(Dicr2, IOP_DMA_DICR2)

// Mỗi kênh có một ô 4 bit trong thanh ghi điều khiển: 3 bit ưu tiên và 1 bit cho phép (bit cao nhất của ô)
static volatile u32* dmaControl(u32 channel, u32* shift)
{
	if(channel < 7)
	{
		*shift = channel * 4;
		return (volatile u32*)IOP_DMA_PCR;
	}
	if(channel < 13)
	{
		*shift = (channel - 7) * 4;
		return (volatile u32*)IOP_DMA_PCR2;
	}
	*shift = (channel - 13) * 4;
	return (volatile u32*)0xBF8015F0u;
}

// Đặt một lần truyền theo khối: địa chỉ, cỡ khối (tính bằng từ), số khối, chiều (0 = thiết bị vào RAM)
static int dmacSetSlice(u32 channel, u32 address, u32 size, u32 count, int direction)
{
	if(channel >= 13 || channel == 6) return 0;
	dmaChannel((int)channel)[0] = address & 0x00FFFFFFu;
	dmaChannel((int)channel)[1] = (size & 0xFFFF) | (count << 16);
	dmaChannel((int)channel)[2] = ((u32)direction & 1) | 0x200 | (direction == 0 ? 0x40000000u : 0);
	return 1;
}

static void dmacStart(u32 channel)
{
	if(channel < 13) dmaChannel((int)channel)[2] |= 0x01000000u;
}

static void dmacSetPriority(u32 channel, u32 priority)
{
	u32 shift;
	volatile u32* reg = dmaControl(channel, &shift);
	*reg = (*reg & ~(7u << shift)) | ((priority & 7) << shift);
}

static void dmacEnableChannel(u32 channel)
{
	u32 shift;
	volatile u32* reg = dmaControl(channel, &shift);
	*reg |= 8u << shift;
}

static void dmacDisableChannel(u32 channel)
{
	u32 shift;
	volatile u32* reg = dmaControl(channel, &shift);
	*reg &= ~(8u << shift);
}

// ---- secrman: xác thực thẻ nhớ. Module thẻ nhớ của game đăng ký hai hàm gửi lệnh rồi nhờ xác thực thẻ;
// lõi giả lập không đòi bước xác thực nên ở đây chỉ ghi nhận và báo thành công.

static void* g_cardCommandHandler;
static void* g_cardIdHandler;

static void secrSetCommandHandler(void* handler)
{
	g_cardCommandHandler = handler;
}

static void secrSetIdHandler(void* handler)
{
	g_cardIdHandler = handler;
}

static int secrAuthCard(int port, int slot, int count)
{
	(void)port;
	(void)slot;
	(void)count;
	return 1;
}

// ---- heaplib: vùng cấp phát nhỏ, lấy bộ nhớ từ SYSMEM của game ----

// Mỗi vùng (heap) là chuỗi các khối lớn xin từ SYSMEM; trong mỗi khối lớn là các ô liền nhau, mỗi ô có phần đầu 8 byte.
struct HeapCell
{
	u32 size; // cỡ cả ô, kể cả phần đầu, bội số của 8
	u32 used;
};

struct HeapChunk
{
	struct HeapChunk* next;
	u32 size; // cỡ cả khối, kể cả phần đầu này
};

struct Heap
{
	u32 magic;
	u32 flags; // bit 0: hết chỗ thì tự xin thêm khối
	u32 chunkSize;
	struct HeapChunk* chunks;
};

#define HEAP_MAGIC 0x47434850u

static struct HeapChunk* newChunk(u32 size)
{
	struct HeapChunk* chunk = (struct HeapChunk*)AllocSysMemory(0, size, 0);
	if(!chunk) return 0;
	chunk->next = 0;
	chunk->size = size;
	struct HeapCell* cell = (struct HeapCell*)(chunk + 1);
	cell->size = (size - sizeof(struct HeapChunk)) & ~7u;
	cell->used = 0;
	return chunk;
}

static void* heapCreate(u32 size, u32 flags)
{
	trace("CreateHeap", size, flags);
	size = (size + sizeof(struct Heap) + sizeof(struct HeapChunk) + 15) & ~7u;
	struct Heap* heap = (struct Heap*)AllocSysMemory(0, sizeof(struct Heap), 0);
	if(!heap) return 0;
	heap->magic = HEAP_MAGIC;
	heap->flags = flags;
	heap->chunkSize = size;
	heap->chunks = newChunk(size);
	if(!heap->chunks)
	{
		FreeSysMemory(heap);
		return 0;
	}
	return heap;
}

static int heapDelete(void* handle)
{
	struct Heap* heap = (struct Heap*)handle;
	if(!heap || heap->magic != HEAP_MAGIC) return -1;
	for(struct HeapChunk* chunk = heap->chunks; chunk;)
	{
		struct HeapChunk* next = chunk->next;
		FreeSysMemory(chunk);
		chunk = next;
	}
	heap->magic = 0;
	FreeSysMemory(heap);
	return 0;
}

static void* allocInChunk(struct HeapChunk* chunk, u32 need)
{
	struct HeapCell* end = (struct HeapCell*)((u8*)(chunk + 1) + ((chunk->size - sizeof(struct HeapChunk)) & ~7u));
	for(struct HeapCell* cell = (struct HeapCell*)(chunk + 1); cell < end; cell = (struct HeapCell*)((u8*)cell + cell->size))
	{
		if(cell->used) continue;
		// Gộp các ô trống liền sau
		struct HeapCell* next = (struct HeapCell*)((u8*)cell + cell->size);
		while(next < end && !next->used)
		{
			cell->size += next->size;
			next = (struct HeapCell*)((u8*)cell + cell->size);
		}
		if(cell->size < need) continue;
		if(cell->size - need >= 16)
		{
			struct HeapCell* rest = (struct HeapCell*)((u8*)cell + need);
			rest->size = cell->size - need;
			rest->used = 0;
			cell->size = need;
		}
		cell->used = 1;
		return cell + 1;
	}
	return 0;
}

static void* heapAlloc(void* handle, u32 size)
{
	struct Heap* heap = (struct Heap*)handle;
	if(!heap || heap->magic != HEAP_MAGIC) return 0;
	u32 need = ((size + 7) & ~7u) + sizeof(struct HeapCell);
	struct HeapChunk* last = 0;
	for(struct HeapChunk* chunk = heap->chunks; chunk; chunk = chunk->next)
	{
		void* result = allocInChunk(chunk, need);
		if(result) return result;
		last = chunk;
	}
	if(!(heap->flags & 1)) return 0;
	u32 chunkSize = need + sizeof(struct HeapChunk) > heap->chunkSize ? need + sizeof(struct HeapChunk) : heap->chunkSize;
	struct HeapChunk* chunk = newChunk(chunkSize);
	if(!chunk) return 0;
	last->next = chunk;
	return allocInChunk(chunk, need);
}

static int heapFree(void* handle, void* pointer)
{
	struct Heap* heap = (struct Heap*)handle;
	if(!heap || heap->magic != HEAP_MAGIC || !pointer) return -1;
	for(struct HeapChunk* chunk = heap->chunks; chunk; chunk = chunk->next)
	{
		if((u8*)pointer > (u8*)chunk && (u8*)pointer < (u8*)chunk + chunk->size)
		{
			((struct HeapCell*)pointer - 1)->used = 0;
			return 0;
		}
	}
	return -1;
}

static int heapTotalFree(void* handle)
{
	struct Heap* heap = (struct Heap*)handle;
	if(!heap || heap->magic != HEAP_MAGIC) return -1;
	u32 total = 0;
	for(struct HeapChunk* chunk = heap->chunks; chunk; chunk = chunk->next)
	{
		struct HeapCell* end = (struct HeapCell*)((u8*)(chunk + 1) + ((chunk->size - sizeof(struct HeapChunk)) & ~7u));
		for(struct HeapCell* cell = (struct HeapCell*)(chunk + 1); cell < end; cell = (struct HeapCell*)((u8*)cell + cell->size))
			if(!cell->used) total += cell->size - sizeof(struct HeapCell);
	}
	return (int)total;
}

// ---- Bảng xuất: LOADCORE nối các bảng này vào danh sách thư viện (nó ghi vào ô thứ hai), nên phải nằm trong RAM ----

struct ExportTable
{
	u32 magic;
	u32 next;
	u16 version;
	u16 flags;
	char name[8];
	void* functions[40];
};

#define EXPORT_MAGIC 0x41C00000u
#define F(function) ((void*)(function))

int _module_start(void);

static struct ExportTable g_intrmanExports = {
    EXPORT_MAGIC, 0, 0x0102, 0, "intrman",
    {
        F(_module_start), F(returnZero), F(returnZero), F(getIntrmanInternalData),
        F(registerIntrHandler), F(releaseIntrHandler), F(enableIntr), F(disableIntr),
        F(cpuDisableIntr), F(cpuEnableIntr), F(returnZero), F(returnZero),
        F(cpuGetICtrl), F(cpuEnableICtrl), F(cpuInvokeInKmode), F(returnZero),
        F(returnZero), F(cpuSuspendIntr), F(cpuResumeIntr), F(cpuSuspendIntr),
        F(cpuResumeIntr), F(returnZero), F(returnZero), F(queryIntrContext),
        F(gciop_is_interrupt_stack), F(returnZero), F(returnZero), F(returnZero),
        F(setNewContextCallback), F(resetNewContextCallback), F(setShouldSwitchCallback), F(resetShouldSwitchCallback),
        0,
    }};

static struct ExportTable g_dmacmanExports = {
    EXPORT_MAGIC, 0, 0x0102, 0, "dmacman",
    {
        F(_module_start), F(returnZero), F(returnZero), F(returnZero),
        F(dmacSetMadr), F(dmacGetMadr), F(dmacSetBcr), F(dmacGetBcr),
        F(dmacSetChcr), F(dmacGetChcr), F(dmacSetTadr), F(dmacGetTadr),
        F(returnZero), F(returnZero), F(dmacSetDpcr), F(dmacGetDpcr),
        F(dmacSetDpcr2), F(dmacGetDpcr2), F(dmacSetDpcr3), F(dmacGetDpcr3),
        F(dmacSetDicr), F(dmacGetDicr), F(dmacSetDicr2), F(dmacGetDicr2),
        F(returnZero), F(returnZero), F(returnZero), F(returnZero),
        F(dmacSetSlice), F(returnZero), F(returnZero), F(returnZero),
        F(dmacStart), F(dmacSetPriority), F(dmacEnableChannel), F(dmacDisableChannel),
        0,
    }};

static struct ExportTable g_secrmanExports = {
    EXPORT_MAGIC, 0, 0x0103, 0, "secrman",
    {
        F(_module_start), F(returnZero), F(returnZero), F(returnZero),
        F(secrSetCommandHandler), F(secrSetIdHandler), F(secrAuthCard), F(returnZero),
        F(returnZero), F(returnZero), F(returnZero), F(returnZero),
        F(returnZero), F(returnZero), F(returnZero), F(returnZero),
        0,
    }};

static struct ExportTable g_heaplibExports = {
    EXPORT_MAGIC, 0, 0x0101, 0, "heaplib",
    {
        F(_module_start), F(returnZero), F(returnZero), F(returnZero),
        F(heapCreate), F(heapDelete), F(heapAlloc), F(heapFree),
        F(heapTotalFree), F(returnZero), F(returnZero), F(returnZero),
        F(returnZero), F(returnZero), F(returnZero), F(returnZero),
        F(returnZero), F(returnZero),
        0,
    }};

// ---- Khởi động module: LOADCORE của game gọi ngay sau khi nó tự khởi động xong ----

int gciop_start(int argc, char** argv)
{
	(void)argc;
	(void)argv;
	print("GCIOP: bat dau (intrman, dmacman, heaplib, secrman)\n");

	// Tắt mọi nguồn ngắt, đặt vectơ ngoại lệ vào RAM (0x80) và bảo CPU dùng vectơ trong RAM
	REG32(IOP_I_MASK) = 0;
	REG32(IOP_DMA_DICR) = 0;
	REG32(IOP_DMA_DICR2) = 0;
	gciop_set_status(0);
	u8* vector = (u8*)0x80;
	for(u32 i = 0; i < (u32)(gciop_vector_end - gciop_vector); i++) vector[i] = gciop_vector[i];
	for(u32 i = 0; i < HANDLER_COUNT; i++)
	{
		HANDLERS[i].handler = 0;
		HANDLERS[i].arg = 0;
	}
	for(u32 i = 0x7E0; i < 0x800; i += 4) *(volatile u32*)i = 0; // ô gỡ lỗi
	REG32(IOP_I_CTRL) = 1;

	// Ngắt DMA dùng chung đường số 3
	HANDLERS[IRQ_DMA].handler = (u32)dmaInterrupt;
	REG32(IOP_I_MASK) = 1u << IRQ_DMA;

	int a = RegisterLibraryEntries(&g_intrmanExports);
	int b = RegisterLibraryEntries(&g_dmacmanExports);
	int c = RegisterLibraryEntries(&g_heaplibExports);
	int d = RegisterLibraryEntries(&g_secrmanExports);
	if(a || b || c || d) print("GCIOP: dang ky thu vien THAT BAI\n");
	print("GCIOP: xong\n");
	return 0;
}
