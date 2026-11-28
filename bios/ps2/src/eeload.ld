/* Trình nạp game (file EELOAD trong ROM): kernel chép nguyên ảnh này vào RAM ở 0x82000 rồi chạy ở chế độ người dùng. */
ENTRY(_eeload_start)
SECTIONS
{
	. = 0x00082000;
	.text : { KEEP(*(.entry)) *(.text .text.*) *(.rodata .rodata.*) *(.got .got.*) *(.data .data.*) *(.sdata .sdata.*) . = ALIGN(16); }
	.bss (NOLOAD) : { *(.bss .bss.* .sbss .sbss.* COMMON) }
	_eeload_end = .;

	/DISCARD/ : { *(.eh_frame) *(.eh_frame_hdr) *(.reginfo) *(.MIPS.abiflags) *(.comment) *(.pdr) *(.gnu.attributes) *(.mdebug*) }
}
ASSERT(_eeload_start == 0x00082000, "diem vao cua EELOAD sai dia chi")
/* Kernel xóa sẵn vùng 0x82000..0xA2000 trước khi chép; ảnh và biến của trình nạp phải nằm gọn trong đó */
ASSERT(_eeload_end <= 0x000A2000, "EELOAD qua lon")
