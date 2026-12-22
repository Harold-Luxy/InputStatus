@echo off
setlocal
call "%~dp0run.cmd" --debug
echo.
if defined LOCALAPPDATA (echo Debug log: %LOCALAPPDATA%\InputStatus-v0.2.27\debug.log) else (echo Debug log: %TEMP%\InputStatus-v0.2.27\debug.log)
pause
endlocal
