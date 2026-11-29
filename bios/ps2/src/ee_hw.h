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
#define INTC_TIMER3 12

// Bộ đếm 3 của EE: kernel dùng làm đồng hồ hẹn giờ (đếm theo số dòng quét ngang)
#define EE_T3_COUNT 0xB0001800u
#define EE_T3_MODE 0xB0001810u
#define EE_T3_COMP 0xB0001820u
#define TIMER_CLOCK_HBLANK 0x003u
#define TIMER_ENABLE 0x080u
#define TIMER_COMPARE_IRQ 0x100u
#define TIMER_COMPARE_FLAG 0x400u // ghi 1 để xóa
#define TIMER_OVERFLOW_FLAG 0x800u

// Thanh ghi đặc quyền của GS
#define GS_SMODE1 0xB2000010u
#define GS_SMODE2 0xB2000020u
#define GS_SYNCV 0xB2000060u
#define GS_CSR 0xB2001000u
#define GS_IMR 0xB2001010u

// RAM của IOP nhìn từ phía EE (2 MB, địa chỉ vật lý 0x1C000000)
#define EE_IOP_RAM 0xBC000000u
// Vùng nhật ký của mã phía IOP (xem iop_hw.h), nhìn từ phía EE
#define EE_IOP_LOG (EE_IOP_RAM + 0x1AE000u)
#define IOP_LOG_MAGIC 0x47434C47u
#define IOP_LOG_SIZE 0xFF8u

// DMA của EE: kênh 5 (SIF0, nhận từ IOP) và kênh 6 (SIF1, gửi sang IOP)
#define EE_D5_CHCR 0xB000C000u
#define EE_D5_QWC 0xB000C020u
#define EE_D6_CHCR 0xB000C400u
#define EE_D6_QWC 0xB000C420u
#define EE_D6_TADR 0xB000C430u
#define EE_D_CTRL 0xB000E000u
#define DMA_CHCR_START 0x100u

// Thanh ghi SIF dùng chung giữa EE và IOP
#define EE_SIF_MSCOM 0xB000F200u // EE ghi, IOP đọc
#define EE_SIF_SMCOM 0xB000F210u // IOP ghi, EE đọc
#define EE_SIF_MSFLG 0xB000F220u // EE ghi 1 để bật bit, IOP ghi 1 để tắt
#define EE_SIF_SMFLG 0xB000F230u // IOP ghi 1 để bật bit, EE ghi 1 để tắt
