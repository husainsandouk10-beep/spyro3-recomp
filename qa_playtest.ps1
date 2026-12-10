param(
    [ValidateSet("smoke", "homeworlds", "sunrise", "midday", "evening", "midnight", "bosses", "companions", "sparx", "speedways", "cutscenes", "full", "extended")]
    [string]$Preset = "smoke",
    [string]$Levels = "",
    [int]$PlayFrames = 240,
    [string]$RefDir = "",
    [string]$SaveBaseline = "",
    [switch]$Hd,
    [switch]$Widescreen,
    [switch]$Atlas,
    [switch]$MemCardRoundtrip,
    [switch]$Isolated,
    [switch]$AiTriage,
    [switch]$OpenReport
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Set-Location $root

$spec = if ($Levels) { $Levels } else { $Preset }
$argsList = @(
    "tools\qa_playtester.py",
    "--levels", $spec,
    "--play-frames", "$PlayFrames"
)
if ($RefDir)           { $argsList += @("--ref-dir", $RefDir) }
if ($SaveBaseline)     { $argsList += @("--save-baseline", $SaveBaseline) }
if ($Hd)               { $argsList += "--hd" }
if ($Widescreen)       { $argsList += "--widescreen" }
if ($Atlas)            { $argsList += "--atlas" }
if ($MemCardRoundtrip) { $argsList += "--memcard-roundtrip" }
if ($Isolated)         { $argsList += "--isolated" }
if ($AiTriage)         { $argsList += "--ai-triage" }

python @argsList
$rc = $LASTEXITCODE

if ($OpenReport) {
    $latest = Get-ChildItem -Path (Join-Path $root "qa_reports") -Directory | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($latest) {
        $html = Join-Path $latest.FullName "report.html"
        if (Test-Path $html) { Start-Process $html }
    }
}

exit $rc
