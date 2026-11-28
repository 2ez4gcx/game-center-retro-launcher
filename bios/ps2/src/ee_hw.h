// Địa chỉ thanh ghi phần cứng phía EE mà BIOS dùng (theo tài liệu công khai về phần cứng PS2).
#pragma once

#define REG8(addr) (*(volatile unsigned char*)(addr))
#define REG32(addr) (*(volatile unsigned int*)(addr))

// Thanh ghi nằm ở địa chỉ vật lý 0x1000xxxx, truy cập qua KSEG1 (0xBxxxxxxx)
#define EE_SIO_TXFIFO 0xB000F180u

// Vùng nhật ký của BIOS trong RAM (địa chỉ vật lý 0x60000..0x70000), truy cập qua KSEG1.
// Không đặt ở 0x70000 trở lên: thư viện trong game chép mã kernel riêng của nó vào 0x75000 và 0x76000.
#define EE_BOOT_LOG 0xA0060000u

// Bộ điều khiển ngắt (INTC) và DMA (DMAC) của EE
#define EE_INTC_STAT 0xB000F000u // ghi 1 để xóa cờ
#define EE_INTC_MASK 0xB000F010u // ghi 1 để đảo bit che
#define EE_DMAC_STAT 0xB000E010u // 16 bit thấp: cờ (ghi 1 để xóa); 16 bit cao: che (ghi 1 để đảo)

#define INTC_VBLANK_START 2
#define INTC_VBLANK_END 3

// Thanh ghi đặc quyền của GS
#define GS_SMODE2 0xB2000020u
#define GS_CSR 0xB2001000u
#define GS_IMR 0xB2001010u

// RAM của IOP nhìn từ phía EE (2 MB, địa chỉ vật lý 0x1C000000)
#define EE_IOP_RAM 0xBC000000u
// Vùng nhật ký của mã phía IOP (xem iop_hw.h), nhìn từ phía EE
#define EE_IOP_LOG (EE_IOP_RAM + 0x10000u)
#define IOP_LOG_MAGIC 0x47434C47u
#define IOP_LOG_SIZE 0xFF8u
