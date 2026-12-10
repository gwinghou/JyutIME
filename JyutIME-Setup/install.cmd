@echo off
rem ==========================================================================
rem install.cmd - register JyutIME (run as Administrator)
rem
rem Registers both DLLs so that 64-bit and 32-bit programs can use the IME:
rem   x64\Release\JyutIME.dll   for 64-bit programs
rem   Release\JyutIME.dll       for 32-bit programs
rem
rem Right-click this file -> "Run as administrator".
rem (Advanced: run "install.cmd auto" to skip the pause at the end.)
rem Result is also written to install_result.txt next to this script.
rem ==========================================================================
setlocal

set "BASE=%~dp0"
set "LOG=%BASE%install_result.txt"

rem -- require administrator rights --
net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please run this script as Administrator. > "%LOG%"
    echo [ERROR] Please run this script as Administrator.
    if /i not "%~1"=="auto" pause
    exit /b 1
)

echo JyutIME install  %DATE% %TIME%> "%LOG%"

rem -- 64-bit DLL --
if exist "%BASE%x64\Release\JyutIME.dll" (
    echo Registering 64-bit JyutIME.dll ... >> "%LOG%"
    "%SystemRoot%\System32\regsvr32.exe" /s "%BASE%x64\Release\JyutIME.dll"
    if errorlevel 1 (
        echo [ERROR] 64-bit registration failed. >> "%LOG%"
        echo [ERROR] 64-bit registration failed.
        if /i not "%~1"=="auto" pause
        exit /b 1
    )
    echo   OK >> "%LOG%"
) else (
    echo [SKIP] x64\Release\JyutIME.dll not found - build it first. >> "%LOG%"
)

rem -- 32-bit DLL --
if exist "%BASE%Release\JyutIME.dll" (
    echo Registering 32-bit JyutIME.dll ... >> "%LOG%"
    "%SystemRoot%\SysWOW64\regsvr32.exe" /s "%BASE%Release\JyutIME.dll"
    if errorlevel 1 (
        echo [ERROR] 32-bit registration failed. >> "%LOG%"
        echo [ERROR] 32-bit registration failed.
        if /i not "%~1"=="auto" pause
        exit /b 1
    )
    echo   OK >> "%LOG%"
) else (
    echo [SKIP] Release\JyutIME.dll not found - build it first. >> "%LOG%"
)

echo Done. Now add "JyutIME" in Windows language settings. >> "%LOG%"
echo Done. Now add "JyutIME" in Windows language settings.
if /i not "%~1"=="auto" pause
exit /b 0
