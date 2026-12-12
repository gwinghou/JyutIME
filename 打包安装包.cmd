@echo off
rem ==========================================================================
rem 打包安装包.cmd - collect the runtime files needed on a NEW PC
rem
rem Output: .\JyutIME-Setup\  (copy this whole folder to the new machine)
rem
rem Prerequisite: build Release|x64 and Release|Win32 first, e.g.
rem   msbuild JyutIME.sln /p:Configuration=Release /p:Platform=x64
rem   msbuild JyutIME.sln /p:Configuration=Release /p:Platform=Win32
rem ==========================================================================
setlocal
set "BASE=%~dp0"
set "OUT=%BASE%JyutIME-Setup"

rem -- check build output exists --
if not exist "%BASE%x64\Release\JyutIME.dll" goto :missing
if not exist "%BASE%Release\JyutIME.dll" goto :missing
if not exist "%BASE%x64\Release\JyutIMEConfig.exe" goto :missing
if not exist "%BASE%Release\JyutIMEConfig.exe" goto :missing

rem -- clean and create package folder --
rmdir /s /q "%OUT%" 2>nul
mkdir "%OUT%\x64\Release" 2>nul
mkdir "%OUT%\Release" 2>nul

rem -- copy the5 runtime files --
copy /y "%BASE%x64\Release\JyutIME.dll" "%OUT%\x64\Release\" >nul
if errorlevel 1 goto :missing
copy /y "%BASE%Release\JyutIME.dll" "%OUT%\Release\" >nul
if errorlevel 1 goto :missing
copy /y "%BASE%x64\Release\JyutIMEConfig.exe" "%OUT%\x64\Release\" >nul
if errorlevel 1 goto :missing
copy /y "%BASE%Release\JyutIMEConfig.exe" "%OUT%\Release\" >nul
if errorlevel 1 goto :missing
copy /y "%BASE%install.cmd" "%OUT%\" >nul
copy /y "%BASE%uninstall.cmd" "%OUT%\" >nul

rem -- copy all docs (*.md: install tutorial + readme) --
copy /y "%BASE%*.md" "%OUT%\" >nul

echo.
echo OK: package created at
echo     %OUT%
echo.
echo Copy this folder to the new PC, then right-click install.cmd
echo and choose "Run as administrator". See the install tutorial
echo (the .md file in this folder) for details.
pause
exit /b 0

:missing
echo.
echo [ERROR] Build output not found.
echo Please build both platforms first:
echo   msbuild JyutIME.sln /p:Configuration=Release /p:Platform=x64
echo   msbuild JyutIME.sln /p:Configuration=Release /p:Platform=Win32
pause
exit /b 1
