# Build the native S2 (.nro) target via devkitPro MSYS2 + libounce
# CMake toolchain (libounce platform).
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$msysPath = '/' + ($repoRoot.Substring(0, 1).ToLower()) + ($repoRoot.Substring(2) -replace '\\', '/')
$bash = 'C:\devkitPro\msys2\usr\bin\bash.exe'
if (-not (Test-Path $bash)) { throw "devkitPro MSYS2 bash not found at $bash" }
& $bash -lc "set -euo pipefail && source /opt/devkitpro/devkita64.sh && cd '$msysPath' && cmake --preset s2 && cmake --build --preset s2"
exit $LASTEXITCODE
