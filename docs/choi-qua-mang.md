# Chơi cùng bạn qua mạng

Mục **⋯ → Chơi cùng bạn qua mạng** cho hai người ở hai nơi chơi cùng một game. Có hai cách, tùy hệ máy.

| Hệ máy | Cách chơi | Máy tính | Android |
|---|---|---|---|
| NES, SNES, Master System, Mega Drive, PS1, game thùng | Netplay của RetroArch: một người tạo phòng, người kia vào bằng mã phòng | Có | Chưa |
| PSP | Chế độ chơi chung "Ad Hoc" của chính game, qua máy chủ ad-hoc của PPSSPP | Có | Có |

Không có GB / GBA (chơi 2 người cần cáp nối máy, netplay không thay được) và PS2 (quá nặng để chạy netplay).

## Netplay (máy tính)

### Người tạo phòng

1. Chọn game → **⋯ → Chơi cùng bạn qua mạng → Tạo phòng**.
2. Game Center tạo **mã phòng** và **mật khẩu** (mỗi thứ 4 ký tự, không có I, O, 0, 1 để đọc không nhầm), chép sẵn vào bộ nhớ tạm. Dán gửi cho bạn qua Zalo, Messenger...
3. Bấm **Bắt đầu**. Game mở như bình thường; bạn là người chơi 1.

### Người vào phòng

1. Chọn **đúng game đó** (cùng file game) → **⋯ → Chơi cùng bạn qua mạng → Vào phòng của bạn**.
2. Nhập mã phòng. Game Center tìm phòng trong danh sách phòng của RetroArch; phòng hiện ra khoảng 10 giây sau khi người tạo phòng mở game.
3. Game mở, RetroArch hỏi mật khẩu: gõ mật khẩu rồi Enter (tay cầm: dùng bàn phím trên màn hình). Bạn là người chơi 2.

### Cách hoạt động

- Người tạo phòng mở RetroArch với `-H`, đi qua **máy chủ trung chuyển** của libretro ở Singapore (gần Việt Nam nhất trong danh sách của RetroArch), nên không phải mở cổng modem.
- Phòng được đăng lên danh sách phòng công khai của RetroArch (`lobby.libretro.com`) với tên `GC-<mã phòng>`. Người vào phòng cần mã phiên trên máy chủ trung chuyển, và chỉ danh sách này có mã đó, nên phòng phải công khai.
- Phòng **có mật khẩu** và chỉ nhận **một** người vào (`netplay_max_connections = 1`). Người lạ thấy phòng trong danh sách cũng không vào được.
- RetroArch luôn tự hỏi mật khẩu trên màn hình (bản 1.22.2 không đọc mật khẩu của người vào phòng từ file cấu hình), nên người vào phòng phải gõ.
- Lúc chơi qua mạng không dùng "chỗ đang chơi": nạp state giữa chừng làm hai máy lệch nhau. Save trong game của người vào phòng không bị đụng tới (RetroArch để save của người vào phòng riêng trong thư mục `.netplay`).
- Hai máy phải cùng file game và cùng phiên bản Game Center (cùng core). Game Center báo nếu tên game trong phòng khác game đang chọn.

### Lộ thông tin gì?

Danh sách phòng công khai hiện: tên phòng `GC-<mã>`, tên file game, tên core, quốc gia và địa chỉ IP của người tạo phòng (RetroArch tự gửi khi tạo phòng). Người vào phòng chỉ tải danh sách phòng về, không gửi gì lên.

## PSP Ad Hoc (máy tính và Android)

1. Cả hai người chọn cùng game PSP → **⋯ → Chơi cùng bạn qua mạng → Bắt đầu**. Một người dùng máy tính, người kia dùng điện thoại cũng được.
2. Vào chế độ chơi chung trong game (thường tên là Ad Hoc, Multiplayer, Network...), chọn nhau như khi ngồi cạnh nhau.

Game Center bật mạng của core PPSSPP chỉ cho lần chạy đó (`ppsspp_enable_wlan`) và dùng máy chủ ad-hoc `socom.cc` (mặc định của PPSSPP). Chơi bình thường thì mạng tắt, vì PPSSPP ghi chú bật mạng có thể làm vài game lỗi. Địa chỉ MAC giả của mỗi máy do core tạo ngẫu nhiên.

Máy chủ ad-hoc dùng chung với mọi người chơi PPSSPP khác, nên trong game có thể thấy cả người lạ đang chờ trận.

## Đã kiểm tra

- **Netplay qua máy chủ trung chuyển**: kiểm thử đầu-cuối `Netplay_E2E_HostThroughRelay_FriendJoinsWithCode` (cần internet, bật bằng biến môi trường, xem chú thích trong `tests/GameCenter.Tests/NetplayE2ETests.cs`). Hai RetroArch 1.22.2 trên cùng máy Windows, phòng không mật khẩu: phòng lên danh sách, máy thứ hai vào làm người chơi 2, ping khoảng 160 ms (đi Việt Nam → Singapore → Việt Nam).
- **Phòng có mật khẩu**: RetroArch hiện ô hỏi mật khẩu; chưa thử gõ mật khẩu đến hết trong kiểm thử tự động.
- **PSP Ad Hoc trên Android**: máy ảo Android, Tekken 6 → Network → Battle Lobby. Core nối tới `socom.cc` và nhận được người chơi khác trên máy chủ. Chưa đánh hết một trận giữa hai máy.
- Chưa thử netplay giữa hai máy ở hai mạng khác nhau, và chưa thử trên macOS / Linux.

## Chưa làm

- Netplay trên Android: màn hình chơi game Android dùng LibretroDroid, không có netplay. Muốn có phải tự viết phần netplay khớp giao thức RetroArch.
- Chọn máy chủ trung chuyển khác Singapore.
