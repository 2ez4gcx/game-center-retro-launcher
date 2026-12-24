# BIOS PS2 của Game Center

BIOS thay thế do dự án tự viết từ đầu để core PCSX2 (libretro) chạy được mà không cần BIOS của Sony.
Không có dòng mã hay dữ liệu nào lấy từ BIOS của Sony. Giấy phép Apache-2.0, bản quyền Khuong Doan (xem `LICENSE` và
`NOTICE` trong thư mục này); BIOS cũng được phát hành riêng ở repo `2ez4gcx/gamecenter-ps2-bios`.

## Tình trạng

**Trên máy tính (28/11/2026, `pcsx2_libretro.dll` bản 27/11/2026, chế độ dịch mã):** game Naruto Ultimate Ninja 2 chạy
bằng BIOS này qua hết các phim mở đầu, logo, menu chính, màn chọn chế độ, cắt cảnh cốt truyện và trận đấu 3D ở chế độ trình
diễn; tay cầm bấm được; chạy trọn 12000 khung hình không sập.

**Sửa 24/12/2026: màn hình đen với core từ 11/12/2026.** Từ commit `ab44b17e` ("EE: leave kuseg to the TLB"), core không tự
ánh xạ vùng 0x00000000–0x1FFFFFFF nữa mà chỉ dùng bảng TLB như máy thật. Kernel này khi đó chưa khai báo RAM, thanh ghi và
ROM trong TLB nên trình nạp ở 0x82000 gây TLB miss ngay lệnh đầu tiên, mọi game đứng ở màn hình đen. Đã thêm bốn mục TLB.
Kiểm chứng với core bản 24/12/2026 (`879a66f9`): 28 phép tự thử đạt, Naruto chạy 12000 khung hình tới hết trận đấu trình
diễn đầu tiên và sang trận thứ hai. Kiểm thử `E2E_Ps2_ProjectBiosStartsAGame` chạy một game tự tạo với đúng core trong bộ
cài, nên core đổi như vậy lần nữa thì không đóng gói được bản phát hành.

**Chưa chạy được:** GetBackers - Dakkan'ya (Nhật). Ảnh IOPRP trên đĩa không kèm module `SYSMEM` mà BIOS này cũng không có
(nhật ký: `IOP: thieu module SYSMEM`), nên game đứng ở màn hình đen. Game dùng loại IOPRP đó nhiều khả năng cần BIOS sao lưu từ máy PS2 (chưa thử).

**Trên Android (cùng ngày):**
- Máy ảo x86_64 (core dựng từ cùng mã nguồn đã vá), chạy trong app với thiết lập mặc định: game đạt 95–100%
  tốc độ (đo theo tiếng) tới cả trận đấu 3D tự chơi; nút cảm ứng điều khiển được menu và trận đấu; game định dạng thẻ nhớ và
  ghi save được; "lưu chỗ đang chơi" lúc thoát và chơi tiếp đúng chỗ đều chạy. Mở lại app thì game vẫn thấy dữ liệu của nó trên thẻ nhớ
  (file thẻ có thư mục `BASLUS-21575NARUTO2`); cần analog điều khiển được nhân vật; bấm ngẫu nhiên 4 phút liền thì đánh xong một
  trận và sang trận kế ở màn khác, không sập, tốc độ giữ 99–100%. Hình dựng bằng `pcsx2_renderer=Software (SW)`. Bộ dựng hình OpenGL không dùng được ở đó vì GL của máy ảo thiếu
  `GL_EXT_shader_io_blocks`.
  So với core Play! (core PS2 trước đây của bản Android, tự giả lập BIOS) trên cùng máy ảo, cùng game, để game tự chạy
  240 giây từ lúc mở, tốc độ đo theo lượng tiếng core phát ra (29/11/2026):

  | Cảnh | LRPS2 + BIOS này | Play! |
  |---|---|---|
  | Logo, phim mở đầu | 99–100% | 58–79% |
  | Màn hình tiêu đề | 100% | không giữ nhịp (đo được 132–133%) |
  | Trận đấu 3D trình diễn | 72–101% | 14–17% (khoảng 7 khung hình/giây) |

  Sau 240 giây LRPS2 đã sang trận trình diễn thứ hai, Play! mới ở trận đầu. Máy ảo chạy bằng CPU máy tính nên các con
  số này không nói điện thoại nhanh chậm ra sao, chỉ so hai core với nhau.
- Galaxy Tab S9 (SM-X710, Snapdragon 8 Gen 2, Adreno 740, Android 16), trong app với thiết lập mặc định (29/11/2026):
  **100% tốc độ, 60 khung hình/giây** suốt 240 giây tự chạy từ lúc mở (logo, phim, tiêu đề, trận đấu 3D trình diễn) và
  trong một trận VS tự bấm vào chơi; nút cảm ứng điều khiển được; thoát-lưu rồi chơi tiếp đúng giữa trận; không sập.
  Luồng EE dùng khoảng 50–60% một nhân. Chưa nghe kiểm tiếng (máy tắt tiếng) và chưa thử thẻ nhớ trên máy này.
  Bộ dựng hình OpenGL của core (`pcsx2_renderer=OpenGL`) trên máy này chạy 100% nhưng **màn hình đen**, nên app giữ
  dựng hình phần mềm.

  So với Play! trên chính Tab S9, cùng bài 240 giây: Play! đạt 60–72% ở phim mở đầu (18–21 khung hình hiển thị mỗi
  giây), 135% ở màn hình tiêu đề (không giữ nhịp), rồi **sập** (SIGSEGV trong mã dịch của nó, `EmptyBlockHandler`) ngay
  khi chuyển sang trận đấu trình diễn, 2 lần trên 2 lần thử.
- Galaxy Note 9 (arm64, Mali-G72, core tự dựng có bản vá trong `android/lrps2`): game chạy qua phim mở đầu, logo, màn hình
  tiêu đề và **vào được trận đấu 3D** ở chế độ trình diễn. Tốc độ đo bằng trình chạy thử không giao diện với đúng thiết
  lập app dùng (dựng hình phần mềm, tắt MTVU, luồng ghim vào 4 nhân mạnh, tự bỏ khung hình khi chậm); 60 khung hình/giây
  là đủ tốc độ, số lớn hơn 60 là còn dư sức:

  | Cảnh | 28/11, core gốc + BIOS đầu tiên | 29/11, bản hiện tại |
  |---|---|---|
  | Khởi động, logo | 10–22 | 100–150 |
  | Phim mở đầu | 10–22 | 55–90 |
  | Màn hình tiêu đề | chưa đo riêng | khoảng 196 |
  | Trận đấu 3D | đứng máy | 46–53 (khoảng 40 nếu không bỏ khung hình) |

  **Trong app trên Note 9** (29/11/2026 tối, tốc độ đo theo lượng tiếng core phát ra, 100% = máy thật): khởi động
  33–50% trong khoảng 10 giây đầu, logo / phim mở đầu / màn hình tiêu đề 94–100%, trận đấu 3D trình diễn 45–58%
  (27–33 khung hình hiển thị mỗi giây), trận VS tự chơi 65–81%. Nút cảm ứng điều khiển được menu và trận đấu;
  thoát-lưu rồi chơi tiếp đúng giữa trận. Chưa nghe kiểm tiếng (máy đang tắt tiếng) và chưa thử ghi thẻ nhớ trên máy thật.
  Trận đấu trong app chậm hơn trình chạy thử vì hai lẽ: app gọi core một lần mỗi nhịp màn hình nên khung hình chậm hơn
  16,7 ms mất trọn một nhịp, và khi máy ấm lên cụm nhân mạnh chỉ còn chạy 1,17 GHz (trình chạy thử lúc máy mát: 1,79 GHz).
  Các lượt đo liên tiếp lúc máy nóng (pin 37–38°C) lệch nhau rất nhiều; số ở trên là lượt đo sau khi để máy nguội.

  Theo trình chạy thử, phim và menu đủ tốc độ; trận đấu 3D đạt khoảng 80–90% và khi đó chỉ vẽ một phần số khung hình. Trận đấu
  nghẽn ở tổng lượng tính toán: bộ dựng hình phần mềm viết bằng C cộng với luồng EE đã dùng gần hết 4 nhân mạnh.
  Bộ dựng hình OpenGL của core trên Mali chỉ đạt 5–7 khung hình/giây ở trận đấu nên app không dùng.

Ba việc đã làm để tới được mức này, đều tìm ra bằng cách chạy `test/runcore.c` dựng cho Android ngay trên Note 9 (qua
`adb shell`, đo bằng `simpleperf`):
1. **Kernel chạy trong RAM, vòng lặp rỗi ở 0x81FC0.** Bộ dịch mã arm64 của core chỉ tua vòng lặp rỗi nằm đúng ở 0x81FC0
   (chỗ của kernel máy thật) và chỉ hoãn kiểm tra sự kiện cho mã trong RAM. Kernel chạy thẳng từ ROM với vòng lặp rỗi riêng
   bị kiểm tra sự kiện khoảng 380 nghìn lần mỗi khung hình: mọi cảnh chỉ đạt 10–22 khung hình/giây.
2. **Bản vá core 0001** (`android/lrps2`): lỗi đứng máy `microVU0: Unknown Micro VU opcode called (ffffffff)` ở cảnh 3D
   đầu tiên là lỗi của bộ dịch mã arm64 của core, không phải của BIOS. Lệnh VLQI / VSQI / VLQD / VSQD ở chế độ COP2 gộp
   địa chỉ từ hằng số của thanh ghi VI do một lệnh VIADDI dịch trước đó để lại. Cách khoanh vùng: chạy EE bằng trình
   thông dịch thì hết lỗi, rồi cho từng nhóm lệnh quay về trình thông dịch cho tới khi còn đúng hai nhóm trên.
3. **Bản vá core 0002**: trình điều khiển Mali có `GL_EXT_buffer_storage` nhưng bộ đệm ánh xạ thường trực (8–128 MB mỗi
   cái) làm luồng phụ của nó sao chép bộ nhớ liên tục; chuyển sang `glBufferData` thì phim mở đầu trong app từ 10–16 lên
   23–38 khung hình/giây. (Thử `glBufferSubData` thì Note 9 tự khởi động lại: không dùng.)

4. **Bản vá core 0003**: core gốc bắt luồng EE đứng chờ ở mỗi vsync cho tới khi luồng dựng hình xử lý xong khung hình đó,
   nên hai luồng thay phiên nhau. Cho EE chạy trước tối đa hai khung hình (kèm bản chụp thanh ghi hiển thị của từng vsync)
   thì phim mở đầu từ 33–45 lên 57–65 và màn hình tiêu đề từ 60–90 lên khoảng 196.
5. **Bản vá core 0004**: biên dịch sẵn bản chuyên biệt của hàm tô điểm ảnh cho 16 kiểu vẽ chiếm khoảng 90% số điểm ảnh của
   trận đấu: trận đấu từ khoảng 35 lên 41–45.
6. **Bản vá core 0005**: thiết lập `pcsx2_sw_frameskip=auto`, khi khung hình chạy lâu hơn máy thật thì bỏ vẽ tối đa 2/3
   số khung hình (game giữ tốc độ và tiếng): trận đấu lên 46–53.
7. **Ghim luồng vào nhân mạnh** (trình phát của app, `android/player`): phim mở đầu từ 14–24 lên 33–45 trước khi có bản vá 0003.

Đã thử mà không giúp: thêm luồng dựng hình (4 nhân mạnh đã kín), giảm nhịp EE, đổi cơ chế đánh thức luồng của core.

Ngoài ra `pcsx2_mtvu=disabled`: bật MTVU thì màn hình tiêu đề chỉ 23 khung hình/giây thay vì 150 (dựng hình phần mềm).

Hai lỗi lớn đã sửa trên đường tới đây: `SetGsCrt` phải lập trình SMODE1 / SYNCV thì bit FIELD của GS mới đổi (phim mới hiện);
`SetVSyncFlag` chỉ được ghi cờ một lần rồi quên con trỏ (game đưa địa chỉ biến cục bộ, ghi mãi sẽ đè lên ngăn xếp luồng khác).

Điều đã thấy khi chạy game: thư viện trong game tự cài syscall riêng bằng SetSyscall, chép mã kernel của nó vào
0x80075000 và 0x80076000 (hẹn giờ, TLB) và 0x28 byte vào 0x82000, rồi dò bộ nhớ kernel để tìm bảng syscall. Kernel này đã
chạy được các bước đó, nhưng chưa biết mã ấy có dựa vào cấu trúc bên trong của kernel Sony hay không.

Đã kiểm chứng (28/11/2026, `pcsx2_libretro.dll` bản 27/11/2026, Zig 0.17.1): `build.ps1` dựng ROM 4 MB từ mã trong `src/`;
core báo `Bios Found: USA v01.00(28/11/2026) Console` và chạy mã ở đầu ROM. Chương trình tự thử (`src/ee_selftest.c`,
chạy ở chế độ người dùng, chỉ gọi kernel qua syscall) đạt cả 28 phép kiểm: hẹn giờ, tạo / chạy / xóa luồng, giành quyền theo độ ưu tiên,
semaphore, ngủ / đánh thức, ngắt quét dọc gọi hàm của chương trình và syscall gọi từ trong hàm xử lý ngắt.

| Phần | Tình trạng |
|---|---|
| Ảnh ROM (bảng thư mục, `RESET`, `ROMVER`) | xong |
| Mã khởi động phía EE | xong |
| Kernel EE: ngoại lệ, lưu ngữ cảnh, luồng, semaphore, ngắt INTC / DMAC | chạy được, tự thử đạt |
| Kernel EE: SetSyscall (game cài syscall riêng), thiết lập máy | chạy được |
| Kernel EE: SIF (SifSetDma, SifSetDChain, SifSet/GetReg), bảng TLB (scratchpad, RAM, vùng soi gương RAM, thanh ghi, ROM) | chạy được với game |
| Kernel EE: hẹn giờ (SetAlarm / ReleaseAlarm, dùng bộ đếm 3 theo dòng quét ngang) | viết xong, tự thử đạt (7 phép kiểm) |
| Kernel EE: LoadExecPS2 (chạy lại trình nạp với file ELF khác), ResetEE | viết xong; LoadExecPS2 thử bằng bản dựng `-DGC_TEST_LOADEXEC` (trình nạp tự gọi nó để nạp lại game), ResetEE chưa có game nào thử |
| Kernel EE: bộ hẹn giờ theo chu kỳ CPU (SetCPUTimer), DECI2, chế độ PS1 | chỉ trả về 0 |
| Trình nạp game (EELOAD): đọc ISO 9660, SYSTEM.CNF, nạp ELF, ExecPS2 | chạy được với đĩa Naruto (khởi động nhanh của PCSX2 nhận ra) |
| Phía IOP: khởi động, nhật ký, đọc sector từ đĩa game | chạy được (đọc đúng tên đĩa ở sector 16) |
| Phía IOP: nhận gói lệnh SIF, trả lời khởi tạo SIF / RPC | chạy được với game |
| Phía IOP: khung RPC (gắn, gọi, trả kết quả), nhận lệnh khởi động lại | chạy được với game |
| Phía IOP: khởi động lại bằng IOPRP của game (bộ nạp IRX, thủ tục vào SYSMEM / LOADCORE) | chạy được với game |
| Module nền của BIOS: GCIOP (intrman, dmacman, heaplib, secrman), GCVBLANK (vblank), GCSIFINI | chạy được; secrman chỉ là bản giả báo thành công |
| Hình ảnh, tiếng, tay cầm của game | chạy được trên máy tính; trên Note 9 lên hình tới trận đấu 3D nhưng chưa đủ tốc độ (tiếng, tay cầm, thẻ nhớ trên Note 9 chưa thử; trên máy ảo đã thử) |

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

## Thử trên điện thoại Android (không cần mở app)

`test/runcore.c` dựng được cho Android bằng NDK và chạy qua `adb shell` trong `/data/local/tmp`, nên đo và gỡ lỗi được
core trên máy thật mà không đụng tới màn hình:

```
<NDK>/toolchains/llvm/prebuilt/<máy>/bin/clang --target=aarch64-linux-android29 -O1 -I<thư mục chứa libretro.h>     -o runcore bios/ps2/test/runcore.c -ldl -lEGL -lGLESv3
```

Tham số thêm (đặt sau các thiết lập core): `fps=<N>` in tốc độ mỗi N khung hình; `save=<khung>:<file>` và `load=<file>`
ghi / nạp trạng thái máy (để quay lại ngay trước chỗ lỗi thay vì chạy lại từ đầu); `shots=<N>` chụp hình mỗi N khung;
`press=<nút>@<khung>` bấm nút; `gl=1` (chỉ Android) cấp cho core một ngữ cảnh OpenGL ES 3 không màn hình để thử bộ dựng
hình OpenGL. Đo hồ sơ CPU: `simpleperf record -g -p <pid>` với core dựng kèm `-g`.
