; JyutIME 实用粤拼输入法的 Inno Setup 安装脚本
; 用法:用 "Inno Setup Compiler" 打开本文件,Build -> Compile
; 前提:已编译好 Release|x64 和 Release|Win32

#define MyAppName "JyutIME"
#define MyAppVersion "1.0.0"

[Setup]
; 唯一标识,升级安装靠它认出"已装过",发布后不要改
AppId=JyutIME_Jyutping
AppName={#MyAppName} 实用粤拼输入法
AppVersion={#MyAppVersion}
AppPublisher=JyutIME
VersionInfoVersion={#MyAppVersion}.0

; 固定安装目录:注册表里记的是 DLL 的绝对路径,不能让用户改
DefaultDirName={autopf}\JyutIME
DisableDirPage=yes
DefaultGroupName=JyutIME
DisableProgramGroupPage=yes

; 注册输入法要写 HKLM,必须管理员权限
PrivilegesRequired=admin
; 只支持 64 位 Windows 10/11
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

; 升级时资源管理器占着旧 DLL,关不掉,只能强制关闭(见下方 ApplicationsFound 的提示)
CloseApplications=force

Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern dynamic
OutputDir=Output
OutputBaseFilename=JyutIME-Setup-{#MyAppVersion}
SetupIconFile=..\JyutIME\res\JyutIME.ico
UninstallDisplayIcon={app}\JyutIMEConfig.exe

[Languages]
Name: "zh"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[Files]
; 64 位输入法。regserver:安装结束时用 64 位 regsvr32 注册,卸载时自动反注册。
; uninsrestartdelete:卸载时文件还被占用,就等下次重启再删。
; ignoreversion:DLL 的版本号固定是 1.0.0.0,不强制覆盖的话升级时不会替换。
Source: "..\x64\Release\JyutIME.dll"; DestDir: "{app}"; Flags: ignoreversion regserver uninsrestartdelete 64bit
; 设置程序必须和 64 位 DLL 同目录(托盘右键"打开设置"按 DLL 所在目录找它)
Source: "..\x64\Release\JyutIMEConfig.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
; 32 位输入法,给 32 位程序用;32bit 让它用 SysWOW64 里的 regsvr32 注册
Source: "..\Release\JyutIME.dll"; DestDir: "{app}\x86"; Flags: ignoreversion regserver uninsrestartdelete 32bit
; 32 位目录也放一份设置程序,否则在 32 位程序里右键"打开设置"没反应
Source: "..\x64\Release\JyutIMEConfig.exe"; DestDir: "{app}\x86"; Flags: ignoreversion uninsrestartdelete

[Icons]
Name: "{group}\JyutIME 设置"; Filename: "{app}\JyutIMEConfig.exe"

[Run]
; 完成页的两个勾选项。第一项默认勾选,直接打开要添加键盘的那一页。
Filename: "{win}\explorer.exe"; Parameters: "ms-settings:regionlanguage"; Description: "打开“语言和区域”设置,添加 JyutIME 键盘"; Flags: postinstall nowait skipifsilent
Filename: "{app}\JyutIMEConfig.exe"; Description: "打开 JyutIME 设置"; Flags: postinstall nowait skipifsilent unchecked

[Messages]
FinishedLabel=安装完成。还差一步才能打字:在“语言和区域”设置里打开“中文(简体,中国)”的语言选项,添加键盘“JyutIME 实用粤拼输入法”。
ApplicationsFound=以下程序正在使用 JyutIME,升级前必须关闭它们。%n%n它们会被强制关闭,未保存的内容会丢失。请先保存手头的工作,再决定是否继续。
ApplicationsFound2=以下程序正在使用 JyutIME,升级前必须关闭它们。%n%n它们会被强制关闭,未保存的内容会丢失。请先保存手头的工作,再决定是否继续。