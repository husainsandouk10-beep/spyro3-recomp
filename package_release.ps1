param(
    [string]$Version = "v0.1.0-alpha"
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
$root = $PSScriptRoot
Set-Location $root

# Ensure clean-room tools (Spyro3Launcher.exe + spyro3_recomp.exe) are built up to date.
Write-Host "Building clean-room launcher & recompiler..." -ForegroundColor Cyan
& (Join-Path $root "build.ps1")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$distDir   = Join-Path $root "dist"
# RecompLauncher looks for "Windows" and "x64" in the release filename!
$stageName = "Spyro3Recomp-$Version-Windows-x64"
$stageDir  = Join-Path $distDir $stageName
$zipPath   = Join-Path $distDir "$stageName.zip"

if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
if (Test-Path $zipPath)  { Remove-Item -Force $zipPath }
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "build") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "rom") | Out-Null

# Copy ONLY 100% clean-room files (ZERO generated/, ZERO ROMs, ZERO saves/logs/config.ini!)
Copy-Item (Join-Path $root "Spyro3Launcher.exe") (Join-Path $stageDir "Spyro3Launcher.exe")
Copy-Item (Join-Path $root "recomplauncher.json") (Join-Path $stageDir "recomplauncher.json")
Copy-Item (Join-Path $root "build\spyro3_recomp.exe") (Join-Path $stageDir "build\spyro3_recomp.exe")
Copy-Item (Join-Path $root "CMakeLists.txt") $stageDir
Copy-Item (Join-Path $root "build.ps1") $stageDir
Copy-Item (Join-Path $root "play.bat") $stageDir
Copy-Item (Join-Path $root "play.ps1") $stageDir
Copy-Item (Join-Path $root "README.md") $stageDir
Copy-Item (Join-Path $root "LICENSE") $stageDir
Copy-Item (Join-Path $root ".gitignore") $stageDir
Copy-Item (Join-Path $root "rom\PUT_SPYRO3_ROM_HERE.txt") (Join-Path $stageDir "rom\")
Copy-Item -Recurse (Join-Path $root "src") (Join-Path $stageDir "src")

Compress-Archive -Path $stageDir -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item -Recurse -Force $stageDir

Write-Host ""
Write-Host "Created clean-room RecompLauncher-compatible release package:" -ForegroundColor Green
Write-Host "  $zipPath ($(([Math]::Round((Get-Item $zipPath).Length / 1MB, 2))) MB)" -ForegroundColor White
