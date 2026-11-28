/* Ảnh BIOS phía EE (file RESET): mã và hằng chạy thẳng từ ROM ở 0xBFC00000; biến nằm trong RAM của EE.
   Biến có giá trị đầu (.data) nằm trong ROM ngay sau mã, kernel chép sang RAM lúc khởi động. */
ENTRY(_start)
SECTIONS
{
	. = 0xBFC00000;
	.text : { KEEP(*(.reset)) *(.text .text.*) *(.rodata .rodata.*) *(.got .got.*) . = ALIGN(16); }
	_data_rom = .;

	. = 0x80010000;
	.data : AT(_data_rom) { _data_start = .; *(.data .data.*) *(.sdata .sdata.*) . = ALIGN(16); _data_end = .; }
	.bss (NOLOAD) : { _bss_start = .; *(EXCLUDE_FILE(*iop_*) .bss .bss.* .sbss .sbss.* COMMON) . = ALIGN(16); _bss_end = .; }
	. += 0x8000;
	_ee_kernel_stack_top = .;

	/* Biến của mã phía IOP: nằm trong RAM của IOP (bộ nhớ riêng, 2 MB), không cần xóa về 0 lúc khởi động */
	. = 0x800C0000;
	.iopbss (NOLOAD) : { *iop_*(.bss .bss.* .sbss .sbss.* COMMON) }

	/DISCARD/ : { *(.eh_frame) *(.eh_frame_hdr) *(.reginfo) *(.MIPS.abiflags) *(.comment) *(.pdr) *(.gnu.attributes) *(.mdebug*) }
}

/* CPU bắt đầu chạy từ byte đầu của ROM, nên _start phải nằm đúng ở đó */
ASSERT(_start == 0xBFC00000, "_start khong nam o dau ROM")
/* Vùng 0x60000..0x70000 của RAM là nhật ký của BIOS; 0x70000..0x80000 để trống cho mã kernel mà thư viện trong game tự chép vào */
ASSERT(_ee_kernel_stack_top <= 0x80060000, "kernel EE lan sang vung nhat ky")
