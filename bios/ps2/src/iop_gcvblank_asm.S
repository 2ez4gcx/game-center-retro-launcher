# BIOS PS2 của Game Center: module GCVBLANK, điểm vào và bảng hàm nhập. Mã do dự án tự viết, không dùng mã của Sony.
	.set noreorder
	.section .start, "ax"
	.globl _module_start
_module_start:
	j	gcvblank_start
	nop

# Hàm nhập từ module của game và từ GCIOP: LOADCORE thay mỗi cặp lệnh bằng lệnh nhảy tới hàm thật
#define IMPORT_TABLE(library, version) .word 0x41E00000, 0, version; .ascii library
#define IMPORT(name, ordinal) .globl name; name: jr $ra; addiu $zero, $zero, ordinal
#define IMPORT_END .word 0, 0

	.text
	.align 2
	IMPORT_TABLE("loadcore", 0x0101)
	IMPORT(RegisterLibraryEntries, 6)
	IMPORT_END
	IMPORT_TABLE("intrman\0", 0x0102)
	IMPORT(RegisterIntrHandler, 4)
	IMPORT(EnableIntr, 6)
	IMPORT(CpuSuspendIntr, 17)
	IMPORT(CpuResumeIntr, 18)
	IMPORT_END
	IMPORT_TABLE("thevent\0", 0x0101)
	IMPORT(CreateEventFlag, 4)
	IMPORT(iSetEventFlag, 7)
	IMPORT(iClearEventFlag, 9)
	IMPORT(WaitEventFlag, 10)
	IMPORT_END
