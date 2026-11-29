# Dựng BIOS PS2 của Game Center (mã tự viết, không có mã Sony) thành một file ROM 4 MB cho core PCSX2.
# Cần Zig (ziglang.org): dùng clang, ld.lld và objcopy đi kèm, có sẵn đích MIPS. Đã thử với Zig 0.17.1.
# (Bản LLVM chính thức cho Windows không có đích MIPS.)
#   ./bios/ps2/build.ps1 -Zig external/toolchain/zig-x86_64-windows-0.17.1/zig.exe -Out external/build/bios
param(
    [Parameter(Mandatory = $true)][string]$Zig,
    [string]$Out = (Join-Path $PSScriptRoot 'out'),
    # 14 ký tự: phiên bản (4), vùng (A = Mỹ), loại máy (C = máy thường), ngày (năm tháng ngày)
    [string]$RomVer = '0100AC20261128',
    # Cờ thêm cho trình biên dịch khi gỡ lỗi (ví dụ -DGC_FORCE_DISPLAY)
    [string[]]$Defines = @()
)
$ErrorActionPreference = 'Stop'
# Đường dẫn tuyệt đối: các hàm .NET bên dưới không theo thư mục hiện tại của PowerShell
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
$Zig = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Zig)
$src = Join-Path $PSScriptRoot 'src'
$obj = Join-Path $Out 'obj'
New-Item -ItemType Directory -Force $obj | Out-Null

$flags = @('-target', 'mipsel-freestanding-none', '-mno-abicalls', '-fno-pic', '-mno-gpopt', '-msoft-float',
    '-ffreestanding', '-fno-builtin', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-nostdlib', '-nostdinc', '-Os', '-Wall', '-Werror', "-I$src")

function Invoke-Tool([string]$tool, [string[]]$toolArgs) {
    # Cảnh báo của công cụ ra stderr không được làm script dừng; chỉ mã thoát mới quyết định
    $ErrorActionPreference = 'Continue'
    & $Zig $tool @toolArgs 2>&1 | ForEach-Object { Write-Host "$_" }
    if ($LASTEXITCODE -ne 0) { throw "zig $tool lỗi (mã $LASTEXITCODE)" }
}

# Biên dịch một nhóm file nguồn thành ảnh nhị phân chạy ở địa chỉ ghi trong script liên kết
function Build-Image([string]$name, [string[]]$sources, [string]$script, [string[]]$linkArgs = @()) {
    $objects = foreach ($source in $sources) {
        $o = Join-Path $obj ([IO.Path]::GetFileName($source) + '.o')
        # Mã phía IOP (R3000) chỉ được dùng lệnh MIPS I
        $cpu = if ($source -like 'iop_*') { '-mcpu=mips1' } else { '-mcpu=mips2' }
        Invoke-Tool 'cc' ($flags + $Defines + $cpu + @('-c', (Join-Path $src $source), '-o', $o))
        $o
    }
    $elf = Join-Path $obj "$name.elf"
    Invoke-Tool 'ld.lld' (@('-T', (Join-Path $src $script), '-o', $elf) + $linkArgs + $objects)
    $image = Join-Path $obj "$name.bin"
    Invoke-Tool 'objcopy' @('-O', 'binary', $elf, $image)
    [IO.File]::ReadAllBytes($image)
}

# Dựng một module IOP của BIOS nạp ở địa chỉ cố định, đóng thành file ELF mà LOADCORE của game nhận:
# phần đầu ELF, hai đoạn (đoạn mô tả module kiểu 0x70000080, đoạn nạp), rồi ảnh nhị phân.
function Build-IopModule([string]$name, [string[]]$sources, [uint32]$base, [uint32]$memory, [uint32]$tail = 0) {
    $image = Build-Image $name $sources 'iop_module.ld' @('--defsym', ('MODULE_BASE=0x{0:X}' -f $base), '--defsym', ('MODULE_MEMORY=0x{0:X}' -f $memory), '--defsym', ('MODULE_TAIL=0x{0:X}' -f $tail))
    $dataOffset = 160
    $file = New-Object byte[] ($dataOffset + $image.Length)
    $w32 = { param($o, $v) [Array]::Copy([BitConverter]::GetBytes([uint32]$v), 0, $file, $o, 4) }
    $w16 = { param($o, $v) [Array]::Copy([BitConverter]::GetBytes([uint16]$v), 0, $file, $o, 2) }
    [Array]::Copy([byte[]](0x7F, 0x45, 0x4C, 0x46, 1, 1, 1), 0, $file, 0, 7)
    & $w16 16 2; & $w16 18 8; & $w32 20 1; & $w32 24 $base; & $w32 28 52      # loại chạy được, MIPS, điểm vào, vị trí bảng đoạn
    & $w16 40 52; & $w16 42 32; & $w16 44 2; & $w16 46 40                       # cỡ phần đầu, cỡ mỗi đoạn, số đoạn, cỡ mục bảng vùng
    & $w32 52 0x70000080; & $w32 56 116; & $w32 68 28; & $w32 72 28             # đoạn mô tả module: vị trí 116, dài 28 byte
    & $w32 84 1; & $w32 88 $dataOffset; & $w32 92 $base; & $w32 96 $base      # đoạn nạp
    & $w32 100 $image.Length; & $w32 104 $memory; & $w32 108 7; & $w32 112 16
    & $w32 116 ([uint32]::MaxValue); & $w32 120 $base; & $w32 124 0                        # mô tả: không có tên riêng, điểm vào, gp
    & $w32 128 $image.Length; & $w32 132 0; & $w32 136 ($memory - $image.Length) # cỡ mã, cỡ dữ liệu, cỡ vùng xóa 0
    & $w16 140 0x0101
    [Array]::Copy($image, 0, $file, $dataOffset, $image.Length)
    , $file
}

# Các file trong ROM, theo thứ tự. RESET phải đứng đầu (CPU bắt đầu chạy từ byte đầu của ROM);
# ROMDIR là bảng thư mục, được điền sau khi biết đủ danh sách.
$files = [System.Collections.Generic.List[object]]::new()
$files.Add(@{ Name = 'RESET'; Data = (Build-Image 'reset' @('reset.S', 'ee_vectors.S', 'ee_kernel.c', 'ee_log.c', 'ee_lib.c', 'iop_boot.c', 'iop_reboot.c') 'reset.ld') })
$files.Add(@{ Name = 'ROMDIR'; Data = $null })
$files.Add(@{ Name = 'ROMVER'; Data = [Text.Encoding]::ASCII.GetBytes($RomVer + "`n`0") })
$files.Add(@{ Name = 'EELOAD'; Data = (Build-Image 'eeload' @('eeload_entry.S', 'eeload.c', 'ee_selftest.c', 'ee_log.c', 'ee_lib.c', 'ee_user.S') 'eeload.ld') })
# Module IOP của BIOS: GCIOP ở 0x1A0100 (vùng 0x1A0000-0x1AF000, 4 KB cuối là nhật ký của IOP), GCSIFINI ở 0x19E100
$files.Add(@{ Name = 'GCIOP'; Data = (Build-IopModule 'gciop' @('iop_gciop_asm.S', 'iop_gciop.c') 0x001A0100 0x0000EF00 0x1000) })
$files.Add(@{ Name = 'GCSIFINI'; Data = (Build-IopModule 'gcsifini' @('iop_gcsifini.S') 0x0019E100 0x00001800) })
$files.Add(@{ Name = 'GCVBLANK'; Data = (Build-IopModule 'gcvblank' @('iop_gcvblank_asm.S', 'iop_gcvblank.c') 0x0019C100 0x00001F00) })

# Bảng thư mục: mỗi mục 16 byte (tên 10 byte, cỡ thông tin phụ 2 byte, cỡ file 4 byte), kết thúc bằng mục rỗng
$dirSize = ($files.Count + 1) * 16
$dir = New-Object byte[] $dirSize
for ($i = 0; $i -lt $files.Count; $i++) {
    $file = $files[$i]
    $size = if ($file.Name -eq 'ROMDIR') { $dirSize } else { $file.Data.Length }
    $nameBytes = [Text.Encoding]::ASCII.GetBytes($file.Name)
    if ($nameBytes.Length -gt 10) { throw "Tên file trong ROM dài quá 10 ký tự: $($file.Name)" }
    [Array]::Copy($nameBytes, 0, $dir, $i * 16, $nameBytes.Length)
    [Array]::Copy([BitConverter]::GetBytes([uint32]$size), 0, $dir, $i * 16 + 12, 4)
}
($files | Where-Object { $_.Name -eq 'ROMDIR' }).Data = $dir

# Ghép các file, mỗi file bắt đầu ở bội số của 16 byte; phần còn lại của 4 MB để trống
$rom = New-Object byte[] (4MB)
$offset = 0
foreach ($file in $files) {
    if ($offset + $file.Data.Length -gt $rom.Length) { throw 'ROM vượt quá 4 MB' }
    [Array]::Copy($file.Data, 0, $rom, $offset, $file.Data.Length)
    '{0,-10} {1,8:X} {2,8}' -f $file.Name, $offset, $file.Data.Length
    $offset += [int]([Math]::Ceiling($file.Data.Length / 16) * 16)
}
$romPath = Join-Path $Out 'gamecenter-ps2-bios.bin'
[IO.File]::WriteAllBytes($romPath, $rom)
"Đã ghi $romPath ($offset byte có nội dung)"
