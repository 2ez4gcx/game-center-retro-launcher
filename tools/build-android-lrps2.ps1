# Dựng core PS2 (LRPS2, bản libretro của PCSX2, GPL-3.0) cho Android từ mã nguồn, có áp bản vá của dự án,
# rồi chép vào src/GameCenter.Android/cores/<abi>/libpcsx2_libretro_android.so. Thêm -Abi x86_64 để dựng cho máy ảo.
#
# Vì sao không dùng bản dựng sẵn của buildbot libretro: bộ dịch mã arm64 của core còn một lỗi làm game đứng ở cảnh 3D,
# và trên điện thoại core cần thêm vài thay đổi mới đạt tốc độ chơi được (xem android/lrps2/*.patch và
# Licenses/Android/LRPS2-Android-SOURCE.txt). Bản x86_64 dựng từ cùng mã nguồn để thử được đúng các thay đổi đó.
#
# Cần: git, Android NDK (đã thử r28), CMake và Ninja (bản đi kèm Android SDK dùng được).
#   ./tools/build-android-lrps2.ps1 -Ndk "$env:LOCALAPPDATA\Android\Sdk\ndk\28.2.13676358"
param(
    [Parameter(Mandatory = $true)][string]$Ndk,
    # Bản mã nguồn đã thử với bản vá
    [string]$Commit = '34e06fccbda3c601ee71dc131050807545855821',
    [string]$Repository = 'https://github.com/libretro/ps2',
    [string]$CMake = 'cmake',
    [string]$Abi = 'arm64-v8a'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$source = Join-Path $root 'external/lrps2'
$build = Join-Path $root "external/build/lrps2-$Abi"
$patches = Get-ChildItem (Join-Path $root 'android/lrps2') -Filter '*.patch' | Sort-Object Name

function Invoke-Native([string]$exe, [string[]]$arguments) {
    # git và cmake ghi tiến độ ra stderr; không để việc đó làm script dừng, chỉ mã thoát mới quyết định
    $ErrorActionPreference = 'Continue'
    & $exe @arguments 2>&1 | ForEach-Object { Write-Host "$_" }
    if ($LASTEXITCODE -ne 0) { throw "$exe $($arguments -join ' ') lỗi (mã $LASTEXITCODE)" }
}

if (-not (Test-Path (Join-Path $source '.git'))) {
    Invoke-Native 'git' @('clone', $Repository, $source)
}
Invoke-Native 'git' @('-C', $source, 'fetch', 'origin', $Commit)
# Bỏ các sửa đổi cũ trong thư mục nguồn (kể cả bản vá đã áp lần trước) rồi áp lại từ đầu
Invoke-Native 'git' @('-C', $source, 'checkout', '--force', $Commit)
foreach ($patch in $patches) {
    Write-Host "Áp bản vá $($patch.Name)"
    Invoke-Native 'git' @('-C', $source, 'apply', '--whitespace=nowarn', $patch.FullName)
}

$toolchain = Join-Path $Ndk 'build/cmake/android.toolchain.cmake'
Invoke-Native $CMake @('-S', $source, '-B', $build, '-G', 'Ninja', "-DCMAKE_TOOLCHAIN_FILE=$toolchain", "-DANDROID_ABI=$Abi",
    '-DANDROID_PLATFORM=android-24', '-DCMAKE_BUILD_TYPE=Release')
Invoke-Native $CMake @('--build', $build)

$strip = Get-ChildItem (Join-Path $Ndk 'toolchains/llvm/prebuilt') -Directory | Select-Object -First 1 |
    ForEach-Object { Join-Path $_.FullName 'bin/llvm-strip' }
if ($IsWindows -or $env:OS -eq 'Windows_NT') { $strip += '.exe' }
$target = Join-Path $root "src/GameCenter.Android/cores/$Abi"
New-Item -ItemType Directory -Force $target | Out-Null
$output = Join-Path $target 'libpcsx2_libretro_android.so'
Invoke-Native $strip @('--strip-unneeded', '-o', $output, (Join-Path $build 'bin/pcsx2_libretro.so'))
'{0,8:N1} MB  {1}' -f ((Get-Item $output).Length / 1MB), $output
