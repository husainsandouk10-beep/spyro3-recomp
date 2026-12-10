# Runs spyro3_game.exe once per --debug-fatal path in windowed mode, dismisses the error
# message box automatically, and prints the exit code + the last session-log lines.
# Usage: .\tools\test_fatal_paths.ps1 -Disc <path to .cue/.bin> [-Kinds recursion,unmapped]
param(
    [Parameter(Mandatory = $true)][string]$Disc,
    [string[]]$Kinds = @("max-calls", "max-dispatch", "loop-watchdog", "recursion", "overlay-watchdog", "unmapped", "break", "crash", "quit"),
    [string]$Exe = (Join-Path $PSScriptRoot "..\build\spyro3_game.exe"),
    [string]$OutRoot = (Join-Path $PSScriptRoot "..\qa_runs\fatal_paths"),
    [int]$AtVblank = 300
)
$ErrorActionPreference = "Stop"
Add-Type -Namespace Fatal -Name Win -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowW(string cls, string title);
[DllImport("user32.dll")] public static extern bool PostMessageW(System.IntPtr h, uint msg, System.IntPtr w, System.IntPtr l);
'@
New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null
foreach ($k in $Kinds) {
    $data = Join-Path $OutRoot $k
    if (Test-Path $data) { Remove-Item -Recurse -Force $data }
    New-Item -ItemType Directory -Force -Path $data | Out-Null
    $argList = @("--game", "`"$Disc`"", "--window", "--data", "`"$data`"")
    if ($k -eq "quit") { $argList += @("--debug-quit-after", "$AtVblank") }
    else { $argList += @("--debug-fatal", $k, "--debug-fatal-at", "$AtVblank") }
    $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru -RedirectStandardError (Join-Path $data "stderr.txt") -RedirectStandardOutput (Join-Path $data "stdout.txt")
    $null = $p.Handle # keep the process handle so ExitCode is available after exit
    $boxSeen = $false
    $deadline = (Get-Date).AddSeconds(90)
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
        foreach ($t in @("Spyro 3 Recomp - fatal error", "Spyro 3 Recomp - crash")) {
            $h = [Fatal.Win]::FindWindowW([NullString]::Value, $t) # $null would become "" and never match
            if ($h -ne [System.IntPtr]::Zero) {
                $boxSeen = $true
                Start-Sleep -Milliseconds 500
                [Fatal.Win]::PostMessageW($h, 0x0111, [System.IntPtr]1, [System.IntPtr]::Zero) | Out-Null # WM_COMMAND IDOK
            }
        }
        Start-Sleep -Milliseconds 200
    }
    if (-not $p.HasExited) { $p.Kill(); Write-Host "[$k] TIMEOUT (killed)"; continue }
    $p.WaitForExit()
    $log = Join-Path $data "logs\latest_session.log"
    $bmp = Join-Path $data "logs\crash_screen.bmp"
    Write-Host ("[{0}] exit={1} message_box={2} crash_screen.bmp={3}" -f $k, $p.ExitCode, $boxSeen, (Test-Path $bmp))
    if (Test-Path $log) {
        Get-Content $log | Where-Object { $_ -match "\[FATAL\]|Session Ended" } | ForEach-Object { "    $_" }
    }
}
