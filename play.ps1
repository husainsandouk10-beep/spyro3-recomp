param(
    [string]$DiscPath = "",
    [switch]$Rebuild
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Set-Location $root

$cfgPath      = Join-Path $root "config.ini"
$romDir       = Join-Path $root "rom"
$recompExe    = Join-Path $root "build\spyro3_recomp.exe"
$gameExe      = Join-Path $root "build\spyro3_game.exe"
$genManifest  = Join-Path $root "generated\scus_94467_manifest.cmake"

function Read-ConfigRomPath {
    if (-not (Test-Path $cfgPath)) { return "" }
    foreach ($line in Get-Content $cfgPath) {
        $t = $line.Trim()
        if ($t -match '^rom_path\s*=\s*(.+)$') {
            return $Matches[1].Trim()
        }
    }
    return ""
}

function Save-ConfigRomPath([string]$path) {
    $lines = @()
    $updated = $false
    if (Test-Path $cfgPath) {
        foreach ($line in Get-Content $cfgPath) {
            if ($line.Trim() -match '^rom_path\s*=') {
                $lines += "rom_path=$path"
                $updated = $true
            } else {
                $lines += $line
            }
        }
    }
    if (-not $updated) {
        if ($lines.Count -eq 0) {
            $lines += "# Spyro 3 PS1 Static Recomp Configuration"
            $lines += "rom_path=$path"
            $lines += "hd_mode=1"
            $lines += "widescreen=1"
            $lines += "fullscreen=0"
        } else {
            $lines += "rom_path=$path"
        }
    }
    Set-Content -Path $cfgPath -Value $lines -Encoding UTF8
}

function Select-RomDialog {
    try {
        Add-Type -AssemblyName System.Windows.Forms | Out-Null
        $dlg = New-Object System.Windows.Forms.OpenFileDialog
        $dlg.Title  = "Select Spyro: Year of the Dragon (USA v1.1) PS1 Disc Image"
        $dlg.Filter = "PS1 Disc Image (*.bin;*.cue;*.iso)|*.bin;*.cue;*.iso|All Files (*.*)|*.*"
        if (Test-Path $romDir) { $dlg.InitialDirectory = $romDir }
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            return $dlg.FileName
        }
    } catch {
        # Fallback to console prompt if WinForms dialog cannot open
        return (Read-Host "Enter full path to your Spyro 3 (USA v1.1) .bin or .cue file").Trim('"')
    }
    return ""
}

function Find-VisualStudio {
    $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $p = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($p) { return $p }
    }
    foreach ($cand in @(
        "C:\Program Files\Microsoft Visual Studio\2022\Community",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional",
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise",
        "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
    )) {
        if (Test-Path (Join-Path $cand "VC\Auxiliary\Build\vcvars64.bat")) { return $cand }
    }
    return $null
}

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "   Spyro: Year of the Dragon - PS1 Static Recompiler"       -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host ""

# 1. Resolve ROM path: CLI/drag-and-drop -> config.ini -> rom/ folder -> native Windows File Picker
$savedRom = Read-ConfigRomPath
$romChanged = $false

if ($DiscPath) {
    if (-not (Test-Path $DiscPath)) {
        Write-Host "[ERROR] ROM file not found: $DiscPath" -ForegroundColor Red
        exit 1
    }
    $DiscPath = (Resolve-Path $DiscPath).Path
    if ($DiscPath -ne $savedRom) { $romChanged = $true }
} elseif ($savedRom -and (Test-Path $savedRom)) {
    $DiscPath = $savedRom
} else {
    if (Test-Path $romDir) {
        $found = Get-ChildItem -Path $romDir -File | Where-Object { $_.Extension -match '^\.(bin|cue|iso)$' } | Select-Object -First 1
        if ($found) {
            $DiscPath = $found.FullName
            $romChanged = $true
        }
    }
    if (-not $DiscPath) {
        Write-Host "No Spyro 3 ROM configured yet. Opening file picker..." -ForegroundColor Yellow
        $DiscPath = Select-RomDialog
        if (-not $DiscPath -or -not (Test-Path $DiscPath)) {
            Write-Host "Cancelled. Drop your Spyro 3 (USA v1.1) .bin/.cue into the 'rom' folder or run play.bat again." -ForegroundColor Yellow
            exit 1
        }
        $romChanged = $true
    }
}

Write-Host "ROM: $DiscPath" -ForegroundColor Gray

# 2. Check whether first-time build (or rebuild) is needed
$needsRecompTool = $Rebuild -or (-not (Test-Path $recompExe))
$needsGenCode    = $Rebuild -or (-not (Test-Path $genManifest))
$needsGameBuild  = $Rebuild -or $needsGenCode -or (-not (Test-Path $gameExe))
$needsVerify     = $Rebuild -or $needsGenCode -or $romChanged

if ($needsRecompTool -or $needsGameBuild) {
    $vs = Find-VisualStudio
    if (-not $vs) {
        Write-Host ""
        Write-Host "[ERROR] Visual Studio 2022 C++ Build Tools are required to compile the game on first run." -ForegroundColor Red
        Write-Host "Install them with this single command in PowerShell (or from visualstudio.microsoft.com):" -ForegroundColor Yellow
        Write-Host '  winget install Microsoft.VisualStudio.2022.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive"' -ForegroundColor White
        exit 1
    }
}

# 3. Build static recompiler tool if needed
if ($needsRecompTool) {
    Write-Host ""
    Write-Host "[1/4] Building static recompiler tool (spyro3_recomp.exe)..." -ForegroundColor Green
    & (Join-Path $root "build.ps1")
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

# 4. Verify the user's Spyro 3 disc image (NTSC-U v1.1 SHA-256 check)
if ($needsVerify) {
    Write-Host ""
    Write-Host "[2/4] Verifying Spyro 3 disc image..." -ForegroundColor Green
    & $recompExe verify $DiscPath
    if ($LASTEXITCODE -ne 0) {
        Write-Host ""
        Write-Host "Please provide a valid Spyro: Year of the Dragon (USA, v1.1 / Rev 1) .bin or .cue dump." -ForegroundColor Red
        exit $LASTEXITCODE
    }
}

# Save verified ROM path for instant future launches
if ($romChanged -or (-not (Test-Path $cfgPath))) {
    Save-ConfigRomPath $DiscPath
}

# 5. Statically recompile SCUS_944.67 -> generated/*.cpp if needed
if ($needsGenCode) {
    Write-Host ""
    Write-Host "[3/4] Statically recompiling MIPS executable from your ROM into C++20..." -ForegroundColor Green
    & $recompExe recompile $DiscPath (Join-Path $root "generated")
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

# 6. Compile native Windows game binary if needed
if ($needsGameBuild) {
    Write-Host ""
    Write-Host "[4/4] Compiling native Windows HD executable (one-time build, ~20-30s)..." -ForegroundColor Green
    & (Join-Path $root "build.ps1") -BuildGame
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Write-Host ""
    Write-Host "Build complete! Future launches will start instantly." -ForegroundColor Cyan
}

# 7. Launch Spyro 3!
Write-Host ""
Write-Host "  Move        : WASD / Arrows       (Controller: Left Stick / D-Pad)"
Write-Host "  Jump / OK   : Space or Z          (Controller: A / Cross)"
Write-Host "  Charge      : X or F              (Controller: X / Square)"
Write-Host "  Flame       : C or G              (Controller: B / Circle)"
Write-Host "  Look / Hover: V or R              (Controller: Y / Triangle)"
Write-Host "  Camera L/R  : Q / E               (Controller: LT / RT)"
Write-Host "  Start/Pause : Enter               (Controller: Start)"
Write-Host "  Atlas       : Backspace           (Controller: Back / Select)"
Write-Host "  HD / Classic: F1   |   16:9 / 4:3 : F2   |   Fullscreen: Alt+Enter / F11"
Write-Host "  Bug Snap    : F12  |   VRAM View  : Tab  |   Quit      : Esc"
Write-Host ""

# spyro3_game.exe is a GUI program, so wait for it explicitly to get its exit code.
$game = Start-Process -FilePath $gameExe -ArgumentList @("`"$DiscPath`"", "--window") -Wait -PassThru
exit $game.ExitCode
