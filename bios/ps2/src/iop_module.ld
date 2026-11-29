/* Module IOP của BIOS nạp ở địa chỉ cố định (MODULE_BASE truyền từ dòng lệnh liên kết): LOADCORE của game chép nguyên
   ảnh này vào RAM của IOP rồi gọi địa chỉ đầu tiên. */
ENTRY(_module_start)
SECTIONS
{
	. = MODULE_BASE;
	.text : { KEEP(*(.start)) *(.text .text.*) *(.rodata .rodata.*) *(.got .got.*) *(.data .data.*) *(.sdata .sdata.*) . = ALIGN(16); }
	.bss (NOLOAD) : { *(.bss .bss.* .sbss .sbss.* COMMON) }
	_module_end = .;

	/DISCARD/ : { *(.eh_frame) *(.eh_frame_hdr) *(.reginfo) *(.MIPS.abiflags) *(.comment) *(.pdr) *(.gnu.attributes) *(.mdebug*) }
}
ASSERT(_module_start == MODULE_BASE, "diem vao cua module khong nam o dau anh")
ASSERT(_module_end <= MODULE_BASE + MODULE_MEMORY - MODULE_TAIL, "module vuot qua vung nho danh cho no (ke ca phan duoi de danh rieng)")
