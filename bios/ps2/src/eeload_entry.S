# BIOS PS2 của Game Center: điểm vào của trình nạp game (EELOAD), nạp ở địa chỉ 0x82000.
# Lõi giả lập PCSX2 nhận ra trình nạp qua địa chỉ này và qua lệnh "jal hàm chính" nằm đúng ở +0x9c:
# khi tới hàm chính, chế độ khởi động nhanh của nó ghi tên file ELF của game đè lên chuỗi "rom0:OSDSYS".
	.set noreorder
	.section .entry, "ax"
	.globl _eeload_start
_eeload_start:
	b	1f
	nop
	.org 0x9c
1:	jal	eeload_main
	nop
2:	b	2b
	nop
