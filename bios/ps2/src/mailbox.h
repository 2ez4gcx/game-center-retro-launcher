// Hộp thư riêng giữa trình nạp game (phía EE) và mã phía IOP của BIOS, dùng trước khi game tự khởi động lại IOP.
// Nằm trong RAM của IOP; EE nhìn thấy RAM của IOP ở địa chỉ 0xBC000000.
#pragma once

#define MAILBOX_OFFSET 0x11000u // vị trí hộp thư trong RAM của IOP
#define MAILBOX_COMMAND 0       // EE ghi mã lệnh khác 0; IOP làm xong thì ghi lại 0
#define MAILBOX_RESULT 4        // 0 = được
#define MAILBOX_LSN 8
#define MAILBOX_COUNT 12
#define MAILBOX_READY 16        // IOP ghi MAILBOX_MAGIC khi đã sẵn sàng nhận lệnh
#define MAILBOX_MAGIC 0x47434D42u

#define MAILBOX_CMD_READ 1 // đọc COUNT sector từ LSN vào vùng đệm

#define MAILBOX_DATA_OFFSET 0x100000u // vùng đệm dữ liệu trong RAM của IOP
#define MAILBOX_MAX_SECTORS 256u
