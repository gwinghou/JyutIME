@echo off
rem ==========================================================================
rem tests\build_and_run.cmd - build and run all tests
rem
rem Run this from a "VS2017/VS2019 x64 Native Tools Command Prompt", or just
rem run it directly: if cl.exe is not in PATH, the script tries to initialize
rem the compiler environment by locating vcvars64.bat (VS2017 default install
rem paths first, then the legacy VS2019 path on the original build machine).
rem ==========================================================================
setlocal EnableExtensions

where cl >nul 2>nul
if not errorlevel 1 goto :have_cl

set "VCVARS="
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2017\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2017\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2017\Professional\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2017\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2017\Enterprise\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2017\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2017\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2017\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "F:\aispace\VisualStudio\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=F:\aispace\VisualStudio\VC\Auxiliary\Build\vcvars64.bat"

if not defined VCVARS (
    echo [ERROR] cl.exe not found. Run this from a VS2017 developer prompt.
    exit /b 1
)

call "%VCVARS%" >nul
where cl >nul 2>nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize Visual C++ environment: "%VCVARS%"
    exit /b 1
)

:have_cl
cd /d "%~dp0"

rem Use an isolated database file for tests, so the real user memory in
rem %LOCALAPPDATA%\JyutIME\user.db is never touched.
set "JYUTIME_MEMORY_DB=%~dp0_test_user.db"

echo === build sqlite3.obj ===
cl /nologo /c /TC /W0 /O2 /DSQLITE_THREADSAFE=1 /DSQLITE_OMIT_LOAD_EXTENSION /DSQLITE_DEFAULT_MEMSTATUS=0 /DSQLITE_OMIT_DEPRECATED /DSQLITE_OMIT_SHARED_CACHE "..\third_party\sqlite\sqlite3.c" /Fo:sqlite3.obj
if errorlevel 1 exit /b 1

echo === build dict_test ===
cl /nologo /EHsc /utf-8 /W3 dict_test.cpp "..\JyutIME\src\Dictionary.cpp" "..\JyutIME\src\DictBuilder.cpp" "..\JyutIME\src\OpenCc.cpp" "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" sqlite3.obj /Fe:dict_test.exe /link user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === build codepoint_test ===
cl /nologo /EHsc /utf-8 /W3 codepoint_test.cpp "..\JyutIME\src\Dictionary.cpp" "..\JyutIME\src\DictBuilder.cpp" "..\JyutIME\src\OpenCc.cpp" "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" sqlite3.obj /Fe:codepoint_test.exe /link user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === build dictbin_test ===
cl /nologo /EHsc /utf-8 /W3 dictbin_test.cpp "..\JyutIME\src\Dictionary.cpp" "..\JyutIME\src\DictBuilder.cpp" "..\JyutIME\src\OpenCc.cpp" "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" sqlite3.obj /Fe:dictbin_test.exe /link user32.lib advapi32.lib psapi.lib
if errorlevel 1 exit /b 1

echo === build memory_test ===
cl /nologo /EHsc /utf-8 /W3 memory_test.cpp "..\JyutIME\src\Memory.cpp" sqlite3.obj /Fe:memory_test.exe /link user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === build tip_smoke_test ===
cl /nologo /EHsc /utf-8 /W3 tip_smoke_test.cpp "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" sqlite3.obj /Fe:tip_smoke_test.exe /link ole32.lib oleaut32.lib uuid.lib user32.lib gdi32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === build real_typing_test ===
cl /nologo /EHsc /utf-8 /W3 real_typing_test.cpp "..\JyutIME\src\Memory.cpp" "..\JyutIME\src\Settings.cpp" sqlite3.obj /Fe:real_typing_test.exe /link ole32.lib oleaut32.lib uuid.lib user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === run dict_test ===
dict_test.exe "..\JyutIME\jyutping.dict.yaml"
set DICT_RC=%ERRORLEVEL%

echo === run codepoint_test ===
codepoint_test.exe
set CODE_RC=%ERRORLEVEL%

echo === run dictbin_test ===
dictbin_test.exe
set BIN_RC=%ERRORLEVEL%

echo === run memory_test ===
memory_test.exe
set MEM_RC=%ERRORLEVEL%

echo === run tip_smoke_test ===
tip_smoke_test.exe "..\x64\Release\JyutIME.dll"
set SMOKE_RC=%ERRORLEVEL%

echo === run real_typing_test ===
real_typing_test.exe
set TYPE_RC=%ERRORLEVEL%

if not "%DICT_RC%"=="0" exit /b %DICT_RC%
if not "%CODE_RC%"=="0" exit /b %CODE_RC%
if not "%BIN_RC%"=="0" exit /b %BIN_RC%
if not "%MEM_RC%"=="0" exit /b %MEM_RC%
if not "%SMOKE_RC%"=="0" exit /b %SMOKE_RC%
exit /b %TYPE_RC%