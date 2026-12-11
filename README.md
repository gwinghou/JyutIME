# JyutIME —— 粤拼输入法

一个用 **C++ / Windows TSF(文本服务框架)** 编写的粤语拼音输入法,
使用香港语言学学会(LSHK)**粤拼(Jyutping)**方案,词典为
`jyutping.dict.yaml`(约 18 万词条)。

目标是"代码简单、能打字就可以":全部代码约 2000 行,无第三方依赖,
用 **Visual Studio 2019** 打开 `JyutIME.sln` 即可编译。

---

## 1. 功能特性

- 真正的 Windows 系统输入法(TSF):注册进语言栏,任何程序都能用
  (记事本、Office、浏览器、聊天软件……已实测 EDIT/RICHEDIT 两类控件);
- 打粤拼出汉字:`neihou` + 空格 → `你好`;
- **词语后面还有单字**:打 `neihou` 时,候选先出"你好"等词,后面还跟着
  "你/呢/尼/泥"这些单字;选中单字只上屏那个字,剩下的字母(`hou`)留在
  组合串里接着打(选"你"再选"好",不用退格重来);
- **智能长句**:整句拼音自动切成词典里的词拼句——打 `neihousikfaan` + 空格
  → `你好食饭`(自动切成"你好"+"食饭",空格一下整句上屏;
  最后一个词没打完也能先猜出来);
- **记忆功能**:自动调频(常选的词自动排第一)+ 用户造词(3 秒内连续上屏的
  词自动学成新词——逐字上屏"范小勤"后,打整句拼音就能直接出);
  数据存注册表 HKCU\Software\JyutIME\WordMemory,多个程序之间自动同步;
- 状态栏**中/英切换图标**:显示"中"或"英",单击左键切换中英文输入
  (和微软拼音的"中/拼"图标同一套 TSF 语言栏机制);
  **右键弹出小菜单**:简/繁体切换、打开设置;
- 候选窗跟随文字插入点,支持数字选词、翻页、鼠标点击;
- 常用字优先排序(打 `nei` 第一个就是「你」,打 `ge` 第一个就是「嘅」);
- 单击 `Shift` 切换中/英(带「中/英」小提示);
- 64 位与 32 位程序都支持(两个 DLL 分别注册);
- 词典内嵌在 DLL 里,单文件部署,首次使用后台预加载,打字不卡顿。

## 2. 项目结构

```
JyutIME.sln                 VS2019 解决方案(打开这个,含下面两个工程)
install.cmd                 安装脚本(需管理员)
uninstall.cmd               卸载脚本(需管理员)
打包安装包.cmd               一键收集部署文件到 JyutIME-Setup\
安装教程.md                 新电脑安装教程(给最终用户的文档)
结束JyutIME进程.bat          结束占用 JyutIME.dll 的进程(重新编译前用)
scripts\kill-ime-processes.ps1  上面脚本的实际实现
opencc/                     OpenCC 繁->简词表(转换数据源,编译时内嵌)
  TSPhrases.txt             词组级转换表(藉口->借口、慰藉->慰藉…)
  TSCharacters.txt          单字转换表(後->后、鍾->钟…)
  *.ocd2 / *.json           OpenCC 原始数据(备查)
JyutIME/                    输入法工程(生成 JyutIME.dll)
  JyutIME.vcxproj           工程文件(Release/Debug × x64/Win32)
  JyutIME.def               DLL 导出(COM 标准 4 个函数)
  JyutIME.rc                资源脚本(内嵌词典 + OpenCC 词表 + 版本信息)
  jyutping.dict.yaml        粤拼词典(Rime 格式,内嵌进 DLL)
  src/
    Guids.h                 项目用到的 GUID
    Globals.h/.cpp          全局变量、GUID 定义
    Settings.h/.cpp         设置读写(注册表,与设置程序共用)
    OpenCc.h/.cpp           OpenCC 词表加载与繁->简转换(最长匹配)
    Dictionary.h/.cpp       词典引擎:加载词库、查词、候选排序
    CandidateWindow.h/.cpp  候选窗(纯 Win32 绘制,不抢焦点)
    LangBarButton.h/.cpp    语言栏(状态栏)中/英切换按钮
    TextService.h/.cpp      TSF 文本服务:按键、组合串、上屏(核心)
    DisplayAttribute.h/.cpp 组合串显示属性(下划线)
    Register.cpp            DLL 入口、COM 类工厂、注册/反注册
JyutIMEConfig/              设置程序工程(生成 JyutIMEConfig.exe)
  Config.cpp                设置界面(左侧分类侧边栏:常用 / 外观)
tests/
    dict_test.cpp           词典引擎测试(排序/性能)
    tip_smoke_test.cpp      输入法链路测试(直接驱动按键上屏)
    real_typing_test.cpp    真实打字测试(SendInput 实际敲键盘)
    build_and_run.cmd       一键编译并运行全部测试
```

## 3. 编译(Visual Studio 2019)

1. 双击打开 `JyutIME.sln`;
2. 工具栏选 `Release` 和 `x64` → 生成 → 生成解决方案
   (输出 `x64\Release\JyutIME.dll`,给 64 位程序用);
3. 再选平台 `Win32` → 生成
   (输出 `Release\JyutIME.dll`,给 32 位程序用)。

> 也可以用命令行(在 "x64 Native Tools Command Prompt for VS 2019" 里):
> `msbuild JyutIME.sln /p:Configuration=Release /p:Platform=x64`

## 4. 安装

> 📦 **装到新电脑?** 直接看 **[安装教程.md](安装教程.md)**——
> 在开发机运行 `打包安装包.cmd` 会把所需文件收集到 `JyutIME-Setup\`,
> 把该文件夹拷到新电脑按教程操作即可(无需编译、无需任何运行库)。

1. **先编译**好 x64 与 Win32 两个 DLL(见上);
2. **右键 `install.cmd` → 以管理员身份运行**
   (Windows 的输入法属于系统级组件,注册必须管理员权限,
   所有输入法包括 TypeDuck、小小狼毫的安装器都需要);
3. 把输入法加进系统:打开
   `设置 → 时间和语言 → 语言和区域 → 中文(简体,中国) → 语言选项 → 添加键盘`,
   选择 **"JyutIME 粤拼输入法"**(输入法只注册在中文(简体,中国)这一种语言下);
4. 按 `Win + 空格` 切换到 JyutIME,开始打字。

> 手动安装(等价于 install.cmd):
> ```
> C:\Windows\System32\regsvr32.exe  x64\Release\JyutIME.dll   (64 位)
> C:\Windows\SysWOW64\regsvr32.exe  Release\JyutIME.dll       (32 位)
> ```

卸载:右键 `uninstall.cmd` → 以管理员身份运行。

## 5. 使用(按键一览)

| 按键 | 作用 |
|------|------|
| `a` – `z` | 输入粤拼字母(如 `neihou`) |
| `'` 撇号 | 可选的音节分隔符(`nei'hou`,不影响匹配) |
| `空格` | 上屏高亮候选(默认第一个) |
| `1` – `9` | 上屏当前页第 n 个候选 |
| `Tab` / `↓` | 下一个候选 |
| `↑` | 上一个候选 |
| `PageDown` / `→` | 下一页 |
| `PageUp` / `←` | 上一页 |
| `回车` | 原样上屏字母(想输入英文时用) |
| `退格` | 删除一个字母(删完自动取消) |
| `Esc` | 取消本次输入 |
| 单击 `Shift` | 中/英模式切换(右下角有「中/英」提示) |
| 单击状态栏图标 | 中/英模式切换(图标显示「中」/「英」) |
| 右键状态栏图标 | 弹出菜单:简/繁体切换、打开设置 |
| `Ctrl/Alt` + 字母 | 快捷键放行给程序(自动取消输入) |
| 鼠标点击候选 | 上屏该候选 |

**输入示例**(数字键用来选词):

| 想打 | 按键 | 结果 |
|------|------|------|
| 你好 | `neihou` + 空格 | 你好 |
| 唔该 | `mgoi` + 空格 | 唔该 |
| 食饭 | `sikfaan` + 空格 | 食饭 |
| 佢 | `keoi` + 空格 | 佢 |
| 你 | `nei` + `1` | 你(第 1 候选) |

## 6. 设置(JyutIMEConfig.exe)

运行 `x64\Release\JyutIMEConfig.exe`,左侧分类侧边栏切换选项页:

**常用** —— 上屏字体(简体/繁体)、模糊拼音:

![设置界面-常用](docs/settings-ui.png)

**外观** —— 每页显示候选个数、候选窗字体大小:

![设置界面-外观](docs/settings-ui-appearance.png)

- **每页显示候选个数(1~9,默认 9)** —— 数字键 1-9 选第几个候选,
  所以一页最多 9 个;改成小一点可以让候选窗更紧凑;
- **上屏字体(简体/繁体)** —— 上屏用简体(默认,如"唔该/钟意/后面")
  还是词典原样的繁体(如"唔該/鍾意/後面");
- **候选窗字体大小(12~64,默认 20)** —— 候选窗和"中/英"提示的字号;
- **模糊拼音** —— 六项可独立勾选,适合懒音、不习惯带 w/长音的打法:
  - `k/kw`:打 `kan` 也能出"群(kwan)";
  - `g/gw`:打 `gong` 也能出"廣(gwong)";
  - `a/aa 韵腹系列`:a/aa、ai/aai、au/aau、ak/aak、ang/aang 等全部合并,
    打 `dan` 也能出"單(daan)"、`bak` 也能出"白(baak)";
  - `n/l 声母`:n 与 l 不分,打 `lei` 也能出"你(nei)"、`lou` 也能出"腦(nou)";
  - `oe/eo 韵腹系列`:oe 与 eo 系互通(oe/oei/oen/oet/oeng/oek 全覆盖),
    打 `heo` 也能出"靴(hoe)"、`loei` 也能出"雷(leoi)"、`jeok` 也能出"約(joek)";
  - `ng/m 鼻音韵母`:单独成音节的鼻音不分,打 `ng` 也能出"唔(m)"、
    `m` 也能出"五(ng)"、`nggoi` 也能出"唔該(mgoi)";
    只合并单独韵母,韵尾(saam/hoeng)和声母(我 ngo)不受影响。

底部按钮:**应用**(保存不退出)、**确定**(保存退出)、**取消**(不保存)。
设置存进注册表 `HKCU\Software\JyutIME`,输入法每次打字时读取,
**改完立即生效**,不用重启任何程序。
(设置程序 `JyutIMEConfig` 和输入法在同一个解决方案里,一起生成即可。)

## 7. 词典

- 文件:`JyutIME\jyutping.dict.yaml`(Rime 格式,UTF-8);
- 每行三列(制表符分隔):`词条 <TAB> 粤拼 <TAB> 百分数`;
  **第三列百分数没有意义,程序直接忽略**;
- 粤拼音节之间用空格:`你好 <TAB> nei hou`;
- 程序把音节连写后匹配,所以 `neihou`、`nei hou`、`nei'hou` 都能命中;
- 换词典:替换该文件后重新生成解决方案(词典会重新内嵌进 DLL),
  再重新运行 `install.cmd` 即可。

**上屏简体/繁体**:词典本身是繁体(香港粤语词库),加载时用 **OpenCC 词表**
(数据在 `opencc\` 文件夹:TSPhrases.txt + TSCharacters.txt,编译时内嵌进 DLL)
做最长匹配转换,结果与 OpenCC 引擎一致;"著作/土著"保留"著"而"着衫/着数"
写作"着","慰藉/狼藉"保留"藉"而"藉口/凭借"写作"借","文徵明/变徵"保留
"徵"而"特征/象征"写作"征",等等。少量粤语口语词(着衫/着数/借以…)由
`src/Dictionary.cpp` 里的小修正表补上。想上屏繁体?在"JyutIME 设置"里
切换"上屏字体"即可,无需重装。

**候选排序**:词典本身按"拼音字母序 + 码位"排,生僻字会排在常用字前面
(例如 `nei` 的头几个字是 㛅 㛋 㞾 这类生僻字)。本程序用
"词组区字频 + 粤语口语常用字表"计算每个词条的常用度,常用字排前
(`nei` → 你,`hou` → 好,`ge` → 嘅,`keoi` → 佢,`m` → 唔)。
算法在 `src/Dictionary.cpp`,常用字表在文件开头的 `kCommonChars`。

## 8. 测试

在 `tests\build_and_run.cmd` 双击或在命令行运行(自动找 VS2019 编译环境):

| 测试 | 内容 |
|------|------|
| `dict_test` | 词典加载 18 万词条、候选排序断言(你/好/我/嘅/佢…应排第 1)、**繁->简转换断言**(著作/着衫/特征/文徵明/借口/狼藉/后面/什么)、**简/繁双模式**、查词性能 |
| `tip_smoke_test` | 直接加载 DLL 驱动输入法:`neihou`+空格→你好、数字选词、Esc/退格、中英切换、注册与 TSF 发现 |
| `real_typing_test` | **真实打字**:SendInput 模拟键盘敲进 EDIT/RICHEDIT 控件,读回上屏文字逐条核对(测试期间用低级键鼠钩子屏蔽真人按键,防止互相干扰) |

三个测试在本机全部通过(见下文"验证记录")。

## 9. 实现原理(给想改代码的人)

Windows 的输入法叫 **TSF 文本服务(Text Services Framework)**:
系统加载本 DLL → `DllGetClassObject` 创建 `CTextService` → 调 `ActivateEx`。
之后:

1. `ITfKeyEventSink::OnTestKeyDown/OnKeyDown` 收按键,
   `TextService.cpp` 里的 `ProcessKey()` 决定吃不吃这个键、更新内存状态
   (`m_input` 粤拼字母、`m_cands` 候选列表);
2. 状态变化通过**编辑会话**(`ITfEditSession`,由 `RequestFlush` 发起)写入文档:
   `EnsureComposition` 开一个"组合串"(带下划线那段),`SetText` 更新它,
   程序便像普通输入法那样显示正在输入的字母;
3. `CandidateWindow` 在文字插入点旁显示候选(`ITfContextView::GetTextExt`
   拿插入点位置,拿不到就用系统光标/鼠标位置兜底);
4. 上屏:把组合串文本替换成选中的词,`EndComposition` 结束组合 → 文字定稿。

注册相关(`Register.cpp`)写两类注册表:
COM 类(`...\Classes\CLSID\{96441B17-...}`,按位数分视图)与
TSF 输入法(`...\Microsoft\CTF\TIP\{96441B17-...}\LanguageProfile\...`,
含"键盘类"Category 注册)。**TSF 只认 HKLM 机器级注册**,所以安装要管理员。

## 10. 验证记录(本机 Windows 10/11 实测)

- VS2019 编译:Debug/Release × x64/Win32 共 4 个配置全部通过;
- 词典测试:179,672 条词条加载约 0.6 秒,查词约 0.14 ms/次,
  `nei→你`、`ge→嘅`、`keoi→佢`、`m→唔`、`mgoi→唔该` 等排序断言全部通过;
- 繁->简转换:OpenCC 词表 + 按词义修正全部断言通过
  (`著作`保留著、`着衫`作着、`特征`、`文徵明`保留徵、`借口`、
  `狼藉`保留藉、`后面`、`什么`、`钟意`、`开发`);
- 简/繁设置:繁体模式上屏"唔該/著衫/特徵"、切回简体"唔该",即时生效;
- 模糊拼音:开/关、正反向(gong↔广、kan↔群、dan↔单、bak↔白)断言全过;
  k/kw 与 g/gw 拆开后互不串扰;鼻音 ng/m:ng↔唔、m↔五、nggoi↔唔該,
  声母 ngo/韵尾 hoeng 不受影响,全过;
- 长句:neihousikfaan→你好食饭、末词没打完也先拼好(neihousik→你好食)、
  繁体模式拼繁体,链路与真实打字实测通过;
- 记忆:选过的词下次排第一(词典层/链路层/真实打字三层验证)、
  用户造词能补出词库里没有的词、清空后恢复原排序,全过
  (注意:运行测试会清空学习数据);
- 单字候选:neihou 的候选后面能出"你"(第7)/"泥"(第11);选单字只上屏
  该字、剩下的 hou 继续留在组合串里,链路实测通过;
- 字体大小:设置 28 后候选窗字体实测生效(测试用 WM_GETFONT 核对);
- 光标跟随:输入中/上屏后光标都停在文本末尾(修复了光标一直停在字左边、
  没法正常打字的问题);
- 状态栏按钮:图标可获取、单击切英文(字母放行)、再单击切回中文,全过;
  任务栏实测显示(注意:按钮必须用系统专用的 GUID_LBI_INPUTMODE 注册,
  否则 Windows 不会把它显示到任务栏的"中/英"指示区);
- 右键菜单:简/繁体切换命令生效、再次切换恢复,全过;
- 链路测试:组合串、候选、数字选词、Esc 取消、退格、回车原样上屏、
  Shift 中/英切换、每页候选个数设置(改 2 个后数字 3 失效、数字 2 选第 2 候选)
  全部通过;
- 真实打字:SendInput 实际敲键盘,EDIT 与 RICHEDIT 两类控件里
  `neihou→你好`、`mgoi→唔该`、`sikfaan→食饭`、`nei1→你`、
  `ngo1→我`、`keoi→佢` 全部通过;
- 设置界面:JyutIMEConfig 窗口渲染与保存/即时生效均已验证;
- 注册:管理员 `install.cmd` 后 TSF 成功发现
  "JyutIME 粤拼输入法"(注册在中文(简体,中国)0x0804 下),
  64/32 位 COM 注册各归其位。

## 11. 常见问题

**输入法列表里找不到 JyutIME?**
确认用管理员运行过 `install.cmd`;若还不行,注销再登录一次;
并确认系统语言里有"中文(简体,中国)"(输入法注册在这一语言下)。

**打字出来是字母不是汉字?**
当前是英文模式:单击一下 `Shift` 切到「中」;或检查语言栏是否已切换到 JyutIME
(`Win + 空格`)。

**32 位老程序用不了?**
需要编译 Win32 平台的 `Release\JyutIME.dll`,再运行一次 `install.cmd`。

**重新编译时提示"无法打开 JyutIME.dll"?**
输入法正在使用中(被正在运行的程序加载,这是 Windows 对使用中文件的保护)。
运行 **`结束JyutIME进程.bat`** 即可:它会找出所有加载了 JyutIME.dll 的进程
并一律结束(资源管理器结束后自动重启),之后重新生成/替换 DLL 即可。
不区分进程——正在打字的程序、DeepSeek Harness 等都会被结束,未保存的内容
会丢失;加 `-List` 参数可以先只看不结束。

**想改候选排序?**
`src\Dictionary.cpp` 里 `kCommonChars`(粤语常用字表,越靠前越靠前)
与 `Build()` 里的常用度算法。

**词典里有词打不出来?**
词典匹配是"整词拼音连写"匹配:词典里没有的词组请分词上屏
(例如打 `sik` 上屏「食」、再打 `faan` 上屏「飯」)。
