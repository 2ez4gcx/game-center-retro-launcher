/* File RESET: mã khởi động chạy thẳng từ ROM ở 0xBFC00000; biến tạm và ngăn xếp nằm trong RAM của EE. */
ENTRY(_start)
SECTIONS
{
	. = 0xBFC00000;
	.text : { KEEP(*(.reset)) *(.text .text.*) *(.rodata .rodata.*) }
	. = ALIGN(16);
	_reset_end = .;

	. = 0x80010000;
	.bss (NOLOAD) : { *(.data .data.*) *(.sdata .sdata.*) *(.bss .bss.*) *(.sbss .sbss.*) *(COMMON) }
	. = ALIGN(16);
	. += 0x4000;
	_ee_boot_stack_top = .;

	/DISCARD/ : { *(.reginfo) *(.MIPS.abiflags) *(.comment) *(.pdr) *(.gnu.attributes) *(.mdebug*) }
}
