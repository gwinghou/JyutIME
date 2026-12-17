; JyutIME 粤拼输入法的 NSIS 安装脚本
; 编译:用 HM NIS Edit 打开本文件,菜单 NSIS -> 编译脚本(Ctrl+F9);
;       或运行 makensis.exe JyutIME.nsi
; 注意:本文件是 ANSI(GBK) 编码,HM NIS Edit 可以直接打开;
;       用别的编辑器打开时请选 GBK 编码,不要另存成 UTF-8
; 前提:已编译好 Release|x64 和 Release|Win32

Unicode true

!include "MUI2.nsh"
!include "LogicLib.nsh"

!define MyAppVersion "1.3.0"
!define PRODUCT_WEB_SITE "https://github.com/gwinghou/JyutIME/releases"
!define MyAppRegKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\JyutIME"

Name "实用粤拼输入法 1.3"
OutFile "JyutIME-Setup-${MyAppVersion}.exe"
; 安装程序和卸载程序的图标(项目自带的"粤"字图标)。exe 文件、向导窗口、开始菜单里的
; 卸载快捷方式都用它。必须写成 MUI_ICON / MUI_UNICON:单独写一行 Icon 会在后面
; 被 MUI 的默认图标覆盖掉。
!define MUI_ICON "..\JyutIME\res\JyutIME.ico"
!define MUI_UNICON "..\JyutIME\res\JyutIME.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "ngjoeng.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "ngjoeng.bmp"
VIProductVersion "${MyAppVersion}.0"
VIAddVersionKey "ProductName" "实用粤拼输入法"
VIAddVersionKey "FileDescription" "JyutIME 安装程序"
VIAddVersionKey "FileVersion" "${MyAppVersion}.0"
VIAddVersionKey "LegalCopyright" "Copyright (c) 2026 gwinghou"


; 默认安装目录(C:\Program Files\JyutIME)。用户可以在"选择安装位置"页改成别的路径。
; 注意:注册表里记的是 DLL 的绝对路径,装好后不要移动这个文件夹。
InstallDir "$PROGRAMFILES64\JyutIME"
; 记住上次选的安装目录:升级时默认装回原处(输入法注册的是那个位置的 DLL)
InstallDirRegKey HKLM "Software\JyutIME" "InstallDir"
; 注册输入法要写 HKLM,必须管理员权限
RequestExecutionLevel admin
BrandingText "QQ群:796605788"

; ---------- 向导页面 ----------
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_TEXT "安装完成。还差一步才能打字:在“语言和区域”设置里打开“中文(简体,中国)”的语言选项,添加键盘“实用粤拼输入法”。"
; 注意:MUI 只有在定义了 MUI_FINISHPAGE_RUN / MUI_FINISHPAGE_SHOWREADME 本身时才会创建勾选项,
;       只定义 _FUNCTION 是不够的(函数会被编译器当成"未引用"清掉)。用函数时这两项留空定义即可。
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION OpenConfig
!define MUI_FINISHPAGE_RUN_TEXT "打开 JyutIME 设置"
!define MUI_FINISHPAGE_RUN_NOTCHECKED

!define MUI_FINISHPAGE_SHOWREADME 
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION OpenLanguageSettings
!define MUI_FINISHPAGE_SHOWREADME_TEXT "打开“语言和区域”设置,添加 JyutIME 键盘"

; "选择安装位置"页:默认 C:\Program Files\JyutIME,可以点"浏览"或直接改路径。
; 说明文字里加了一句提醒:装好后不要移动文件夹。
!define MUI_DIRECTORYPAGE_TEXT_TOP "安装程序将把实用粤拼输入法 安装到下列文件夹。要安装到不同的文件夹,请单击 [浏览(B)] 并选择其它文件夹。$\r$\n$\r$\n注意:输入法的注册信息记录的是这里的绝对路径,安装后请不要移动或删除这个文件夹。"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "SimpChinese"

Function .onInit
  ; 用 64 位注册表视图,快捷方式建到所有用户的开始菜单。
  ; (这两条不能写在 Section 和 Function 之外)
  SetRegView 64
  SetShellVarContext all
  ; 只支持 64 位 Windows:Sysnative 目录只有 64 位系统才有
  ${IfNot} ${FileExists} "$WINDIR\Sysnative\regsvr32.exe"
    MessageBox MB_ICONSTOP|MB_OK "JyutIME 只支持 64 位的 Windows 10/11。"
    Abort
  ${EndIf}
FunctionEnd

; ---------- 升级时给被占用的旧 DLL 让路 ----------
; 被程序占用的 DLL 不能删除、不能覆盖,但可以改名:先把它改名,新 DLL 就能写进原位置,
; 旧文件登记为"下次重启时删除"。正在运行的程序继续用旧文件,重开后就是新版。
!macro MakeWay SRCFILE
  ${If} ${FileExists} "${SRCFILE}"
    ClearErrors
    Delete "${SRCFILE}"
    ${If} ${Errors}
      Rename "${SRCFILE}" "${SRCFILE}.$HWNDPARENT.old"
      ; MoveFileEx(旧文件, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)
      System::Call 'kernel32::MoveFileExW(w "${SRCFILE}.$HWNDPARENT.old", p 0, i 4) i.r0'
    ${EndIf}
  ${EndIf}
!macroend

; ---------- 安装 ----------
Section "JyutIME" SecMain
  SetRegView 64
  SetShellVarContext all

  SetOutPath "$INSTDIR"
  !insertmacro MakeWay "$INSTDIR\JyutIME.dll"
  !insertmacro MakeWay "$INSTDIR\x86\JyutIME.dll"

  ; 64 位输入法 + 设置程序(设置程序必须和 64 位 DLL 同目录)
  File "..\x64\Release\JyutIME.dll"
  File "..\x64\Release\JyutIMEConfig.exe"
  ; 32 位输入法,给 32 位程序用;旁边也放一份设置程序
  SetOutPath "$INSTDIR\x86"
  File "..\Release\JyutIME.dll"
  File "..\Release\JyutIMEConfig.exe"

  ; 注册输入法(和 install.cmd 做的事一样)。
  ; NSIS 安装程序本身是 32 位进程,要经 Sysnative 才能调到 64 位的 regsvr32。
  DetailPrint "正在注册输入法..."
  ExecWait '"$WINDIR\Sysnative\regsvr32.exe" /s "$INSTDIR\JyutIME.dll"' $R0
  ExecWait '"$WINDIR\SysWOW64\regsvr32.exe" /s "$INSTDIR\x86\JyutIME.dll"' $R1
  ${If} $R0 != 0
  ${OrIf} $R1 != 0
    MessageBox MB_ICONSTOP|MB_OK "注册输入法失败(错误码 $R0 / $R1)。$\n$\n请重新运行一次安装程序;仍然失败,就重启电脑后再试。"
  ${EndIf}

  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  CreateDirectory "$SMPROGRAMS\JyutIME"
  CreateShortcut "$SMPROGRAMS\JyutIME\JyutIME 设置.lnk" "$INSTDIR\JyutIMEConfig.exe"
  CreateShortcut "$SMPROGRAMS\JyutIME\卸载 JyutIME.lnk" "$INSTDIR\uninstall.exe"

  ; "应用和功能"里的卸载条目
  WriteRegStr HKLM "${MyAppRegKey}" "DisplayName" "实用粤拼输入法"
  WriteRegStr HKLM "${MyAppRegKey}" "DisplayVersion" "${MyAppVersion}"
  WriteRegStr HKLM "${MyAppRegKey}" "Publisher" "JyutIME"
  WriteRegStr HKLM "${MyAppRegKey}" "DisplayIcon" "$INSTDIR\JyutIMEConfig.exe"
  WriteRegStr HKLM "${MyAppRegKey}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${MyAppRegKey}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${MyAppRegKey}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKLM "${MyAppRegKey}" "NoModify" 1
  WriteRegDWORD HKLM "${MyAppRegKey}" "NoRepair" 1
  ; 记住这次选的安装目录(见开头的 InstallDirRegKey),升级时默认装回这里
  WriteRegStr HKLM "Software\JyutIME" "InstallDir" "$INSTDIR"
SectionEnd

; ---------- 卸载 ----------
Section "Uninstall"
  SetRegView 64
  SetShellVarContext all

  ; 先反注册(64 位、32 位各一次),再删文件
  ExecWait '"$WINDIR\Sysnative\regsvr32.exe" /s /u "$INSTDIR\JyutIME.dll"' $R0
  ExecWait '"$WINDIR\SysWOW64\regsvr32.exe" /s /u "$INSTDIR\x86\JyutIME.dll"' $R1

  ; DLL 还被占用时,/REBOOTOK 会登记为下次重启再删,向导结尾会询问是否重启
  Delete /REBOOTOK "$INSTDIR\JyutIME.*.old"
  Delete /REBOOTOK "$INSTDIR\JyutIME.dll"
  Delete /REBOOTOK "$INSTDIR\JyutIMEConfig.exe"
  Delete /REBOOTOK "$INSTDIR\x86\JyutIME.*.old"
  Delete /REBOOTOK "$INSTDIR\x86\JyutIME.dll"
  Delete /REBOOTOK "$INSTDIR\x86\JyutIMEConfig.exe"
  RMDir "$INSTDIR\x86"

  Delete "$SMPROGRAMS\JyutIME\JyutIME 设置.lnk"
  Delete "$SMPROGRAMS\JyutIME\卸载 JyutIME.lnk"
  RMDir "$SMPROGRAMS\JyutIME"

  DeleteRegKey HKLM "${MyAppRegKey}"
  DeleteRegValue HKLM "Software\JyutIME" "InstallDir"
  DeleteRegKey /ifempty HKLM "Software\JyutIME"

  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd

; ---------- 完成页的两个勾选项 ----------
; 经 explorer.exe 启动:安装程序是管理员权限,直接启动的话设置程序会以管理员身份运行,
; 设置就存进管理员账户的注册表了。
Function OpenLanguageSettings
  Exec '"$WINDIR\explorer.exe" "ms-settings:regionlanguage"'
FunctionEnd

Function OpenConfig
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\JyutIMEConfig.exe"'
FunctionEnd
