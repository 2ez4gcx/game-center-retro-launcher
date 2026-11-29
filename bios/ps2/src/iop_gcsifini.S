# BIOS PS2 của Game Center: module GCSIFINI. Mã do dự án tự viết, không dùng mã của Sony.
# Chạy một lần lúc IOP khởi động, sau khi SIFMAN của game đã nạp: gọi hàm khởi tạo SIF của SIFMAN (hàm số 5)
# để IOP bắt đầu nói chuyện với EE. Trả về 1 = không cần giữ module lại trong bộ nhớ.
	.set noreorder
	.section .start, "ax"
	.globl _module_start
_module_start:
	addiu	$sp, $sp, -24
	sw	$ra, 16($sp)
	jal	sceSifInit
	nop
	lw	$ra, 16($sp)
	addiu	$v0, $zero, 1
	jr	$ra
	addiu	$sp, $sp, 24

# Hàm nhập: LOADCORE thay cặp lệnh này bằng lệnh nhảy tới hàm thật trong SIFMAN
	.align 2
	.word	0x41E00000, 0, 0x0101
	.ascii	"sifman\0\0"
sceSifInit:
	jr	$ra
	addiu	$zero, $zero, 5
	.word	0, 0
