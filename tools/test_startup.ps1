# Launches spyro3_game.exe windowed, watches the game window with IsHungAppWindow ("Not Responding")
# every 100 ms, quits automatically after N VBlanks, and prints the [BOOT]/[SLOW]/[PERF] log lines.
# Usage: .\tools\test_startup.ps1 -Disc <path to .cue/.bin> [-Vblanks 1500] [-Runs 1]
param(
    [Parameter(Mandatory = $true)][string]$Disc,
    [int]$Vblanks = 1500,
    [int]$Runs = 1,
    [string]$Exe = (Join-Path $PSScriptRoot "..\build\spyro3_game.exe"),
    [string]$OutRoot = (Join-Path $PSScriptRoot "..\qa_runs\startup")
)
$ErrorActionPreference = "Stop"
Add-Type -Namespace Startup -Name Win -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowW(string cls, string title);
[DllImport("user32.dll")] public static extern bool IsHungAppWindow(System.IntPtr h);
'@
for ($run = 1; $run -le $Runs; $run++) {
    $data = Join-Path $OutRoot "run$run"
    if (Test-Path $data) { Remove-Item -Recurse -Force $data }
    New-Item -ItemType Directory -Force -Path $data | Out-Null
    $argList = @("--game", "`"$Disc`"", "--window", "--data", "`"$data`"", "--debug-quit-after", "$Vblanks")
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru
    $null = $p.Handle
    $hungSamples = 0; $samples = 0; $firstWindowMs = -1
    while (-not $p.HasExited) {
        $h = [Startup.Win]::FindWindowW("Spyro3RecompWindowClass", [NullString]::Value)
        if ($h -ne [System.IntPtr]::Zero) {
            if ($firstWindowMs -lt 0) { $firstWindowMs = $sw.ElapsedMilliseconds }
            $samples++
            if ([Startup.Win]::IsHungAppWindow($h)) { $hungSamples++ }
        }
        Start-Sleep -Milliseconds 100
    }
    $p.WaitForExit()
    Write-Host ("[run {0}] exit={1} window_after={2} ms  not_responding_samples={3}/{4}" -f $run, $p.ExitCode, $firstWindowMs, $hungSamples, $samples)
    $log = Join-Path $data "logs\latest_session.log"
    if (Test-Path $log) {
        Get-Content $log | Where-Object { $_ -match "\[BOOT\]|\[SLOW\]|\[PERF\]|Session Ended" } | ForEach-Object { "    " + $_.Substring([Math]::Min(22, $_.Length)) }
    }
}
