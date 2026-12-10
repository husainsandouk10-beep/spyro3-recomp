param(
    [string]$Version = "v0.1.1-alpha"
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

# spyro3_game.exe must be a GUI program (PE subsystem 2) so players never get a console window.
function Get-PeSubsystem([string]$Path) {
    $b = [System.IO.File]::ReadAllBytes($Path)
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    return [BitConverter]::ToUInt16($b, $pe + 24 + 68)
}
foreach ($exe in @($gameExe, (Join-Path $root "Spyro3Launcher.exe"))) {
    $sub = Get-PeSubsystem $exe
    if ($sub -ne 2) { throw "$exe has PE subsystem $sub (expected 2 = Windows GUI)." }
}
foreach ($doc in @("CHANGELOG.md", "PLAYTEST.md")) {
    if (-not (Test-Path (Join-Path $root $doc))) { throw "$doc is missing." }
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

# Portable release: no disc image, no levels/graphics/audio, no saves/logs/config.ini (read from the player's own disc).
# spyro3_game.exe does contain code machine-translated from SCUS_944.67 (see README/LICENSE).
Copy-Item (Join-Path $root "Spyro3Launcher.exe") (Join-Path $stageDir "Spyro3Launcher.exe")
Copy-Item $gameExe (Join-Path $stageDir "spyro3_game.exe")
Copy-Item (Join-Path $root "recomplauncher.json") (Join-Path $stageDir "recomplauncher.json")
Copy-Item (Join-Path $root "README.md") $stageDir
Copy-Item (Join-Path $root "LICENSE") $stageDir
Copy-Item (Join-Path $root "CHANGELOG.md") $stageDir
Copy-Item (Join-Path $root "PLAYTEST.md") $stageDir
Copy-Item (Join-Path $root "rom\PUT_SPYRO3_ROM_HERE.txt") (Join-Path $stageDir "rom\")

# Pack files directly at the top of the zip with POSIX '/' separators (no outer wrapper folder)
# so RecompLauncher finds recomplauncher.json and spyro3_game.exe directly at the zip root!
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    $baseLen = $stageDir.TrimEnd('\', '/').Length + 1
    Get-ChildItem -Path $stageDir -Recurse -File | ForEach-Object {
        $entryName = $_.FullName.Substring($baseLen).Replace('\', '/')
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $_.FullName, $entryName, [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }
} finally {
    $zip.Dispose()
}
Remove-Item -Recurse -Force $stageDir

Write-Host ""
Write-Host "Zip contents:" -ForegroundColor Cyan
$zr = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
try { $zr.Entries | ForEach-Object { Write-Host ("  {0,-28} {1,12:N0} bytes" -f $_.FullName, $_.Length) } } finally { $zr.Dispose() }
$hash = (Get-FileHash -Algorithm SHA256 $zipPath).Hash.ToLower()
Write-Host ""
Write-Host "Created standalone ready-to-play Windows x64 release:" -ForegroundColor Green
Write-Host "  SHA-256: $hash" -ForegroundColor White
Write-Host "  $zipPath ($(([Math]::Round((Get-Item $zipPath).Length / 1MB, 2))) MB)" -ForegroundColor White
