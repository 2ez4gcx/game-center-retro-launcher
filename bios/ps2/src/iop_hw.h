// Địa chỉ thanh ghi phần cứng phía IOP mà BIOS dùng (theo tài liệu công khai về phần cứng PS2).
#pragma once

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

#define REG8(addr) (*(volatile u8*)(addr))
#define REG32(addr) (*(volatile u32*)(addr))

// Ổ đĩa (CDVD)
#define CDVD_NCMD 0xBF402004u     // ghi: mã lệnh loại N (đọc đĩa)
#define CDVD_NREADY 0xBF402005u   // đọc: bit 0x40 = sẵn sàng nhận lệnh; ghi: một byte tham số
#define CDVD_ERROR 0xBF402006u
#define CDVD_INTR_STAT 0xBF402008u // bit 0 = lệnh xong; ghi 1 để xóa
#define CDVD_DISC_TYPE 0xBF40200Fu

#define CDVD_NCMD_READ 0x06

// DMA kênh 3 của IOP: dữ liệu từ ổ đĩa vào RAM
#define IOP_DMA3_MADR 0xBF8010B0u
#define IOP_DMA3_BCR 0xBF8010B4u
#define IOP_DMA3_CHCR 0xBF8010B8u
#define IOP_DMA_PCR 0xBF8010F0u

// Vùng nhật ký của IOP trong RAM của IOP (địa chỉ vật lý 0x1AE000, 4 KB cuối vùng nhớ của module GCIOP nên không bị cấp cho module khác sau khi
// IOP khởi động lại); kernel EE đọc qua 0xBC1AE000 và chép sang nhật ký chung
#define IOP_LOG_ADDR 0xA01AE000u
#define IOP_LOG_MAGIC 0x47434C47u
#define IOP_LOG_SIZE 0xFF8u

// Thanh ghi SIF dùng chung với EE, nhìn từ phía IOP
#define IOP_SIF_MSCOM 0xBD000000u // EE ghi, IOP đọc
#define IOP_SIF_SMCOM 0xBD000010u // IOP ghi, EE đọc
#define IOP_SIF_MSFLG 0xBD000020u // IOP ghi 1 để tắt bit
#define IOP_SIF_SMFLG 0xBD000030u // IOP ghi 1 để bật bit

// DMA kênh 10 của IOP (SIF1): nhận dữ liệu từ EE; địa chỉ ghi do tiêu đề gói quyết định
#define IOP_DMA10_MADR 0xBF801530u
#define IOP_DMA10_BCR 0xBF801534u
#define IOP_DMA10_CHCR 0xBF801538u
#define IOP_DMA_PCR2 0xBF801570u
#define IOP_DMA_START 0x01000000u

// Vùng nhận gói lệnh SIF từ EE trong RAM của IOP
#define IOP_SIF_RECEIVE 0x00012000u

// DMA kênh 9 của IOP (SIF0): gửi dữ liệu sang EE theo thẻ 16 byte đặt ở TADR
#define IOP_DMA9_CHCR 0xBF801528u
#define IOP_DMA9_TADR 0xBF80152Cu

// Vùng dựng gói gửi sang EE trong RAM của IOP: thẻ ở đầu, gói lệnh ngay sau
#define IOP_SIF_SEND 0x00013000u

// Mã lệnh SIF của hệ thống (giao thức giữa thư viện trong game và IOP)
#define SIF_CMD_SET_SREG 0x80000001u
#define SIF_CMD_INIT 0x80000002u
#define SIF_CMD_RESET 0x80000003u

// Bộ điều khiển ngắt của IOP
#define IOP_I_STAT 0xBF801070u // ghi 0 vào bit nào thì xóa cờ đó
#define IOP_I_MASK 0xBF801074u
#define IOP_I_CTRL 0xBF801078u // công tắc ngắt chung: đọc xong tự về 0 (tắt), ghi 1 để bật
#define IOP_DMA_DICR 0xBF8010F4u  // ngắt DMA kênh 0-6: bit 16-22 cho phép, bit 23 cho phép chung, bit 24-30 cờ (ghi 1 để xóa)
#define IOP_DMA_DICR2 0xBF801574u // như trên cho kênh 7-12
