// Địa chỉ thanh ghi phần cứng phía EE mà BIOS dùng (theo tài liệu công khai về phần cứng PS2).
#pragma once

#define REG8(addr) (*(volatile unsigned char*)(addr))
#define REG32(addr) (*(volatile unsigned int*)(addr))

// Thanh ghi nằm ở địa chỉ vật lý 0x1000xxxx, truy cập qua KSEG1 (0xBxxxxxxx)
#define EE_SIO_TXFIFO 0xB000F180u

// Vùng nhật ký của BIOS trong RAM (địa chỉ vật lý 0x70000), truy cập qua KSEG1
#define EE_BOOT_LOG 0xA0070000u
