@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "APPNAME=InputStatus"
set "RUNDIR=%LOCALAPPDATA%\InputStatus-v0.2.27"
if not defined LOCALAPPDATA set "RUNDIR=%TEMP%\InputStatus-v0.2.27"
if not exist "%RUNDIR%" mkdir "%RUNDIR%"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\build.ps1" -Root "%ROOT%" -OutDir "%RUNDIR%"
if errorlevel 1 (
    echo.
    echo Build failed. Visual Studio 2022 Build Tools ^(C++ workload^) and Windows SDK are required.
    pause
    exit /b 1
)
set "INPUTSTATUS_CONFIG=%ROOT%\config.json"
if /I "%~1"=="--debug" set "INPUTSTATUS_DEBUG=1"
start "" "%RUNDIR%\%APPNAME%.exe"
endlocal
