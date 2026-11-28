# BIOS PS2 của Game Center: mã chạy đầu tiên khi bật máy (file RESET, nằm ở đầu ROM, địa chỉ 0xBFC00000).
# Cả hai CPU của PS2 cùng bắt đầu ở đây: EE (R5900) và IOP (R3000). Phân biệt bằng thanh ghi PRId của COP0.
# Mã này do dự án tự viết, không dùng mã của Sony.

	.set noreorder
	.set noat
	.section .reset, "ax"
	.globl _start
_start:
	mfc0	$t0, $15            # PRId: byte cao của nửa dưới là mã hãng/dòng CPU, EE = 0x2E
	nop
	srl	$t0, $t0, 8
	andi	$t0, $t0, 0xff
	addiu	$t1, $zero, 0x2e
	bne	$t0, $t1, iop_reset
	nop

ee_reset:
	lui	$sp, %hi(_ee_kernel_stack_top)
	addiu	$sp, $sp, %lo(_ee_kernel_stack_top)
	lui	$t9, %hi(ee_kernel_start)
	addiu	$t9, $t9, %lo(ee_kernel_start)
	jalr	$t9
	nop
1:	b	1b
	nop

iop_reset:
	lui	$sp, 0x801f            # ngăn xếp ở gần cuối 2 MB RAM của IOP
	ori	$sp, $sp, 0xff00
	lui	$t9, %hi(iop_boot)
	addiu	$t9, $t9, %lo(iop_boot)
	jalr	$t9
	nop
1:	b	1b
	nop
