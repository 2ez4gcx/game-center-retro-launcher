# BIOS PS2 của Game Center: lời gọi syscall cho mã chạy ở chế độ người dùng (trình nạp game, chương trình tự thử).
	.set noreorder

# s32 ee_sys(number, a0, a1, a2, a3)
	.text
	.globl ee_sys
ee_sys:
	move	$v1, $a0
	move	$a0, $a1
	move	$a1, $a2
	move	$a2, $a3
	lw	$a3, 16($sp)
	syscall
	jr	$ra
	nop
