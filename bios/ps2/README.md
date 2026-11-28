# BIOS PS2 của Game Center

BIOS thay thế do dự án tự viết từ đầu để core PCSX2 (libretro) chạy được mà không cần BIOS của Sony.
Không có dòng mã hay dữ liệu nào lấy từ BIOS của Sony; giấy phép GPL-3.0 như bản Android của Game Center.

## Tình trạng

Đang ở mốc đầu. **Chưa chạy được game.**

Đã kiểm chứng (28/11/2026, `pcsx2_libretro.dll` bản 27/11/2026): core nhận một ROM 4 MB theo đúng bố cục dưới đây
(`RESET`, `ROMDIR`, `ROMVER`), báo `Bios Found: USA v01.00(28/11/2026) Console` và chạy mã ở đầu ROM; mã thử (dịch tay,
khoảng 30 lệnh) ghi được một dòng vào vùng nhật ký trong RAM. Mã C trong `src/` và `build.ps1` **chưa dựng được lần nào**
vì máy chưa có trình biên dịch MIPS.

| Phần | Tình trạng |
|---|---|
| Ảnh ROM (bảng thư mục, `RESET`, `ROMVER`) | bố cục đã kiểm chứng; `build.ps1` chưa chạy được |
| Mã khởi động phía EE | bản dịch tay chạy được; bản C chưa dựng |
| Kernel EE (luồng, semaphore, ngắt, SIF) | chưa viết |
| Trình nạp game (EELOAD) | chưa viết |
| Kernel IOP và các module trong ROM | chưa viết |

## Dựng

Cần LLVM có đích MIPS (`clang`, `ld.lld`, `llvm-objcopy`). Bản LLVM chính thức cho Windows không có đích MIPS.

```powershell
./bios/ps2/build.ps1 -Llvm <thư mục LLVM> -Out external/build/bios
```

Kết quả: `gamecenter-ps2-bios.bin` (4 MB). Đặt vào `<thư mục system>/pcsx2/bios/` của core.

## Thử trên máy tính

`test/runcore.c` là trình chạy core libretro không giao diện: nạp `pcsx2_libretro.dll`, chạy một số khung hình
và in log của core cùng nhật ký của BIOS (BIOS ghi chữ vào RAM ở địa chỉ vật lý 0x70000; core bản libretro
không in những gì ghi ra cổng nối tiếp của EE). Chọn ROM bằng `pcsx2_bios=<tên file>`.

```
runcore <core.dll> <thư mục system> <thư mục save> <số khung> [game|-] [ảnh.bmp|-] "pcsx2_renderer=Software (SW)"
```
