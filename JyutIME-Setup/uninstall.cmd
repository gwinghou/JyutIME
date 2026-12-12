@echo off
rem ==========================================================================
rem uninstall.cmd - unregister JyutIME (run as Administrator)
rem (Advanced: run "uninstall.cmd auto" to skip the pause at the end.)
rem ==========================================================================
setlocal

set "BASE=%~dp0"
set "LOG=%BASE%uninstall_result.txt"

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please run this script as Administrator. > "%LOG%"
    echo [ERROR] Please run this script as Administrator.
    if /i not "%~1"=="auto" pause
    exit /b 1
)

echo JyutIME uninstall  %DATE% %TIME%> "%LOG%"

if exist "%BASE%x64\Release\JyutIME.dll" (
    "%SystemRoot%\System32\regsvr32.exe" /s /u "%BASE%x64\Release\JyutIME.dll"
    echo   64-bit unregistered. >> "%LOG%"
)
if exist "%BASE%Release\JyutIME.dll" (
    "%SystemRoot%\SysWOW64\regsvr32.exe" /s /u "%BASE%Release\JyutIME.dll"
    echo   32-bit unregistered. >> "%LOG%"
)

echo Done. >> "%LOG%"
echo Done.
if /i not "%~1"=="auto" pause
exit /b 0
