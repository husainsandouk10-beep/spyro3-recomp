@echo off
cd /d "%~dp0"
if not exist "Spyro3Launcher.exe" (
    echo Building Spyro3Launcher.exe for the first time...
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1"
    if errorlevel 1 (
        echo.
        echo Could not build Spyro3Launcher.exe. Make sure Visual Studio 2022 C++ Build Tools are installed.
        pause
        exit /b 1
    )
)
if "%~1"=="" (
    start "" "%~dp0Spyro3Launcher.exe"
) else (
    start "" "%~dp0Spyro3Launcher.exe" "%~1"
)
