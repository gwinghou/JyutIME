@echo off
setlocal
cd /d "%~dp0"

echo Ending processes that loaded JyutIME.dll ...
echo.

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\kill-ime-processes.ps1" %*

set "RESULT=%ERRORLEVEL%"
echo.
if not "%RESULT%"=="0" (
    echo [ERROR] Script failed with exit code %RESULT%.
)
pause
exit /b %RESULT%
