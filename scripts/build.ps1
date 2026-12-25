# Build FileExplorerPremium (.nro) via devkitPro MSYS2, matching the
# devkitPro MSYS2 build pattern:
#   bash -lc "source /opt/devkitpro/devkita64.sh && cd <repo> && make ..."
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$msysPath = '/' + ($repoRoot.Substring(0, 1).ToLower()) + ($repoRoot.Substring(2) -replace '\\', '/')
$bash = 'C:\devkitPro\msys2\usr\bin\bash.exe'
if (-not (Test-Path $bash)) { throw "devkitPro MSYS2 bash not found at $bash" }
& $bash -lc "set -euo pipefail && source /opt/devkitpro/devkita64.sh && cd '$msysPath' && make -j8"
exit $LASTEXITCODE
