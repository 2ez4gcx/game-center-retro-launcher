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
	# Chép mã kernel của EE từ ROM sang RAM (từng từ 32 bit; cỡ là bội số của 16)
	lui	$t0, %hi(_ee_text_rom)
	addiu	$t0, $t0, %lo(_ee_text_rom)
	lui	$t1, %hi(_ee_text_start)
	addiu	$t1, $t1, %lo(_ee_text_start)
	lui	$t2, %hi(_ee_text_end)
	addiu	$t2, $t2, %lo(_ee_text_end)
2:	lw	$t3, 0($t0)
	addiu	$t0, $t0, 4
	sw	$t3, 0($t1)
	addiu	$t1, $t1, 4
	bne	$t1, $t2, 2b
	nop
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

# Vectơ ngoại lệ của IOP khi CPU còn dùng vectơ trong ROM (trước khi module GCIOP đặt vectơ vào RAM):
# mọi ngoại lệ ở giai đoạn này đều là lỗi, in ra nguyên nhân rồi dừng.
	.org 0x180
	mfc0	$a0, $13
	mfc0	$a1, $14
	move	$a2, $ra
	lui	$sp, 0x8019
	ori	$sp, $sp, 0xe000
	lui	$t9, %hi(iop_rom_exception)
	addiu	$t9, $t9, %lo(iop_rom_exception)
	jalr	$t9
	nop
1:	b	1b
	nop
