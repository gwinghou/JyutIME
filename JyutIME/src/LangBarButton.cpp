/*==============================================================================
 * LangBarButton.cpp —— 语言栏(状态栏)中/英切换按钮的实现
 *============================================================================*/

#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>
#include <ctffunc.h>        // GUID_LBI_INPUTMODE(输入模式按钮的专用 GUID)
#include <olectl.h>         // CONNECT_E_* 连接错误码
#include <oleauto.h>        // SysAllocString

#include <new>
#include <string.h>         // wcsrchr / wcscpy_s

#include "LangBarButton.h"
#include "Globals.h"
#include "Guids.h"
#include "Settings.h"
#include "TextService.h"

/*==============================================================================
 * CreateModeIcon —— 画一个小图标:深色圆角底 + 白色"中"/"英"字
 * (和系统输入法状态图标同风格,见用户提供的截图)
 * 返回的 HICON 归调用者所有,用完要 DestroyIcon。
 *============================================================================*/
static HICON CreateModeIcon(const wchar_t* text, int size)
{
    HDC hdcScreen = GetDC(nullptr);
    HDC hdcColor  = CreateCompatibleDC(hdcScreen);   // 彩色位图
    HDC hdcMask   = CreateCompatibleDC(hdcScreen);   // 掩码位图(哪里透明)
    HBITMAP hbmColor = CreateCompatibleBitmap(hdcScreen, size, size);
    HBITMAP hbmMask  = CreateBitmap(size, size, 1, 1, nullptr);
    HBITMAP hbmColorOld = (HBITMAP)SelectObject(hdcColor, hbmColor);
    HBITMAP hbmMaskOld  = (HBITMAP)SelectObject(hdcMask, hbmMask);

    RECT rc = { 0, 0, size, size };

    // ---- 彩色位图:圆角深灰底 + 白字 ----
    FillRect(hdcColor, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH)); // 圆角外填黑
    HBRUSH hbrBg = CreateSolidBrush(RGB(45, 45, 45));             // 深灰底
    HPEN   hPenBg = CreatePen(PS_SOLID, 1, RGB(45, 45, 45));
    HBRUSH hbrOld = (HBRUSH)SelectObject(hdcColor, hbrBg);
    HPEN   hPenOld = (HPEN)SelectObject(hdcColor, hPenBg);
    RoundRect(hdcColor, 0, 0, size, size, 5, 5);                  // 圆角方块
    SelectObject(hdcColor, hbrOld);
    SelectObject(hdcColor, hPenOld);
    DeleteObject(hbrBg);
    DeleteObject(hPenBg);

    // 白字,字号约图标高度的 3/4
    HFONT hFont = CreateFontW(-size * 3 / 4, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    HFONT hFontOld = (HFONT)SelectObject(hdcColor, hFont);
    SetBkMode(hdcColor, TRANSPARENT);
    SetTextColor(hdcColor, RGB(255, 255, 255));
    DrawTextW(hdcColor, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdcColor, hFontOld);
    DeleteObject(hFont);

    // ---- 掩码位图:白=透明,黑=不透明;圆角内不透明 ----
    PatBlt(hdcMask, 0, 0, size, size, WHITENESS);                // 先全透明
    SelectObject(hdcMask, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SelectObject(hdcMask, (HPEN)GetStockObject(BLACK_PEN));
    RoundRect(hdcMask, 0, 0, size, size, 5, 5);                  // 圆角内不透明

    // ---- 合成图标 ----
    ICONINFO ii = {};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hbmMask;
    ii.hbmColor = hbmColor;
    HICON hIcon = CreateIconIndirect(&ii);

    // 清理(图标内部已经拷贝了位图内容)
    SelectObject(hdcColor, hbmColorOld);
    SelectObject(hdcMask, hbmMaskOld);
    DeleteObject(hbmColor);
    DeleteObject(hbmMask);
    DeleteDC(hdcColor);
    DeleteDC(hdcMask);
    ReleaseDC(nullptr, hdcScreen);
    return hIcon;
}

/*==============================================================================
 * 构造/析构
 *============================================================================*/
CLangBarButton::CLangBarButton(CTextService* pSvc) : m_pSvc(pSvc)
{
    DllAddRef();     // 按钮对象在 DLL 里,计入引用防止 DLL 被卸载
    // 注意:m_pSvc 只是反向指针、不加引用计数 —— 宿主负责销毁本按钮,
    // 不存在"按钮吊着宿主不放"的循环引用。
}

CLangBarButton::~CLangBarButton()
{
    if (m_pSink != nullptr)
        m_pSink->Release();
    if (m_hMenuOwner != nullptr)          // 销毁菜单属主窗口
        DestroyWindow(m_hMenuOwner);
    DllRelease();
}

/*==============================================================================
 * Refresh —— 状态变了(中/英切换),通知语言栏重画图标
 *============================================================================*/
void CLangBarButton::Refresh()
{
    if (m_pSink != nullptr)
        m_pSink->OnUpdate(TF_LBI_ICON);   // 语言栏会重新调 GetIcon 取新图标
}

/*==============================================================================
 * IUnknown
 *============================================================================*/
STDMETHODIMP CLangBarButton::QueryInterface(REFIID riid, void** ppvObj)
{
    if (ppvObj == nullptr)
        return E_POINTER;

    if (riid == IID_IUnknown ||
        riid == IID_ITfLangBarItem ||
        riid == IID_ITfLangBarItemButton)
        *ppvObj = static_cast<ITfLangBarItemButton*>(this);
    else if (riid == IID_ITfSource)
        *ppvObj = static_cast<ITfSource*>(this);
    else
    {
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CLangBarButton::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_ref);
}

STDMETHODIMP_(ULONG) CLangBarButton::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0)
        delete this;
    return r;
}

/*==============================================================================
 * ITfLangBarItem —— 按钮的基本信息
 *============================================================================*/
STDMETHODIMP CLangBarButton::GetInfo(TF_LANGBARITEMINFO* pInfo)
{
    if (pInfo == nullptr)
        return E_POINTER;

    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->clsidService = CLSID_JyutIme;                  // 属于哪个输入法
    // 必须用系统定义的"输入模式按钮"GUID(GUID_LBI_INPUTMODE):
    // Windows 只认这个 GUID,才会把按钮显示在任务栏的"中/英"指示区
    // (和微软拼音的"中/拼"按钮同一位置)。用自定义 GUID 的话按钮会
    // 跑进默认隐藏的经典语言栏,任务栏上根本看不到。
    pInfo->guidItem     = GUID_LBI_INPUTMODE;
    pInfo->dwStyle      = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
    pInfo->ulSort       = 0;
    // 描述文字(最多 32 个字符)
    lstrcpynW(pInfo->szDescription, L"JyutIME 中/英切换", TF_LBI_DESC_MAXLEN);
    return S_OK;
}

// 按钮状态:始终显示、可用
STDMETHODIMP CLangBarButton::GetStatus(DWORD* pdwStatus)
{
    if (pdwStatus == nullptr)
        return E_POINTER;
    *pdwStatus = 0;
    return S_OK;
}

// 语言栏自己管理显隐,这里只需应答
STDMETHODIMP CLangBarButton::Show(BOOL /*fShow*/)
{
    return S_OK;
}

// 鼠标悬停时的提示
STDMETHODIMP CLangBarButton::GetTooltipString(BSTR* pbstrToolTip)
{
    if (pbstrToolTip == nullptr)
        return E_POINTER;
    *pbstrToolTip = SysAllocString(L"切换中文/英文输入(单击或按 Shift)");
    return (*pbstrToolTip != nullptr) ? S_OK : E_OUTOFMEMORY;
}

/*==============================================================================
 * ITfLangBarItemButton —— 单击、图标、文字
 *============================================================================*/
STDMETHODIMP CLangBarButton::OnClick(TfLBIClick click, POINT pt, const RECT* /*prcArea*/)
{
    if (click == TF_LBI_CLK_LEFT)
        m_pSvc->OnModeButtonClick();         // 左键 = 切换中/英文
    else if (click == TF_LBI_CLK_RIGHT)
        ShowPopupMenu(pt);                   // 右键 = 弹出小菜单
    return S_OK;
}

// 官方文档说明:InitMenu 只对 TF_LBI_STYLE_BTN_MENU 样式的按钮生效,
// 我们是普通按钮(左键切换、右键弹菜单),所以这里用不上、直接返回。
STDMETHODIMP CLangBarButton::InitMenu(ITfMenu* /*pMenu*/)
{
    return S_OK;
}

// ITfMenu 菜单项被选中(和右键菜单共用同一条命令路径)
STDMETHODIMP CLangBarButton::OnMenuSelect(UINT wID)
{
    OnMenuCommand(wID);
    return S_OK;
}

// 图标:按当前状态画"中"或"英"(每次新建,语言栏用完自己销毁)
STDMETHODIMP CLangBarButton::GetIcon(HICON* phIcon)
{
    if (phIcon == nullptr)
        return E_POINTER;
    int size = GetSystemMetrics(SM_CXSMICON);   // 小图标尺寸(一般 16)
    if (size <= 0)
        size = 16;
    *phIcon = CreateModeIcon(m_pSvc->IsEnglishMode() ? L"英" : L"中", size);
    return (*phIcon != nullptr) ? S_OK : E_OUTOFMEMORY;
}

// 纯文字模式下显示的内容(和图标一致)
STDMETHODIMP CLangBarButton::GetText(BSTR* pbstrText)
{
    if (pbstrText == nullptr)
        return E_POINTER;
    *pbstrText = SysAllocString(m_pSvc->IsEnglishMode() ? L"英" : L"中");
    return (*pbstrText != nullptr) ? S_OK : E_OUTOFMEMORY;
}

/*==============================================================================
 * ITfSource —— 语言栏把 ITfLangBarItemSink 挂到按钮上,
 * 我们状态变化时通过它通知语言栏重画。
 *============================================================================*/
STDMETHODIMP CLangBarButton::AdviseSink(REFGUID rguidSink, IUnknown* punkSink,
                                        DWORD* pdwCookie)
{
    if (pdwCookie == nullptr)
        return E_POINTER;
    *pdwCookie = 0;

    if (rguidSink != IID_ITfLangBarItemSink)
        return CONNECT_E_CANNOTCONNECT;
    if (m_pSink != nullptr)               // 只接受一个连接
        return CONNECT_E_ADVISELIMIT;
    if (punkSink == nullptr)
        return E_INVALIDARG;

    HRESULT hr = punkSink->QueryInterface(IID_ITfLangBarItemSink, (void**)&m_pSink);
    if (SUCCEEDED(hr))
        *pdwCookie = 1;                   // 只有一个连接,cookie 固定为 1
    return hr;
}

STDMETHODIMP CLangBarButton::UnadviseSink(DWORD dwCookie)
{
    if (dwCookie != 1)
        return CONNECT_E_NOCONNECTION;
    if (m_pSink != nullptr)
    {
        m_pSink->Release();
        m_pSink = nullptr;
    }
    return S_OK;
}

/*==============================================================================
 * 右键菜单 —— 只有两项:简/繁体切换、打开设置
 *============================================================================*/

// 菜单属主窗口的窗口过程(除了当属主没有任何逻辑)
static LRESULT CALLBACK MenuOwnerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// 弹出菜单需要一个"属主"窗口:没有属主的菜单不会在点别处时自动消失。
// 这里懒创建一个不可见的小窗口专门当属主(经典的 Shell 图标菜单做法)。
HWND CLangBarButton::GetMenuOwner()
{
    if (m_hMenuOwner != nullptr)
        return m_hMenuOwner;

    // 窗口类整个进程注册一次
    static LONG s_registered = 0;
    if (InterlockedCompareExchange(&s_registered, 1, 0) == 0)
    {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc   = MenuOwnerWndProc;
        wc.hInstance     = g_hInst;
        wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"JyutIME.MenuOwner";
        RegisterClassExW(&wc);
    }

    m_hMenuOwner = CreateWindowExW(0, L"JyutIME.MenuOwner", L"",
                                   WS_POPUP,
                                   0, 0, 0, 0,
                                   nullptr, nullptr, g_hInst, nullptr);
    return m_hMenuOwner;
}

// 构造菜单并在点击处弹出
void CLangBarButton::ShowPopupMenu(const POINT& pt)
{
    HWND hOwner = GetMenuOwner();
    if (hOwner == nullptr)
        return;

    HMENU hMenu = CreatePopupMenu();
    if (hMenu == nullptr)
        return;

    // 菜单项 1:简/繁体切换 —— 标题按当前状态显示
    bool trad = Settings::OutputTraditional();
    AppendMenuW(hMenu, MF_STRING, CMD_TOGGLE_SCRIPT,
                trad ? L"切换为简体(&S)" : L"切换为繁体(&S)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    // 菜单项 2:打开设置
    AppendMenuW(hMenu, MF_STRING, CMD_OPEN_SETTINGS, L"打开设置(&O)...");

    // 菜单弹在鼠标点击处;键盘触发时没有坐标就退回当前鼠标位置
    POINT p = pt;
    if (p.x == 0 && p.y == 0)
        GetCursorPos(&p);

    // 经典 Shell 菜单套路:先把隐藏属主拉到前台,菜单才能正常弹出/收起
    SetForegroundWindow(hOwner);
    UINT cmd = TrackPopupMenu(hMenu,
                              TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                              p.x, p.y, 0, hOwner, nullptr);
    DestroyMenu(hMenu);

    if (cmd != 0)
        OnMenuCommand(cmd);
}

// 执行菜单命令(右键菜单与 ITfMenu 菜单共用)
bool CLangBarButton::OnMenuCommand(UINT cmd)
{
    switch (cmd)
    {
    case CMD_TOGGLE_SCRIPT:              // 简/繁体切换
    {
        // 就是设置里的"上屏字体";输入法每次查词都现读该设置,切完立即生效
        bool trad = !Settings::OutputTraditional();
        Settings::SetOutputTraditional(trad);
        m_pSvc->ShowStatusToast(trad ? L"繁" : L"简");   // 弹个提示确认
        return true;
    }

    case CMD_OPEN_SETTINGS:              // 打开设置
    {
        // 设置程序和 JyutIME.dll 在同一目录
        wchar_t path[MAX_PATH];
        if (GetModuleFileNameW(g_hInst, path, MAX_PATH) == 0)
            return false;
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash == nullptr)
            return false;
        wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - path),
                 L"JyutIMEConfig.exe");
        ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    }
    return false;
}
