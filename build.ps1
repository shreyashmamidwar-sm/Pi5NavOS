param(
    [ValidateSet("rpi5", "qemu_virt")]
    [string]$Target = "rpi5",
    [string]$Cross = "aarch64-none-elf-",
    [switch]$StrictBlobs
)

$ErrorActionPreference = "Stop"

Write-Host "=== Pi5NavOS Build & Host Verification ===" -ForegroundColor Cyan

# 1. Verify firmware blob governance inventory
$blobArgs = @("tools/verify_blobs.py")
if ($StrictBlobs) { $blobArgs += "--strict" }
python @blobArgs
if ($LASTEXITCODE -ne 0) { throw "Blob governance check failed" }

# 2. Run host verification suites (crypto, power-fail, USB fuzz, static checks)
python tests/run_host_tests.py
if ($LASTEXITCODE -ne 0) { throw "Host tests failed" }

# 3. Check for AArch64 cross toolchain & make
$gcc = Get-Command "${Cross}gcc" -ErrorAction SilentlyContinue
$make = Get-Command "make" -ErrorAction SilentlyContinue

if (-not $gcc -or -not $make) {
    Write-Warning "Cross-toolchain ('${Cross}gcc') or 'make' not found on PATH."
    Write-Host "Install Arm GNU Toolchain (aarch64-none-elf) + make (or run inside WSL2/Linux) to emit kernel_2712.img."
    exit 0
}

make TARGET=$Target CROSS=$Cross
if ($LASTEXITCODE -ne 0) { throw "Kernel build failed" }
Write-Host "Build completed for target '$Target'." -ForegroundColor Green
