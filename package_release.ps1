param(
    [string]$Version = "v0.1.0-alpha"
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
$root = $PSScriptRoot
Set-Location $root

# Build standalone static-CRT (/MT) binaries so they run on ANY Windows 10/11 PC with zero extra DLLs or compilers!
Write-Host "Building standalone Windows x64 binaries..." -ForegroundColor Cyan
& (Join-Path $root "build.ps1") -BuildGame
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$gameExe = Join-Path $root "build\spyro3_game.exe"
if (-not (Test-Path $gameExe)) {
    throw "build\spyro3_game.exe not found! Run spyro3_recomp recompile first so spyro3_game.exe is built."
}

$distDir   = Join-Path $root "dist"
# RecompLauncher looks for "Windows" and "x64" in the release filename!
$stageName = "Spyro3Recomp-$Version-Windows-x64"
$stageDir  = Join-Path $distDir $stageName
$zipPath   = Join-Path $distDir "$stageName.zip"

if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
if (Test-Path $zipPath)  { Remove-Item -Force $zipPath }
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "rom") | Out-Null

# Portable ready-to-play release (ZERO game assets, ZERO ROMs, ZERO saves/logs/config.ini — player supplies their own disc!)
Copy-Item (Join-Path $root "Spyro3Launcher.exe") (Join-Path $stageDir "Spyro3Launcher.exe")
Copy-Item $gameExe (Join-Path $stageDir "spyro3_game.exe")
Copy-Item (Join-Path $root "build\spyro3_recomp.exe") (Join-Path $stageDir "spyro3_recomp.exe")
Copy-Item (Join-Path $root "recomplauncher.json") (Join-Path $stageDir "recomplauncher.json")
Copy-Item (Join-Path $root "README.md") $stageDir
Copy-Item (Join-Path $root "LICENSE") $stageDir
Copy-Item (Join-Path $root "rom\PUT_SPYRO3_ROM_HERE.txt") (Join-Path $stageDir "rom\")

Compress-Archive -Path $stageDir -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item -Recurse -Force $stageDir

Write-Host ""
Write-Host "Created standalone ready-to-play Windows x64 release:" -ForegroundColor Green
Write-Host "  $zipPath ($(([Math]::Round((Get-Item $zipPath).Length / 1MB, 2))) MB)" -ForegroundColor White
