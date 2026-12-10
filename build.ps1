param(
    [string]$BuildType = "RelWithDebInfo",
    [switch]$BuildGame,
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$vsPath = $null
$vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path $vswhere) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
}
if (-not $vsPath) {
    foreach ($candidate in @(
        "C:\Program Files\Microsoft Visual Studio\2022\Community",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional",
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise",
        "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
    )) {
        if (Test-Path (Join-Path $candidate "VC\Auxiliary\Build\vcvars64.bat")) {
            $vsPath = $candidate
            break
        }
    }
}
if (-not $vsPath) {
    throw "Visual Studio installation not found."
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
$cmake  = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja  = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

$buildDir = Join-Path $PSScriptRoot "build"
if ($Clean -and (Test-Path $buildDir)) {
    Remove-Item -Recurse -Force $buildDir
}

$gameFlag = if ($BuildGame) { "-DSPYRO3_BUILD_RECOMPILED=ON" } else { "-DSPYRO3_BUILD_RECOMPILED=OFF" }

$cmd = "`"$vcvars`" && `"$cmake`" -S `"$PSScriptRoot`" -B `"$buildDir`" -G Ninja `"-DCMAKE_MAKE_PROGRAM=$ninja`" -DCMAKE_BUILD_TYPE=$BuildType -DCMAKE_POLICY_DEFAULT_CMP0141=NEW -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded $gameFlag && `"$cmake`" --build `"$buildDir`""
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
