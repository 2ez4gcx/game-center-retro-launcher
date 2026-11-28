# BIOS PS2 của Game Center: module GCIOP, phần hợp ngữ. Mã do dự án tự viết, không dùng mã của Sony.
#
# GCIOP là module nền phía IOP của BIOS: nó cung cấp ba thư viện mà các module trên đĩa game cần nhưng ảnh IOPRP của game
# không có: intrman (ngắt và đổi ngữ cảnh), dmacman (thanh ghi DMA), heaplib (cấp phát bộ nhớ nhỏ).
#
# Phần này xử lý ngoại lệ của CPU. Bố cục khung ngữ cảnh và hai hàm gọi lại là giao diện nhị phân mà THREADMAN của game
# dùng trực tiếp (nó tự tạo và tự đọc các khung này), nên phải giữ đúng:
#   khung 0x98 byte trên ngăn xếp của mã bị ngắt; thanh ghi số i nằm ở i*4;
#   0x00 = từ cho biết khung chứa những thanh ghi nào; 0x74 = $sp cũ; 0x80/0x84 = hi/lo; 0x88 = Status; 0x8C = địa chỉ quay về;
#   0x90 = trạng thái công tắc ngắt chung.
# Ô nhớ thấp cố định: 0x400 = $at, 0x404 = EPC, 0x408 = Status, 0x40C = Cause lúc xảy ra ngoại lệ.

	.set noreorder
	.set noat

#define FRAME 0x98
#define KIND_FULL    0xFFFFFFFE   /* mọi thanh ghi */
#define KIND_CALLER  0xFF00FFFE   /* thiếu $s0-$s7 */
#define KIND_MINIMAL 0xAC0000FE   /* chỉ $at, $v0, $v1, $a0-$a3 */
#define KIND_YIELD   0xF0FF000C   /* luồng tự nhường: $s0-$s7, $v0, $v1, $gp, $fp, $ra */

#define RFE .word 0x42000010

# ---- Điểm vào của module: LOADCORE gọi địa chỉ đầu của ảnh ----
	.section .start, "ax"
	.globl _module_start
_module_start:
	j	gciop_start
	nop

	.text

# ---- Đoạn mã chép vào vectơ ngoại lệ 0x80 ----
	.globl gciop_vector
	.globl gciop_vector_end
gciop_vector:
	sw	$at, 0x400($zero)
	mfc0	$k0, $14
	nop
	sw	$k0, 0x404($zero)
	mfc0	$k0, $12
	nop
	sw	$k0, 0x408($zero)
	mfc0	$k0, $13
	nop
	sw	$k0, 0x40C($zero)
	lui	$k0, %hi(exception_entry)
	addiu	$k0, $k0, %lo(exception_entry)
	jr	$k0
	nop
gciop_vector_end:

exception_entry:
	lw	$k0, 0x40C($zero)
	nop
	andi	$k0, $k0, 0x7C
	beqz	$k0, interrupt_entry
	addiu	$k1, $zero, 0x20
	beq	$k0, $k1, syscall_entry
	nop
	# Ngoại lệ khác (lỗi địa chỉ, lệnh lạ...): báo rồi dừng
	lui	$sp, %hi(gciop_interrupt_stack_top)
	addiu	$sp, $sp, %lo(gciop_interrupt_stack_top)
	lw	$a0, 0x40C($zero)
	lw	$a1, 0x404($zero)
	move	$a2, $ra
	jal	gciop_fatal
	addiu	$sp, $sp, -0x20
1:	b	1b
	nop

# ---- Ngắt: lưu đủ ngữ cảnh, gọi phần C, rồi phục hồi khung mà phần C trả về ----
interrupt_entry:
	# Ô gỡ lỗi 0x7EC = số lần ngắt
	lw	$k0, 0x7EC($zero)
	nop
	addiu	$k0, $k0, 1
	sw	$k0, 0x7EC($zero)
	addiu	$sp, $sp, -FRAME
	lw	$k0, 0x400($zero)
	sw	$v0, 0x08($sp)
	sw	$k0, 0x04($sp)
	sw	$v1, 0x0C($sp)
	sw	$a0, 0x10($sp)
	sw	$a1, 0x14($sp)
	sw	$a2, 0x18($sp)
	sw	$a3, 0x1C($sp)
	sw	$t0, 0x20($sp)
	sw	$t1, 0x24($sp)
	sw	$t2, 0x28($sp)
	sw	$t3, 0x2C($sp)
	sw	$t4, 0x30($sp)
	sw	$t5, 0x34($sp)
	sw	$t6, 0x38($sp)
	sw	$t7, 0x3C($sp)
	sw	$s0, 0x40($sp)
	sw	$s1, 0x44($sp)
	sw	$s2, 0x48($sp)
	sw	$s3, 0x4C($sp)
	sw	$s4, 0x50($sp)
	sw	$s5, 0x54($sp)
	sw	$s6, 0x58($sp)
	sw	$s7, 0x5C($sp)
	sw	$t8, 0x60($sp)
	sw	$t9, 0x64($sp)
	sw	$gp, 0x70($sp)
	sw	$fp, 0x78($sp)
	sw	$ra, 0x7C($sp)
	addiu	$k0, $sp, FRAME
	sw	$k0, 0x74($sp)
	mfhi	$k0
	mflo	$k1
	sw	$k0, 0x80($sp)
	sw	$k1, 0x84($sp)
	lw	$k0, 0x408($zero)
	lw	$k1, 0x404($zero)
	sw	$k0, 0x88($sp)
	sw	$k1, 0x8C($sp)
	# Công tắc ngắt chung: đọc (tự tắt), lưu giá trị cũ, bật lại trong lúc xử lý
	lui	$k0, 0xBF80
	lw	$k1, 0x1078($k0)
	addiu	$t0, $zero, 1
	sw	$k1, 0x90($sp)
	sw	$t0, 0x1078($k0)
	addiu	$k0, $zero, -2
	sw	$k0, 0x00($sp)

	# Đang ở sẵn trên ngăn xếp ngắt (ngắt lồng nhau) thì dùng tiếp, không thì chuyển sang ngăn xếp ngắt
	move	$a0, $sp
	lui	$t0, %hi(gciop_interrupt_stack)
	addiu	$t0, $t0, %lo(gciop_interrupt_stack)
	lui	$t1, %hi(gciop_interrupt_stack_top)
	addiu	$t1, $t1, %lo(gciop_interrupt_stack_top)
	sltu	$t2, $sp, $t0
	bnez	$t2, 1f
	move	$a1, $zero
	sltu	$t2, $sp, $t1
	beqz	$t2, 1f
	nop
	b	2f
	addiu	$a1, $zero, 1
1:	move	$sp, $t1
2:	jal	gciop_interrupt
	addiu	$sp, $sp, -0x20
	move	$a0, $v0

# Phục hồi khung ở $a0 theo từ loại của nó rồi quay về mã bị ngắt
restore_frame:
	move	$sp, $a0
	lw	$k0, 0x00($sp)
	lui	$k1, (KIND_YIELD >> 16)
	ori	$k1, $k1, (KIND_YIELD & 0xFFFF)
	beq	$k0, $k1, restore_yield
	lui	$k1, (KIND_MINIMAL >> 16)
	ori	$k1, $k1, (KIND_MINIMAL & 0xFFFF)
	beq	$k0, $k1, restore_minimal
	lui	$k1, (KIND_CALLER >> 16)
	ori	$k1, $k1, (KIND_CALLER & 0xFFFF)
	beq	$k0, $k1, restore_caller
	nop
	lw	$s0, 0x40($sp)
	lw	$s1, 0x44($sp)
	lw	$s2, 0x48($sp)
	lw	$s3, 0x4C($sp)
	lw	$s4, 0x50($sp)
	lw	$s5, 0x54($sp)
	lw	$s6, 0x58($sp)
	lw	$s7, 0x5C($sp)
restore_caller:
	lw	$t0, 0x20($sp)
	lw	$t1, 0x24($sp)
	lw	$t2, 0x28($sp)
	lw	$t3, 0x2C($sp)
	lw	$t4, 0x30($sp)
	lw	$t5, 0x34($sp)
	lw	$t6, 0x38($sp)
	lw	$t7, 0x3C($sp)
	lw	$t8, 0x60($sp)
	lw	$t9, 0x64($sp)
	lw	$gp, 0x70($sp)
	lw	$fp, 0x78($sp)
restore_minimal:
	lw	$k1, 0x90($sp)
	lui	$k0, 0xBF80
	sw	$k1, 0x1078($k0)
	lw	$k0, 0x80($sp)
	lw	$k1, 0x84($sp)
	mthi	$k0
	mtlo	$k1
	# Status: xóa bit cho phép ngắt hiện tại; lệnh rfe ở cuối khôi phục trạng thái trước ngoại lệ
	lw	$k0, 0x88($sp)
	lw	$ra, 0x7C($sp)
	srl	$k0, $k0, 1
	sll	$k0, $k0, 1
	mtc0	$k0, $12
	lw	$at, 0x04($sp)
	lw	$v0, 0x08($sp)
	lw	$v1, 0x0C($sp)
	lw	$a0, 0x10($sp)
	lw	$a1, 0x14($sp)
	lw	$a2, 0x18($sp)
	lw	$a3, 0x1C($sp)
restore_return:
	lw	$k0, 0x8C($sp)
	lw	$sp, 0x74($sp)
	jr	$k0
	RFE

restore_yield:
	lw	$k1, 0x90($sp)
	lui	$k0, 0xBF80
	sw	$k1, 0x1078($k0)
	lw	$s0, 0x40($sp)
	lw	$s1, 0x44($sp)
	lw	$s2, 0x48($sp)
	lw	$s3, 0x4C($sp)
	lw	$s4, 0x50($sp)
	lw	$s5, 0x54($sp)
	lw	$s6, 0x58($sp)
	lw	$s7, 0x5C($sp)
	lw	$v0, 0x08($sp)
	lw	$v1, 0x0C($sp)
	lw	$gp, 0x70($sp)
	lw	$fp, 0x78($sp)
	lw	$k0, 0x88($sp)
	lw	$ra, 0x7C($sp)
	srl	$k0, $k0, 1
	sll	$k0, $k0, 1
	b	restore_return
	mtc0	$k0, $12

# ---- Lệnh syscall: số dịch vụ nằm ở $v0 ----
syscall_entry:
	# Ô gỡ lỗi ở bộ nhớ thấp (kernel EE đọc được): 0x7E0 = số lần syscall, 0x7E4 = số dịch vụ cuối, 0x7E8 = nơi gọi cuối
	lw	$k0, 0x7E0($zero)
	lw	$k1, 0x404($zero)
	addiu	$k0, $k0, 1
	sw	$k0, 0x7E0($zero)
	sw	$v0, 0x7E4($zero)
	sw	$k1, 0x7E8($zero)
	addiu	$k0, $zero, 0x20
	beq	$v0, $k0, syscall_yield
	addiu	$k0, $zero, 0x0C
	beq	$v0, $k0, syscall_invoke
	lw	$t0, 0x408($zero)
	# Các dịch vụ đổi bit ngắt trong Status rồi quay về
	addiu	$k0, $zero, 0x04
	beq	$v0, $k0, 4f
	addiu	$k0, $zero, 0x08
	beq	$v0, $k0, 8f
	addiu	$k0, $zero, 0x10
	beq	$v0, $k0, 10f
	addiu	$k0, $zero, 0x14
	bne	$v0, $k0, syscall_return
	addiu	$k1, $zero, -0x415
	and	$t0, $t0, $k1
	b	syscall_return
	or	$t0, $t0, $a0
4:	andi	$v0, $t0, 0x404
	addiu	$k1, $zero, 0x404
	beq	$v0, $k1, 5f
	addiu	$k1, $zero, -0x405
	move	$v0, $zero
5:	b	syscall_return
	and	$t0, $t0, $k1
8:	b	syscall_return
	ori	$t0, $t0, 0x404
10:	andi	$v0, $t0, 0x414
	addiu	$k1, $zero, -0x405
	and	$t0, $t0, $k1
syscall_return:
	mtc0	$t0, $12
	lw	$k0, 0x404($zero)
	nop
	addiu	$k0, $k0, 4
	jr	$k0
	RFE

# Dịch vụ 0x0C: gọi hàm ở $a0 với ba tham số $a1-$a3 trong lúc đang ở chế độ kernel
syscall_invoke:
	lw	$t1, 0x404($zero)
	addiu	$sp, $sp, -0x20
	sw	$ra, 0x10($sp)
	sw	$t0, 0x14($sp)
	sw	$t1, 0x18($sp)
	move	$t2, $a0
	move	$a0, $a1
	move	$a1, $a2
	jalr	$t2
	move	$a2, $a3
	lw	$ra, 0x10($sp)
	lw	$t0, 0x14($sp)
	lw	$t1, 0x18($sp)
	addiu	$sp, $sp, 0x20
	mtc0	$t0, $12
	addiu	$t1, $t1, 4
	jr	$t1
	RFE

# Dịch vụ 0x20: luồng tự nhường CPU. $a0, $a1 là giá trị sẽ trả về ở $v0, $v1 khi luồng chạy lại;
# $a2 là trạng thái công tắc ngắt chung cần khôi phục. Tạo khung loại "tự nhường" rồi hỏi bộ quản lý luồng khung kế tiếp.
syscall_yield:
	addiu	$sp, $sp, -FRAME
	sw	$a2, 0x90($sp)
	lw	$t0, 0x408($zero)
	lw	$t1, 0x404($zero)
	sw	$t0, 0x88($sp)
	addiu	$t1, $t1, 4
	sw	$t1, 0x8C($sp)
	sw	$s0, 0x40($sp)
	sw	$s1, 0x44($sp)
	sw	$s2, 0x48($sp)
	sw	$s3, 0x4C($sp)
	sw	$s4, 0x50($sp)
	sw	$s5, 0x54($sp)
	sw	$s6, 0x58($sp)
	sw	$s7, 0x5C($sp)
	sw	$a0, 0x08($sp)
	sw	$a1, 0x0C($sp)
	sw	$gp, 0x70($sp)
	sw	$fp, 0x78($sp)
	sw	$ra, 0x7C($sp)
	addiu	$t0, $sp, FRAME
	sw	$t0, 0x74($sp)
	lui	$t0, (KIND_YIELD >> 16)
	ori	$t0, $t0, (KIND_YIELD & 0xFFFF)
	sw	$t0, 0x00($sp)
	move	$a0, $sp
	lui	$v1, %hi(gciop_new_context_callback)
	lw	$v1, %lo(gciop_new_context_callback)($v1)
	addiu	$sp, $sp, -0x10
	jalr	$v1
	nop
	b	restore_frame
	move	$a0, $v0

# ---- Hàm nhỏ cho phần C ----

# int gciop_on_interrupt_stack(void): nơi gọi có đang chạy trên ngăn xếp ngắt không
	.globl gciop_on_interrupt_stack
gciop_on_interrupt_stack:
	move	$a0, $sp
# int gciop_is_interrupt_stack(void* sp)
	.globl gciop_is_interrupt_stack
gciop_is_interrupt_stack:
	lui	$v1, %hi(gciop_interrupt_stack)
	addiu	$v1, $v1, %lo(gciop_interrupt_stack)
	sltu	$v0, $a0, $v1
	bnez	$v0, 1f
	move	$v0, $zero
	lui	$v1, %hi(gciop_interrupt_stack_top)
	addiu	$v1, $v1, %lo(gciop_interrupt_stack_top)
	sltu	$v0, $a0, $v1
1:	jr	$ra
	nop

	.globl gciop_get_status
gciop_get_status:
	mfc0	$v0, $12
	jr	$ra
	nop

	.globl gciop_set_status
gciop_set_status:
	mtc0	$a0, $12
	jr	$ra
	nop

# ---- Hàm nhập từ module của game: LOADCORE thay mỗi cặp lệnh dưới đây bằng lệnh nhảy tới hàm thật ----
#define IMPORT_TABLE(library, version) .word 0x41E00000, 0, version; .ascii library
#define IMPORT(name, ordinal) .globl name; name: jr $ra; addiu $zero, $zero, ordinal
#define IMPORT_END .word 0, 0

	.align 2
	IMPORT_TABLE("loadcore", 0x0101)
	IMPORT(RegisterLibraryEntries, 6)
	IMPORT_END
	IMPORT_TABLE("sysmem\0\0", 0x0101)
	IMPORT(AllocSysMemory, 4)
	IMPORT(FreeSysMemory, 5)
	IMPORT_END

	.bss
	.align 4
	.globl gciop_interrupt_stack
	.globl gciop_interrupt_stack_top
gciop_interrupt_stack:
	.space 0x1000
gciop_interrupt_stack_top:
