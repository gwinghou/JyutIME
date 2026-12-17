/*==============================================================================
 * JyutIMEConfig/Config.cpp —— JyutIME 设置界面
 *
 * 布局(参考"其他输入法"的设置窗口):
 *   左侧是分类侧边栏("常用" / "外观" / "关于"),点哪个分类,右侧就显示哪页:
 *     常用 —— 上屏字体(简体/繁体)、模糊拼音;
 *     外观 —— 每页显示候选个数、候选窗字体大小、候选排列、候选词显示完整拼音;
 *     关于 —— 一个只读文本框,显示输入法简介。
 *   底部三个按钮:应用(保存不退出)、确定(保存并退出)、取消(不保存)。
 *
 * 为什么界面在代码里画、不用 .rc 对话框?
 *   —— 中文字符串可以和其它源码一样用 UTF-8 保存,不会碰上
 *      rc.exe 的代码页乱码问题,整个文件就是全部界面代码,好读好改。
 *   翻页就是把两组控件 ShowWindow 显示/隐藏,没有魔法。
 *
 * 设置写进注册表 HKCU\Software\JyutIME;输入法 DLL 每次打字时都会读,
 * 所以这里改完立即生效,不需要重启任何程序。
 *============================================================================*/

#include <windows.h>

#include "Settings.h"      // 与输入法共用:注册表读写只写一处

// 图标资源(和 JyutIMEConfig.rc 里的定义一致,同时也是 exe 的文件图标)
#define IDI_APP 101

/*---------------------------------------------------------------------------
 * 控件 ID
 *-------------------------------------------------------------------------*/
// 侧边栏分类
#define IDC_SIDEBAR   1001  // 分类列表(常用 / 外观)

// "常用"页
#define IDC_SIMP      1002  // 上屏字体:简体(单选)
#define IDC_TRAD      1003  // 上屏字体:繁体(单选)
#define IDC_FUZZY_KW  1004  // 模糊拼音:k/kw、g/gw(复选)
#define IDC_FUZZY_AA  1005  // 模糊拼音:a/aa 韵腹系列(复选)
#define IDC_LBL_SIMP  1006  // 标签"上屏字体:"
#define IDC_LBL_FUZZY 1007  // 标签"模糊拼音:"
#define IDC_FUZZY_NL  1015  // 模糊拼音:n/l 声母(复选;编号留到最后,避免和外观页撞号)
#define IDC_FUZZY_OE  1016  // 模糊拼音:oe/eo 韵腹系列(复选)
#define IDC_FUZZY_GW  1017  // 模糊拼音:g/gw 声母(复选)
#define IDC_FUZZY_NAS 1018  // 模糊拼音:ng/m 鼻音韵母(复选)
#define IDC_LBL_WIDTH 1023  // 标签"全角/半角:"
#define IDC_HALFW     1024  // 全角/半角:半角(单选)
#define IDC_FULLW     1025  // 全角/半角:全角(单选)

// "外观"页
#define IDC_COUNT     1008  // 每页候选个数下拉框
#define IDC_FONTSIZE  1009  // 字体大小下拉框
#define IDC_LBL_COUNT 1010  // 标签"每页显示候选个数…"
#define IDC_LBL_FONT  1011  // 标签"候选窗字体大小:"
#define IDC_LBL_LAYOUT 1020 // 标签"候选排列:"
#define IDC_LANDSCAPE 1021  // 候选排列:横排(单选)
#define IDC_VERTICAL  1022  // 候选排列:竖排(单选)
#define IDC_SHOWPINYIN 1026 // 候选词后面显示完整拼音(复选)

// "关于"页
#define IDC_ABOUT     1019  // 只读多行文本框(显示简介)

// 底部按钮
#define IDC_APPLY     1012  // 应用(保存不退出)
#define IDC_OK        1013  // 确定(保存并退出)
#define IDC_CANCEL    1014  // 取消(不保存)

#define WND_W   600        // 窗口宽(像素)
#define WND_H   360        // 窗口高(像素)
#define SIDE_W  150        // 侧边栏宽(像素)

// 字体大小下拉框里的可选值(像素)
static const int kFontSizes[] = { 12, 14, 16, 18, 20, 22, 24, 28, 32,
                                  36, 40, 44, 48, 56, 64 };

// 侧边栏分类名("常用"/"外观")用的大号字体,WM_DESTROY 时释放
static HFONT s_sideFont = nullptr;

// 侧边栏行高(像素),配合大号字体留点呼吸空间
#define SIDE_ROW_HEIGHT 34

/*---------------------------------------------------------------------------
 * 分类页:每个分类对应的控件 ID 列表(翻页时按表显示/隐藏)
 *-------------------------------------------------------------------------*/
enum { PAGE_COMMON = 0, PAGE_APPEARANCE = 1, PAGE_ABOUT = 2, PAGE_COUNT = 3 };

static const int kPageCommon[] = {       // 常用:上屏字体 + 全角半角 + 模糊拼音
    IDC_LBL_SIMP, IDC_SIMP, IDC_TRAD, IDC_LBL_WIDTH, IDC_HALFW, IDC_FULLW,
    IDC_LBL_FUZZY,
    IDC_FUZZY_KW, IDC_FUZZY_GW, IDC_FUZZY_AA,
    IDC_FUZZY_NL, IDC_FUZZY_OE, IDC_FUZZY_NAS
};
static const int kPageAppearance[] = {   // 外观:候选个数 + 字体大小 + 排列 + 拼音显示
    IDC_LBL_COUNT, IDC_COUNT, IDC_LBL_FONT, IDC_FONTSIZE,
    IDC_LBL_LAYOUT, IDC_LANDSCAPE, IDC_VERTICAL, IDC_SHOWPINYIN
};
static const int kPageAbout[] = {        // 关于:一个文本框
    IDC_ABOUT
};

/*---------------------------------------------------------------------------
 * 给子控件设置字体(不设的话中文会用很丑的点阵字体显示)
 *-------------------------------------------------------------------------*/
static void SetDefaultFont(HWND hwnd)
{
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    for (HWND child = GetWindow(hwnd, GW_CHILD);
         child != nullptr;
         child = GetWindow(child, GW_HWNDNEXT))
    {
        SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
    }
}

/*---------------------------------------------------------------------------
 * 翻页:只显示当前分类的控件,隐藏其它分类的
 *-------------------------------------------------------------------------*/
static void ShowPage(HWND hwnd, int page)
{
    for (int id : kPageCommon)
        ShowWindow(GetDlgItem(hwnd, id), (page == PAGE_COMMON) ? SW_SHOW : SW_HIDE);
    for (int id : kPageAppearance)
        ShowWindow(GetDlgItem(hwnd, id), (page == PAGE_APPEARANCE) ? SW_SHOW : SW_HIDE);
    for (int id : kPageAbout)
        ShowWindow(GetDlgItem(hwnd, id), (page == PAGE_ABOUT) ? SW_SHOW : SW_HIDE);
}

/*---------------------------------------------------------------------------
 * 保存全部设置(不管当前显示的是哪一页,两页的控件状态都直接读出来)
 *-------------------------------------------------------------------------*/
static void SaveAll(HWND hwnd)
{
    // 每页候选个数
    HWND hCombo = GetDlgItem(hwnd, IDC_COUNT);
    int sel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
    if (sel >= 0)
        Settings::SetCandidatesPerPage(sel + 1);   // 第 0 项 = 1 个

    // 上屏字体:简体 / 繁体
    Settings::SetOutputTraditional(
        IsDlgButtonChecked(hwnd, IDC_TRAD) == BST_CHECKED);

    // 候选窗字体大小(下拉框选项带的数值)
    HWND hFont = GetDlgItem(hwnd, IDC_FONTSIZE);
    int fontSel = (int)SendMessageW(hFont, CB_GETCURSEL, 0, 0);
    if (fontSel >= 0)
        Settings::SetFontSize(
            (int)SendMessageW(hFont, CB_GETITEMDATA, (WPARAM)fontSel, 0));

    // 全角/半角
    Settings::SetFullWidth(
        IsDlgButtonChecked(hwnd, IDC_FULLW) == BST_CHECKED);

    // 候选窗排列:横排 / 竖排
    Settings::SetCandidateVertical(
        IsDlgButtonChecked(hwnd, IDC_VERTICAL) == BST_CHECKED);

    // 候选词后面是否显示完整拼音
    Settings::SetShowPinyin(
        IsDlgButtonChecked(hwnd, IDC_SHOWPINYIN) == BST_CHECKED);

    // 模糊拼音
    Settings::SetFuzzyKW(
        IsDlgButtonChecked(hwnd, IDC_FUZZY_KW) == BST_CHECKED);
    Settings::SetFuzzyGW(
        IsDlgButtonChecked(hwnd, IDC_FUZZY_GW) == BST_CHECKED);
    Settings::SetFuzzyFinals(
        IsDlgButtonChecked(hwnd, IDC_FUZZY_AA) == BST_CHECKED);
    Settings::SetFuzzyNL(
        IsDlgButtonChecked(hwnd, IDC_FUZZY_NL) == BST_CHECKED);
    Settings::SetFuzzyOE(
        IsDlgButtonChecked(hwnd, IDC_FUZZY_OE) == BST_CHECKED);
    Settings::SetFuzzyNasal(
        IsDlgButtonChecked(hwnd, IDC_FUZZY_NAS) == BST_CHECKED);
}

/*---------------------------------------------------------------------------
 * 窗口过程:创建控件、翻页、处理按钮
 *-------------------------------------------------------------------------*/
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        // ================= 左侧:分类侧边栏 =================
        HWND hSide = CreateWindowW(L"LISTBOX", nullptr,
                      WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                      LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                      0, 0, SIDE_W, WND_H - 90,
                      hwnd, (HMENU)IDC_SIDEBAR, nullptr, nullptr);
        SendMessageW(hSide, LB_ADDSTRING, 0, (LPARAM)L"常用");
        SendMessageW(hSide, LB_ADDSTRING, 0, (LPARAM)L"外观");
        SendMessageW(hSide, LB_ADDSTRING, 0, (LPARAM)L"关于");
        SendMessageW(hSide, LB_SETCURSEL, (WPARAM)PAGE_COMMON, 0); // 默认选"常用"

        // ================= 右侧:第 1 页"常用" =================
        // 上屏字体:简体 / 繁体
        CreateWindowW(L"STATIC", L"上屏字体:",
                      WS_CHILD | WS_VISIBLE,
                      175, 35, 110, 20,
                      hwnd, (HMENU)IDC_LBL_SIMP, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"简体",
                      WS_CHILD | WS_VISIBLE | WS_GROUP | BS_AUTORADIOBUTTON,
                      295, 32, 90, 24,
                      hwnd, (HMENU)IDC_SIMP, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"繁体",
                      WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                      405, 32, 90, 24,
                      hwnd, (HMENU)IDC_TRAD, nullptr, nullptr);
        CheckRadioButton(hwnd, IDC_SIMP, IDC_TRAD,
                         Settings::OutputTraditional() ? IDC_TRAD : IDC_SIMP);

        // 全角/半角:全角时字母/数字/空格上屏为全角(ａ/１/全角空格)
        CreateWindowW(L"STATIC", L"全角/半角:",
                      WS_CHILD | WS_VISIBLE,
                      175, 65, 110, 20,
                      hwnd, (HMENU)IDC_LBL_WIDTH, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"半角",
                      WS_CHILD | WS_VISIBLE | WS_GROUP | BS_AUTORADIOBUTTON,
                      295, 62, 90, 24,
                      hwnd, (HMENU)IDC_HALFW, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"全角",
                      WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                      405, 62, 90, 24,
                      hwnd, (HMENU)IDC_FULLW, nullptr, nullptr);
        CheckRadioButton(hwnd, IDC_HALFW, IDC_FULLW,
                         Settings::FullWidth() ? IDC_FULLW : IDC_HALFW);

        // 模糊拼音:六个可独立勾选的复选框(两列三行)
        CreateWindowW(L"STATIC", L"模糊拼音:",
                      WS_CHILD | WS_VISIBLE,
                      175, 95, 110, 20,
                      hwnd, (HMENU)IDC_LBL_FUZZY, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"k/kw",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                      295, 92, 130, 24,
                      hwnd, (HMENU)IDC_FUZZY_KW, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"g/gw",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                      435, 92, 130, 24,
                      hwnd, (HMENU)IDC_FUZZY_GW, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"a/aa 韵腹系列",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                      295, 122, 135, 24,
                      hwnd, (HMENU)IDC_FUZZY_AA, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"n/l 声母",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                      435, 122, 130, 24,
                      hwnd, (HMENU)IDC_FUZZY_NL, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"oe/eo 韵腹系列",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                      295, 152, 135, 24,
                      hwnd, (HMENU)IDC_FUZZY_OE, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"ng/m 鼻音韵母",
                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                      435, 152, 135, 24,
                      hwnd, (HMENU)IDC_FUZZY_NAS, nullptr, nullptr);
        CheckDlgButton(hwnd, IDC_FUZZY_KW,
                       Settings::FuzzyKW() ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_FUZZY_GW,
                       Settings::FuzzyGW() ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_FUZZY_AA,
                       Settings::FuzzyFinals() ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_FUZZY_NL,
                       Settings::FuzzyNL() ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_FUZZY_OE,
                       Settings::FuzzyOE() ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_FUZZY_NAS,
                       Settings::FuzzyNasal() ? BST_CHECKED : BST_UNCHECKED);

        // ================= 右侧:第 2 页"外观"(先创建好,翻页时才显示) =================
        // 每页显示候选个数
        CreateWindowW(L"STATIC", L"每页显示候选个数(数字键 1-9 选词):",
                      WS_CHILD,
                      175, 35, 320, 20,
                      hwnd, (HMENU)IDC_LBL_COUNT, nullptr, nullptr);

        HWND hCombo = CreateWindowW(L"COMBOBOX", nullptr,
                      WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
                      175, 62, 90, 200,
                      hwnd, (HMENU)IDC_COUNT, nullptr, nullptr);
        for (int i = 1; i <= 9; ++i)
        {
            wchar_t buf[4];
            wsprintfW(buf, L"%d", i);
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)buf);
        }
        // 第 0 项 = 1 个,当前设置 9 个就选第 8 项
        SendMessageW(hCombo, CB_SETCURSEL, (WPARAM)(Settings::CandidatesPerPage() - 1), 0);

        // 候选窗字体大小
        CreateWindowW(L"STATIC", L"候选窗字体大小:",
                      WS_CHILD,
                      175, 115, 150, 20,
                      hwnd, (HMENU)IDC_LBL_FONT, nullptr, nullptr);

        HWND hFont = CreateWindowW(L"COMBOBOX", nullptr,
                      WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
                      175, 142, 90, 200,
                      hwnd, (HMENU)IDC_FONTSIZE, nullptr, nullptr);
        int fontSel = 0;
        for (int i = 0; i < (int)(sizeof(kFontSizes) / sizeof(kFontSizes[0])); ++i)
        {
            wchar_t buf[8];
            wsprintfW(buf, L"%d", kFontSizes[i]);
            int index = (int)SendMessageW(hFont, CB_ADDSTRING, 0, (LPARAM)buf);
            SendMessageW(hFont, CB_SETITEMDATA, (WPARAM)index, (LPARAM)kFontSizes[i]);
            if (kFontSizes[i] == Settings::FontSize())
                fontSel = index;
        }
        SendMessageW(hFont, CB_SETCURSEL, (WPARAM)fontSel, 0);

        // 候选排列:横排 / 竖排(竖排时候选词竖着一列排)
        CreateWindowW(L"STATIC", L"候选排列:",
                      WS_CHILD,
                      175, 175, 110, 20,
                      hwnd, (HMENU)IDC_LBL_LAYOUT, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"横排",
                      WS_CHILD | WS_GROUP | BS_AUTORADIOBUTTON,
                      295, 172, 90, 24,
                      hwnd, (HMENU)IDC_LANDSCAPE, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"竖排",
                      WS_CHILD | BS_AUTORADIOBUTTON,
                      405, 172, 90, 24,
                      hwnd, (HMENU)IDC_VERTICAL, nullptr, nullptr);
        CheckRadioButton(hwnd, IDC_LANDSCAPE, IDC_VERTICAL,
                         Settings::CandidateVertical() ? IDC_VERTICAL : IDC_LANDSCAPE);

        // 候选词后面显示完整拼音(如:識 sik1 / 你好 nei5 hou2)
        CreateWindowW(L"BUTTON", L"候选词后面显示完整拼音(带声调,如 識 sik1)",
                      WS_CHILD | BS_AUTOCHECKBOX,
                      175, 205, 360, 24,
                      hwnd, (HMENU)IDC_SHOWPINYIN, nullptr, nullptr);
        CheckDlgButton(hwnd, IDC_SHOWPINYIN,
                       Settings::ShowPinyin() ? BST_CHECKED : BST_UNCHECKED);

        // ================= 右侧:第 3 页"关于"(先创建好,翻页时才显示) =================
        // 只读多行文本框。想改这里显示的内容,直接改下面这行字符串即可。
        CreateWindowW(L"EDIT", L"使用说明：\r\n  ← →翻页，↑ ↓移动选词\r\n  “'” 撇号-可选的音节分隔符号\r\n  单击 Shift/单击状态栏图标-切换中英文输入\r\n  右键状态栏图标-弹出菜单:简/繁体切换、打开设置\r\n \r\n模糊拼音:\r\n  k-kw互通 g-gw互通 \r\n  a-aa韵腹互通 \r\n  l-n单向，打了能出n，但是打n不能出l\r\n  oe-eo韵腹系列互通 m/ng互通\r\n  \r\n联系作者：gwinghou@gmail.com \r\n2026/12/12",
                      WS_CHILD | WS_BORDER | WS_VSCROLL |
                      ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                      175, 35, 410, 230,
                      hwnd, (HMENU)IDC_ABOUT, nullptr, nullptr);

        // ================= 底部按钮 =================
        CreateWindowW(L"BUTTON", L"应用",
                      WS_CHILD | WS_VISIBLE,
                      305, 278, 85, 30,
                      hwnd, (HMENU)IDC_APPLY, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"确定",
                      WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                      400, 278, 85, 30,
                      hwnd, (HMENU)IDC_OK, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"取消",
                      WS_CHILD | WS_VISIBLE,
                      495, 278, 85, 30,
                      hwnd, (HMENU)IDC_CANCEL, nullptr, nullptr);

        SetDefaultFont(hwnd);            // 统一字体

        // 侧边栏的分类名("常用"/"外观")换成大号字体,看起来醒目;
        // 必须放在 SetDefaultFont 之后,否则会被统一字体覆盖掉
        s_sideFont = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        SendMessageW(hSide, WM_SETFONT, (WPARAM)s_sideFont, TRUE);
        SendMessageW(hSide, LB_SETITEMHEIGHT, 0, (LPARAM)SIDE_ROW_HEIGHT);

        ShowPage(hwnd, PAGE_COMMON);     // 初始显示"常用"页

        // 窗口图标 = 输入法图标(标题栏/任务栏上显示)
        HICON hIcon = (HICON)LoadImageW(
            (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE),
            MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        if (hIcon != nullptr)
        {
            SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
        }
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_SIDEBAR:                // 侧边栏切换分类
            if (HIWORD(wParam) == LBN_SELCHANGE)
            {
                int page = (int)SendMessageW((HWND)lParam, LB_GETCURSEL, 0, 0);
                if (page >= 0 && page < PAGE_COUNT)
                    ShowPage(hwnd, page);
            }
            return 0;

        case IDC_APPLY:                  // 应用:保存,不退出
            SaveAll(hwnd);
            return 0;

        case IDC_OK:                     // 确定:保存并退出
            SaveAll(hwnd);
            DestroyWindow(hwnd);
            return 0;

        case IDC_CANCEL:                 // 取消:直接退出,不保存
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (s_sideFont != nullptr)       // 释放侧边栏的大号字体
        {
            DeleteObject(s_sideFont);
            s_sideFont = nullptr;
        }
        PostQuitMessage(0);              // 窗口关掉就结束程序
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/*---------------------------------------------------------------------------
 * 程序入口:建一个居中小窗口,跑消息循环
 *-------------------------------------------------------------------------*/
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow)
{
    // 1) 注册窗口类
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"JyutIMEConfigWindow";
    RegisterClassExW(&wc);

    // 2) 窗口摆到屏幕中间(不可缩放的小窗口)
    int x = (GetSystemMetrics(SM_CXSCREEN) - WND_W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - WND_H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME,             // 对话框样式的细边框
        L"JyutIMEConfigWindow", L"JyutIME 设置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, WND_W, WND_H,
        nullptr, nullptr, hInst, nullptr);
    if (hwnd == nullptr)
        return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // 3) 标准消息循环,窗口关掉后自然退出
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
