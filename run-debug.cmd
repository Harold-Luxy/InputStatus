@echo off
setlocal
call "%~dp0run.cmd" --debug
echo.
echo Debug log: %~dp0debug.log
pause
endlocal
