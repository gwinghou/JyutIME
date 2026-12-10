@echo off
rem ==========================================================================
rem tests\build_and_run.cmd - build and run all tests
rem
rem Run this from a "VS2019 x64 Native Tools Command Prompt", or just run it
rem directly: it will try to initialize the compiler environment from
rem F:\aispace\VisualStudio\VC\Auxiliary\Build\vcvars64.bat
rem ==========================================================================
setlocal

where cl >nul 2>nul
if errorlevel 1 (
    if exist "F:\aispace\VisualStudio\VC\Auxiliary\Build\vcvars64.bat" (
        call "F:\aispace\VisualStudio\VC\Auxiliary\Build\vcvars64.bat" >nul
    ) else (
        echo [ERROR] cl.exe not found. Run this from a VS2019 developer prompt.
        exit /b 1
    )
)

cd /d "%~dp0"

echo === build dict_test ===
cl /nologo /EHsc /utf-8 /W3 dict_test.cpp "..\JyutIME\src\Dictionary.cpp" "..\JyutIME\src\OpenCc.cpp" "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" /Fe:dict_test.exe /link user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === build tip_smoke_test ===
cl /nologo /EHsc /utf-8 /W3 tip_smoke_test.cpp "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" /Fe:tip_smoke_test.exe /link ole32.lib oleaut32.lib uuid.lib user32.lib gdi32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === build real_typing_test ===
cl /nologo /EHsc /utf-8 /W3 real_typing_test.cpp "..\JyutIME\src\Memory.cpp" "..\JyutIME\src\Settings.cpp" /Fe:real_typing_test.exe /link ole32.lib oleaut32.lib uuid.lib user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === run dict_test ===
dict_test.exe "..\JyutIME\jyutping.dict.yaml"
set DICT_RC=%ERRORLEVEL%

echo === run tip_smoke_test ===
tip_smoke_test.exe "..\x64\Release\JyutIME.dll"
set SMOKE_RC=%ERRORLEVEL%

echo === run real_typing_test ===
real_typing_test.exe
set TYPE_RC=%ERRORLEVEL%

if not "%DICT_RC%"=="0" exit /b %DICT_RC%
if not "%SMOKE_RC%"=="0" exit /b %SMOKE_RC%
exit /b %TYPE_RC%
