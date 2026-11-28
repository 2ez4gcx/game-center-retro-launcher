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

// Vùng nhật ký của IOP trong RAM của IOP (địa chỉ vật lý 0x10000); kernel EE đọc qua 0xBC010000 và chép sang nhật ký chung
#define IOP_LOG_ADDR 0xA0010000u
#define IOP_LOG_MAGIC 0x47434C47u
#define IOP_LOG_SIZE 0xFF8u
