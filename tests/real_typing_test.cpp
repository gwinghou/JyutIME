/*==============================================================================
 * tests/real_typing_test.cpp —— 真实打字测试(Mode C)
 *
 * 前提:已用管理员权限运行 install.cmd(或 regsvr32)注册好输入法。
 *
 * 测试方式与人手打字完全一致:
 *   1) 创建一个真实窗口,里面放 EDIT(记事本类)和 RICHEDIT(Word/浏览器类)控件;
 *   2) 为本线程激活 JyutIME 语言配置文件;
 *   3) 用 SendInput 把按键真正"敲"进系统输入管线;
 *   4) 读回控件文本,检查上屏结果。
 *
 * 编译(在 VS2019 开发者命令行里):
 *   cl /EHsc /utf-8 real_typing_test.cpp /Fe:real_typing_test.exe ^
 *      /link ole32.lib oleaut32.lib uuid.lib user32.lib
 *============================================================================*/

#include <windows.h>
#include <msctf.h>
#include <stdio.h>
#include <fcntl.h>
#include <io.h>

#include <string>

#include <initguid.h>
#include "../JyutIME/src/Guids.h"
#include "../JyutIME/src/Memory.h"
#include "../JyutIME/src/Settings.h"

static int g_fail = 0;

/*---------------------------------------------------------------------------
 * 测试期间吞掉"真人按键/鼠标"(只放行 SendInput 注入的键)
 * 没有管理员权限 BlockInput 会被拒绝,用低级钩子同样有效:
 * 真人按键带不了 LLKHF_INJECTED 标志,直接吞掉,防止打字干扰测试。
 *-------------------------------------------------------------------------*/
static HHOOK g_hHookKey = nullptr, g_hHookMouse = nullptr;

static LRESULT CALLBACK SwallowKeyProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION)
    {
        KBDLLHOOKSTRUCT* k = (KBDLLHOOKSTRUCT*)lParam;
        if ((k->flags & LLKHF_INJECTED) == 0)
            return 1;                       // 真人按键:吞掉
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

static LRESULT CALLBACK SwallowMouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION)
    {
        MSLLHOOKSTRUCT* m = (MSLLHOOKSTRUCT*)lParam;
        if ((m->flags & LLMHF_INJECTED) == 0)
            return 1;                       // 真人鼠标:吞掉
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

static void InstallInputShield()
{
    g_hHookKey   = SetWindowsHookExW(WH_KEYBOARD_LL, SwallowKeyProc,
                                     GetModuleHandleW(nullptr), 0);
    g_hHookMouse = SetWindowsHookExW(WH_MOUSE_LL, SwallowMouseProc,
                                     GetModuleHandleW(nullptr), 0);
}

static void RemoveInputShield()
{
    if (g_hHookKey)   { UnhookWindowsHookEx(g_hHookKey);   g_hHookKey = nullptr; }
    if (g_hHookMouse) { UnhookWindowsHookEx(g_hHookMouse); g_hHookMouse = nullptr; }
}

// 崩溃兜底:打印异常信息后直接退出,避免弹错误框挂住自动化测试
static LONG WINAPI CrashHandler(EXCEPTION_POINTERS* ep)
{
    RemoveInputShield();                 // 先放开键盘鼠标,免得用户被锁在外面
    fwprintf(stderr, L"\n!!! CRASH: code=0x%08X addr=%p\n",
             ep->ExceptionRecord->ExceptionCode,
             ep->ExceptionRecord->ExceptionAddress);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 99);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void Check(bool ok, const wchar_t* what)
{
    wprintf(L"  [%ls] %ls\n", ok ? L" OK " : L"FAIL", what);
    fflush(stdout);
    if (!ok) ++g_fail;
}

static void CheckText(const wchar_t* actual, const wchar_t* expected, const wchar_t* what)
{
    bool ok = (wcscmp(actual, expected) == 0);
    wprintf(L"  [%ls] %ls\n", ok ? L" OK " : L"FAIL", what);
    fflush(stdout);
    if (!ok)
    {
        wprintf(L"        期望: \"%ls\"\n", expected);
        wprintf(L"        实际: \"%ls\"\n", actual);
        fflush(stdout);
        ++g_fail;
    }
}

/*---------------------------------------------------------------------------
 * 泵消息一段时间(让 TSF 的异步处理、候选窗绘制等跑完)
 *-------------------------------------------------------------------------*/
static void Pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    for (;;)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (GetTickCount() >= end)
            break;
        Sleep(10);
    }
}

/*---------------------------------------------------------------------------
 * 用 SendInput 真正"敲"一个键(按下+抬起)
 *-------------------------------------------------------------------------*/
static void SendVk(WORD vk)
{
    INPUT in[2] = {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[0].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
    Sleep(30);                       // 稍放慢,模拟人手节奏
}

// 敲一串键:小写字母 -> 字母键;数字字符 -> 数字键(数字键在输入法里是"选词")
static void SendLetters(const char* s)
{
    for (; *s; ++s)
    {
        char c = *s;
        WORD vk = (c >= 'a' && c <= 'z') ? (WORD)(c - 'a' + 'A')   // 字母键
                : (c >= '0' && c <= '9') ? (WORD)c                 // 数字键
                : (WORD)(unsigned char)c;
        SendVk(vk);
    }
}

/*---------------------------------------------------------------------------
 * 在某个控件里打一段按键并检查结果
 *   pressSpace=true:打完按键后再按空格(上屏第一个候选)
 *   pressSpace=false:按键串里已含选词数字,打完即结束
 *-------------------------------------------------------------------------*/
static void TypeAndCheck(HWND hwndTarget, const char* keys, bool pressSpace,
                         const wchar_t* expected, const wchar_t* label)
{
    // 确保测试窗口在前台再打字(自动化环境里窗口切换可能慢,最多等 2 秒)
    HWND hRoot = GetAncestor(hwndTarget, GA_ROOT);
    for (int i = 0; i < 20 && GetForegroundWindow() != hRoot; ++i)
    {
        SetForegroundWindow(hRoot);
        SetFocus(hwndTarget);
        Sleep(100);
    }

    // 诊断:打字前先看前台窗口是不是我们的测试窗口
    HWND hFg = GetForegroundWindow();
    wchar_t cls[64] = {};
    GetClassNameW(hFg, cls, 63);
    wprintf(L"    (前台窗口=0x%p class=%ls 焦点=0x%p)\n",
            hFg, cls, GetFocus());

    wchar_t before[512] = {};
    GetWindowTextW(hwndTarget, before, 511);

    SetFocus(hwndTarget);
    Pump(100);

    SendLetters(keys);               // 打键
    Pump(300);

    // 打完字母后候选窗应该已经弹出(若以数字收尾则已上屏,窗口应隐藏)
    HWND hCand = FindWindowW(L"JyutIME.CandidateWindow", nullptr);
    bool candVisible = (hCand != nullptr) && IsWindowVisible(hCand);
    Check(candVisible == pressSpace,
          (std::wstring(label) + L": 候选窗" +
           (pressSpace ? L"已弹出" : L"已随上屏收起")).c_str());

    if (pressSpace)
    {
        SendVk(VK_SPACE);            // 空格上屏第一个候选
        Pump(300);
    }

    wchar_t after[512] = {};
    GetWindowTextW(hwndTarget, after, 511);

    // 期望:原文本 + 上屏词
    std::wstring want = before;
    want += expected;

    CheckText(after, want.c_str(),
              (std::wstring(label) + L": \"" +
               std::wstring(keys, keys + strlen(keys)) +
               (pressSpace ? L"+空格" : L"") + L"\" => " + expected).c_str());
}

/*==============================================================================
 * 主流程
 *============================================================================*/
int wmain()
{
    SetConsoleOutputCP(65001);
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    setvbuf(stdout, nullptr, _IONBF, 0);      // 无缓冲,崩溃前也能看到日志
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(CrashHandler);

    Memory::Clear();          // 记忆会改变候选排序,先清空保证测试确定性
    // 模糊/简繁存在注册表里(输入法每次按键现读):测试要确定结果先全部关掉,
    // 同时记下用户原来的值,测试结束再恢复,避免跑一次测试就改掉用户的设置
    const bool saveTrad = Settings::OutputTraditional();
    const bool saveKW   = Settings::FuzzyKW();
    const bool saveGW   = Settings::FuzzyGW();
    const bool saveAA   = Settings::FuzzyFinals();
    const bool saveNL   = Settings::FuzzyNL();
    const bool saveOE   = Settings::FuzzyOE();
    const bool saveNAS  = Settings::FuzzyNasal();
    Settings::SetOutputTraditional(false);
    Settings::SetFuzzyKW(false);
    Settings::SetFuzzyGW(false);
    Settings::SetFuzzyFinals(false);
    Settings::SetFuzzyNL(false);
    Settings::SetFuzzyOE(false);
    Settings::SetFuzzyNasal(false);

    wprintf(L"\n[C] 真实打字测试(SendInput -> TSF -> 上屏)\n");

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr))
    {
        wprintf(L"  CoInitializeEx 失败: 0x%08X\n", (unsigned)hr);
        return 2;
    }

    // ---- 1) 创建测试窗口:一个 EDIT + 一个 RICHEDIT ----
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"JyutIME.RealTypingTest";
    RegisterClassExW(&wc);

    HWND hwndMain = CreateWindowExW(0, L"JyutIME.RealTypingTest",
        L"JyutIME real typing test", WS_OVERLAPPEDWINDOW,
        100, 100, 640, 200, nullptr, nullptr, wc.hInstance, nullptr);

    HWND hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        10, 10, 600, 28, hwndMain, (HMENU)1, wc.hInstance, nullptr);

    HMODULE hMsftedit = LoadLibraryW(L"Msftedit.dll");   // RichEdit 4.1+
    HWND hRich = nullptr;
    if (hMsftedit != nullptr)
    {
        hRich = CreateWindowExW(WS_EX_CLIENTEDGE, L"RICHEDIT50W", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            10, 50, 600, 28, hwndMain, (HMENU)2, wc.hInstance, nullptr);
    }

    ShowWindow(hwndMain, SW_SHOW);
    SetForegroundWindow(hwndMain);
    SetFocus(hEdit);
    Pump(200);
    Check(IsWindowVisible(hwndMain), L"测试窗口已显示");

    // ---- 2) 启动 TSF,并为本线程激活 JyutIME ----
    ITfThreadMgr* pThreadMgr = nullptr;
    hr = CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ITfThreadMgr, (void**)&pThreadMgr);
    if (FAILED(hr))
    {
        wprintf(L"  创建 ITfThreadMgr 失败: 0x%08X\n", (unsigned)hr);
        return 2;
    }
    TfClientId tid = TF_CLIENTID_NULL;
    pThreadMgr->Activate(&tid);

    ITfInputProcessorProfiles* pProfiles = nullptr;
    hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ITfInputProcessorProfiles, (void**)&pProfiles);
    if (FAILED(hr))
    {
        wprintf(L"  创建 ITfInputProcessorProfiles 失败: 0x%08X\n", (unsigned)hr);
        return 2;
    }

    pProfiles->ChangeCurrentLanguage(0x0804);
    hr = pProfiles->ActivateLanguageProfile(CLSID_JyutIme, 0x0804, GUID_PROFILE_JYUTIME);
    wprintf(L"  ActivateLanguageProfile => 0x%08X\n", (unsigned)hr);
    Check(SUCCEEDED(hr), L"激活 JyutIME 语言配置文件");
    if (FAILED(hr))
    {
        wprintf(L"  (若失败:请先以管理员运行 install.cmd 注册输入法)\n");
        return 2;
    }

    // 确认前台输入法确实是 JyutIME
    ITfKeystrokeMgr* pKeyMgr = nullptr;
    if (SUCCEEDED(pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeyMgr)))
    {
        CLSID fg = {};
        pKeyMgr->GetForeground(&fg);
        Check(IsEqualCLSID(fg, CLSID_JyutIme), L"JyutIME 已是前台输入法");
        pKeyMgr->Release();
    }
    Pump(500);

    // 屏蔽真人按键/鼠标:整个测试期间只放行 SendInput 注入的键
    InstallInputShield();

    // ---- 3) 在 EDIT 控件里真实打字 ----
    wprintf(L"\n  -- EDIT 控件(记事本类) --\n");
    TypeAndCheck(hEdit, "neihou", true,  L"\x4F60\x597D", L"EDIT");
    TypeAndCheck(hEdit, "mgoi",   true,  L"\x5514\x8BE5", L"EDIT");
    TypeAndCheck(hEdit, "sikfaan", true, L"\x98DF\x996D", L"EDIT");
    TypeAndCheck(hEdit, "neihousikfaan", true, L"\x4F60\x597D\x98DF\x996D", L"EDIT");
    TypeAndCheck(hEdit, "nei1",   false, L"\x4F60",      L"EDIT");

    // ---- 4) 在 RICHEDIT 控件里真实打字 ----
    if (hRich != nullptr)
    {
        wprintf(L"\n  -- RICHEDIT 控件(Word/浏览器类) --\n");
        TypeAndCheck(hRich, "neihou", true,  L"\x4F60\x597D", L"RICHEDIT");
        TypeAndCheck(hRich, "ngo1",   false, L"\x6211",      L"RICHEDIT");
        TypeAndCheck(hRich, "keoi",   true,  L"\x4F62",      L"RICHEDIT");
    }
    else
    {
        wprintf(L"\n  (未加载 Msftedit.dll,跳过 RICHEDIT 测试)\n");
    }

    // ---- 5) 记忆:先用数字键选第 2 个"呢",再打 nei 空格,应上屏被记住的"呢" ----
    // (放在最后:记忆会改"nei"的候选顺序,不能影响前面用例的期望)
    Memory::Clear();
    TypeAndCheck(hEdit, "nei2", false, L"\x5462", L"EDIT");  // 数字键选词:不加空格
    TypeAndCheck(hEdit, "nei",  true,  L"\x5462", L"EDIT");  // 空格取第一 = 记住的"呢"

    // ---- 收尾 ----
    RemoveInputShield();
    pProfiles->Release();
    pThreadMgr->Release();
    DestroyWindow(hwndMain);
    if (hMsftedit != nullptr)
        FreeLibrary(hMsftedit);
    CoUninitialize();

    // 恢复用户原来的设置(测试开始时关掉的模糊/简繁)
    Settings::SetOutputTraditional(saveTrad);
    Settings::SetFuzzyKW(saveKW);
    Settings::SetFuzzyGW(saveGW);
    Settings::SetFuzzyFinals(saveAA);
    Settings::SetFuzzyNL(saveNL);
    Settings::SetFuzzyOE(saveOE);
    Settings::SetFuzzyNasal(saveNAS);

    wprintf(L"\n%s (失败 %d 项)\n", g_fail == 0 ? L"全部通过" : L"存在失败", g_fail);
    return g_fail == 0 ? 0 : 1;
}
