# BIOS PS2 của Game Center: lối vào / lối ra ngoại lệ của kernel EE.
# Mã do dự án tự viết, không dùng mã của Sony.
#
# Mọi ngoại lệ (syscall, ngắt) đi qua ee_exc_entry:
#  - Từ mã của luồng (g_nest == 0): lưu toàn bộ ngữ cảnh vào khung của luồng (g_frame), chuyển sang ngăn xếp kernel.
#  - Từ trong kernel (g_nest > 0, ví dụ hàm xử lý ngắt của game gọi syscall): lưu vào một khung trên ngăn xếp hiện tại.
# Kernel viết bằng C 32 bit nên mọi thanh ghi 128 bit đều phải lưu ở đây, C không giữ nửa trên.

	.set noreorder
	.set noat
	.set mips3

#define FRAME_SIZE   0x2B0
#define FRAME_HI     0x200
#define FRAME_LO     0x208
#define FRAME_HI1    0x210
#define FRAME_LO1    0x218
#define FRAME_SA     0x220
#define FRAME_EPC    0x224
#define FRAME_STATUS 0x228
#define FRAME_FCR31  0x22C
#define FRAME_FPR    0x230

#define K0 26
#define T0 8

# Lệnh riêng của R5900 và lệnh FPU, viết bằng mã máy vì trình hợp dịch không có sẵn
#define SQ(rt, off, base)   .word 0x7C000000 | ((base) << 21) | ((rt) << 16) | (off)
#define LQ(rt, off, base)   .word 0x78000000 | ((base) << 21) | ((rt) << 16) | (off)
#define MFHI1(rd)           .word 0x70000010 | ((rd) << 11)
#define MTHI1(rs)           .word 0x70000011 | ((rs) << 21)
#define MFLO1(rd)           .word 0x70000012 | ((rd) << 11)
#define MTLO1(rs)           .word 0x70000013 | ((rs) << 21)
#define MFSA(rd)            .word 0x00000028 | ((rd) << 11)
#define MTSA(rs)            .word 0x00000029 | ((rs) << 21)
#define SWC1(ft, off, base) .word 0xE4000000 | ((base) << 21) | ((ft) << 16) | (off)
#define LWC1(ft, off, base) .word 0xC4000000 | ((base) << 21) | ((ft) << 16) | (off)
#define CFC1(rt, fs)        .word 0x44400000 | ((rt) << 16) | ((fs) << 11)
#define CTC1(rt, fs)        .word 0x44C00000 | ((rt) << 16) | ((fs) << 11)

	.text
	.globl ee_exc_entry
ee_exc_entry:
	lui	$k0, %hi(g_nest)
	lw	$k1, %lo(g_nest)($k0)
	bnez	$k1, 1f
	nop
	lui	$k0, %hi(g_frame)
	b	2f
	lw	$k0, %lo(g_frame)($k0)
1:	addiu	$k0, $sp, -FRAME_SIZE
	srl	$k0, $k0, 4
	sll	$k0, $k0, 4
2:
	# Thanh ghi chung, trừ $zero, $k0, $k1
	.irp n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 28, 29, 30, 31
	SQ(\n, \n * 16, K0)
	.endr
	mfhi	$t0
	sd	$t0, FRAME_HI($k0)
	mflo	$t0
	sd	$t0, FRAME_LO($k0)
	MFHI1(T0)
	sd	$t0, FRAME_HI1($k0)
	MFLO1(T0)
	sd	$t0, FRAME_LO1($k0)
	MFSA(T0)
	sw	$t0, FRAME_SA($k0)
	mfc0	$t0, $14
	sw	$t0, FRAME_EPC($k0)
	mfc0	$t0, $12
	sw	$t0, FRAME_STATUS($k0)

	bnez	$k1, 3f
	move	$sp, $k0
	# Từ mã của luồng: lưu thêm FPU và chuyển sang ngăn xếp kernel
	CFC1(T0, 31)
	sw	$t0, FRAME_FCR31($k0)
	.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	SWC1(\n, FRAME_FPR + \n * 4, K0)
	.endr
	lui	$sp, %hi(_ee_kernel_stack_top)
	addiu	$sp, $sp, %lo(_ee_kernel_stack_top)
3:
	addiu	$k1, $k1, 1
	lui	$t0, %hi(g_nest)
	sw	$k1, %lo(g_nest)($t0)

	move	$a0, $k0
	mfc0	$a1, $13
	jal	ee_exception
	addiu	$sp, $sp, -32

	# v0 = khung cần phục hồi
	move	$k0, $v0
	lui	$t0, %hi(g_nest)
	lw	$k1, %lo(g_nest)($t0)
	addiu	$k1, $k1, -1
	sw	$k1, %lo(g_nest)($t0)

# Phục hồi ngữ cảnh ở $k0 rồi quay về; $k1 == 0 thì phục hồi cả FPU
ee_restore:
	bnez	$k1, 4f
	nop
	lw	$t0, FRAME_FCR31($k0)
	CTC1(T0, 31)
	.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	LWC1(\n, FRAME_FPR + \n * 4, K0)
	.endr
4:
	ld	$t0, FRAME_HI($k0)
	mthi	$t0
	ld	$t0, FRAME_LO($k0)
	mtlo	$t0
	ld	$t0, FRAME_HI1($k0)
	MTHI1(T0)
	ld	$t0, FRAME_LO1($k0)
	MTLO1(T0)
	lw	$t0, FRAME_SA($k0)
	MTSA(T0)
	lw	$t0, FRAME_STATUS($k0)
	mtc0	$t0, $12
	lw	$t0, FRAME_EPC($k0)
	mtc0	$t0, $14
	.irp n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 28, 29, 30, 31
	LQ(\n, \n * 16, K0)
	.endr
	eret
	nop

# void ee_resume(Frame* frame): bắt đầu chạy một luồng từ ngữ cảnh đã chuẩn bị (dùng một lần lúc khởi động)
	.globl ee_resume
ee_resume:
	move	$k0, $a0
	b	ee_restore
	move	$k1, $zero

# s32 ee_call_user(func, arg0, arg1, gp): kernel gọi một hàm của game (hàm xử lý ngắt).
# Hàm chạy ở chế độ kernel, tắt ngắt, EXL = 0 để nó gọi được syscall.
	.globl ee_call_user
ee_call_user:
	addiu	$sp, $sp, -32
	sw	$ra, 28($sp)
	sw	$s0, 24($sp)
	sw	$s1, 20($sp)
	sw	$gp, 16($sp)
	move	$s1, $sp
	mfc0	$s0, $12
	lui	$t0, 0xfffe
	ori	$t0, $t0, 0xffe4        # xóa EIE, KSU, EXL, IE
	and	$t0, $s0, $t0
	mtc0	$t0, $12
	srl	$t1, $sp, 4
	sll	$sp, $t1, 4
	addiu	$sp, $sp, -32
	move	$t9, $a0
	move	$a0, $a1
	move	$a1, $a2
	move	$gp, $a3
	jalr	$t9
	nop
	mtc0	$s0, $12
	move	$sp, $s1
	lw	$gp, 16($sp)
	lw	$s1, 20($sp)
	lw	$s0, 24($sp)
	lw	$ra, 28($sp)
	jr	$ra
	addiu	$sp, $sp, 32

# s32 ee_call_user3(func, arg0, arg1, gp, arg2): như ee_call_user nhưng hàm của game nhận ba tham số (hàm hẹn giờ).
	.globl ee_call_user3
ee_call_user3:
	lw	$t2, 16($sp)            # tham số thứ năm nằm trên ngăn xếp của nơi gọi
	addiu	$sp, $sp, -32
	sw	$ra, 28($sp)
	sw	$s0, 24($sp)
	sw	$s1, 20($sp)
	sw	$gp, 16($sp)
	move	$s1, $sp
	mfc0	$s0, $12
	lui	$t0, 0xfffe
	ori	$t0, $t0, 0xffe4        # xóa EIE, KSU, EXL, IE
	and	$t0, $s0, $t0
	mtc0	$t0, $12
	srl	$t1, $sp, 4
	sll	$sp, $t1, 4
	addiu	$sp, $sp, -32
	move	$t9, $a0
	move	$a0, $a1
	move	$a1, $a2
	move	$gp, $a3
	move	$a2, $t2
	jalr	$t9
	nop
	mtc0	$s0, $12
	move	$sp, $s1
	lw	$gp, 16($sp)
	lw	$s1, 20($sp)
	lw	$s0, 24($sp)
	lw	$ra, 28($sp)
	jr	$ra
	addiu	$sp, $sp, 32

# void ee_call_frame(func, frame): kernel gọi một hàm syscall do game cài bằng SetSyscall.
# Tham số lấy nguyên 128 bit từ khung của nơi gọi ($a0-$a3, $t0-$t3, $gp); kết quả $v0 ghi lại vào khung.
	.globl ee_call_frame
ee_call_frame:
	addiu	$sp, $sp, -32
	sw	$ra, 28($sp)
	sw	$s0, 24($sp)
	sw	$s1, 20($sp)
	sw	$gp, 16($sp)
	move	$s1, $sp
	move	$s0, $a1
	move	$t9, $a0
	srl	$t4, $sp, 4
	sll	$sp, $t4, 4
	addiu	$sp, $sp, -32
	.irp n, 4, 5, 6, 7, 8, 9, 10, 11, 28
	LQ(\n, \n * 16, 16)
	.endr
	jalr	$t9
	nop
	sd	$v0, 2 * 16($s0)
	move	$sp, $s1
	lw	$gp, 16($sp)
	lw	$s1, 20($sp)
	lw	$s0, 24($sp)
	lw	$ra, 28($sp)
	jr	$ra
	addiu	$sp, $sp, 32

# Hàm của luồng trả về thì rơi vào đây: gọi ExitThread
	.globl ee_thread_exit_stub
ee_thread_exit_stub:
	addiu	$v1, $zero, 0x23
	syscall
1:	b	1b
	nop

# Luồng rỗi: chạy khi không còn luồng nào sẵn sàng, chỉ chờ ngắt
	.globl ee_idle_loop
ee_idle_loop:
1:	b	1b
	nop

	.globl ee_get_status
ee_get_status:
	mfc0	$v0, $12
	jr	$ra
	nop

	.globl ee_set_status
ee_set_status:
	mtc0	$a0, $12
	jr	$ra
	nop

	.bss
	.globl g_nest
	.globl g_frame
	.align 4
g_nest:	.word 0
g_frame:	.word 0

# void ee_tlb_write(index, pageMask, entryHi, entryLo0, entryLo1): ghi một mục của bảng TLB
	.text
	.globl ee_tlb_write
ee_tlb_write:
	mtc0	$a0, $0
	mtc0	$a1, $5
	mtc0	$a2, $10
	mtc0	$a3, $2
	lw	$t0, 16($sp)
	mtc0	$t0, $3
	.word	0x42000002          # tlbwi
	jr	$ra
	nop
