# BIOS PS2 của Game Center

BIOS thay thế do dự án tự viết từ đầu để core PCSX2 (libretro) chạy được mà không cần BIOS của Sony.
Không có dòng mã hay dữ liệu nào lấy từ BIOS của Sony; giấy phép GPL-3.0 như bản Android của Game Center.

## Tình trạng

**Trên máy tính (28/11/2026, `pcsx2_libretro.dll` bản 27/11/2026, chế độ dịch mã):** game Naruto Ultimate Ninja 2 chạy
bằng BIOS này qua hết các phim mở đầu, logo, menu chính, màn chọn chế độ, cắt cảnh cốt truyện và trận đấu 3D ở chế độ trình
diễn; tay cầm bấm được; chạy trọn 12000 khung hình không sập.

**Trên Android (cùng ngày, `pcsx2_libretro_android.so` của buildbot libretro):**
- Máy ảo x86_64: core nhận BIOS, game chạy 60 khung hình/giây và lên hình với `pcsx2_renderer=Software (SW)`. Bộ dựng hình
  OpenGL không dùng được ở đó vì GL của máy ảo thiếu `GL_EXT_shader_io_blocks`.
- Galaxy Note 9 (arm64, Mali-G72, OpenGL ES 3.2): bộ dựng hình OpenGL chạy, game lên hình, nhưng **chỉ đạt 10–22 khung
  hình/giây trong các phim mở đầu (17–37% tốc độ)**, không nhanh hơn Play!. Sau khoảng 9 phút, lúc game sắp vào cảnh 3D đầu
  tiên, core báo `microVU0: Unknown Micro VU opcode called (ffffffff)` rồi đứng (1 khung hình/giây, màn hình đen). Lỗi này
  không xảy ra trên x86_64; chưa biết do bộ dịch mã arm64 của core hay do BIOS.

Hai lỗi lớn đã sửa trên đường tới đây: `SetGsCrt` phải lập trình SMODE1 / SYNCV thì bit FIELD của GS mới đổi (phim mới hiện);
`SetVSyncFlag` chỉ được ghi cờ một lần rồi quên con trỏ (game đưa địa chỉ biến cục bộ, ghi mãi sẽ đè lên ngăn xếp luồng khác).

Điều đã thấy khi chạy game: thư viện trong game tự cài syscall riêng bằng SetSyscall, chép mã kernel của nó vào
0x80075000 và 0x80076000 (hẹn giờ, TLB) và 0x28 byte vào 0x82000, rồi dò bộ nhớ kernel để tìm bảng syscall. Kernel này đã
chạy được các bước đó, nhưng chưa biết mã ấy có dựa vào cấu trúc bên trong của kernel Sony hay không.

Đã kiểm chứng (28/11/2026, `pcsx2_libretro.dll` bản 27/11/2026, Zig 0.17.1): `build.ps1` dựng ROM 4 MB từ mã trong `src/`;
core báo `Bios Found: USA v01.00(28/11/2026) Console` và chạy mã ở đầu ROM. Chương trình tự thử (`src/ee_selftest.c`,
chạy ở chế độ người dùng, chỉ gọi kernel qua syscall) đạt cả 21 phép kiểm: tạo / chạy / xóa luồng, giành quyền theo độ ưu tiên,
semaphore, ngủ / đánh thức, ngắt quét dọc gọi hàm của chương trình và syscall gọi từ trong hàm xử lý ngắt.

| Phần | Tình trạng |
|---|---|
| Ảnh ROM (bảng thư mục, `RESET`, `ROMVER`) | xong |
| Mã khởi động phía EE | xong |
| Kernel EE: ngoại lệ, lưu ngữ cảnh, luồng, semaphore, ngắt INTC / DMAC | chạy được, tự thử đạt |
| Kernel EE: SetSyscall (game cài syscall riêng), thiết lập máy | chạy được |
| Kernel EE: SIF (SifSetDma, SifSetDChain, SifSet/GetReg), bảng TLB (scratchpad, vùng soi gương RAM) | chạy được với game |
| Kernel EE: hẹn giờ (alarm), LoadExecPS2 | chưa viết |
| Trình nạp game (EELOAD): đọc ISO 9660, SYSTEM.CNF, nạp ELF, ExecPS2 | chạy được với đĩa Naruto (khởi động nhanh của PCSX2 nhận ra) |
| Phía IOP: khởi động, nhật ký, đọc sector từ đĩa game | chạy được (đọc đúng tên đĩa ở sector 16) |
| Phía IOP: nhận gói lệnh SIF, trả lời khởi tạo SIF / RPC | chạy được với game |
| Phía IOP: khung RPC (gắn, gọi, trả kết quả), nhận lệnh khởi động lại | chạy được với game |
| Phía IOP: khởi động lại bằng IOPRP của game (bộ nạp IRX, thủ tục vào SYSMEM / LOADCORE) | chạy được với game |
| Module nền của BIOS: GCIOP (intrman, dmacman, heaplib, secrman), GCVBLANK (vblank), GCSIFINI | chạy được; secrman chỉ là bản giả báo thành công |
| Hình ảnh, tiếng, tay cầm của game | chạy được trên máy tính; trên Note 9 chậm và đứng ở cảnh 3D đầu tiên |

## Nguồn tham khảo

Giao diện nhị phân giữa các module IOP (số thứ tự hàm của từng thư viện, bố cục struct, thủ tục khởi động vào SYSMEM và
LOADCORE, bố cục khung ngữ cảnh mà THREADMAN dùng) lấy từ tài liệu và mã nguồn mở của dự án ps2sdk (giấy phép AFL 2.0).
Mã trong thư mục này viết lại từ đầu, không chép mã của ps2sdk hay của Sony. Phần cứng giả lập đối chiếu với nguồn core
PCSX2 (libretro, GPL).

## Dựng

Cần Zig (ziglang.org; đã thử 0.17.1): script dùng `zig cc`, `zig ld.lld`, `zig objcopy` với đích `mipsel-freestanding`.
Bản LLVM chính thức cho Windows không có đích MIPS nên không dùng được.

```powershell
./bios/ps2/build.ps1 -Zig <đường dẫn zig.exe> -Out external/build/bios
```

Kết quả: `gamecenter-ps2-bios.bin` (4 MB). Đặt vào `<thư mục system>/pcsx2/bios/` của core.
Bản đã dựng nằm ở `bios/ps2/dist/` và được đóng vào APK Android (assets/System/pcsx2/bios); dựng lại thì chép đè vào đó.

## Thử trên máy tính

`test/runcore.c` là trình chạy core libretro không giao diện: nạp `pcsx2_libretro.dll`, chạy một số khung hình
và in log của core cùng nhật ký của BIOS (BIOS ghi chữ vào RAM ở địa chỉ vật lý 0x60000; core bản libretro
không in những gì ghi ra cổng nối tiếp của EE). Chọn ROM bằng `pcsx2_bios=<tên file>`.

```
runcore <core.dll> <thư mục system> <thư mục save> <số khung> [game|-] [ảnh.bmp|-] "pcsx2_renderer=Software (SW)"
```
