/*==============================================================================
 * CandidateWindow.cpp —— 候选窗实现
 *
 * 绘制用 GDI 双缓冲,避免闪烁;窗口用 WS_EX_NOACTIVATE,不抢输入焦点。
 *============================================================================*/

#include <windows.h>
#include <windowsx.h>

#include "CandidateWindow.h"
#include "Globals.h"
#include "Settings.h"

/*---------------------------------------------------------------------------
 * 常量:窗口外观
 *-------------------------------------------------------------------------*/
static const wchar_t* kClassName = L"JyutIME.CandidateWindow";

static const int kMargin   = 6;   // 窗口四周边距
static const int kCellPadX = 8;   // 每格左右内边距
static const int kCellPadY = 5;   // 每格上下内边距
static const int kNumGap   = 8;   // 序号与候选词之间的间隔
static const int kPinyinGap = 8;  // 候选词与拼音之间的间隔
static const int kCellGap  = 6;   // 相邻两格之间的间隔
static const int kRound    = 6;   // 圆角半径

static const UINT_PTR kToastTimerId = 1;
static const UINT     kToastTimeMs  = 900;

/*---------------------------------------------------------------------------
 * 配色
 *-------------------------------------------------------------------------*/
static const COLORREF kClrBorder     = RGB(160, 160, 160);
static const COLORREF kClrBg         = RGB(252, 252, 252);
static const COLORREF kClrText       = RGB(25, 25, 25);
static const COLORREF kClrNum        = RGB(130, 130, 130);
static const COLORREF kClrHiBg       = RGB(0, 120, 215);
static const COLORREF kClrHiText     = RGB(255, 255, 255);
static const COLORREF kClrHiNum      = RGB(200, 225, 255);
static const COLORREF kClrPageText   = RGB(150, 150, 150);
static const COLORREF kClrPinyin     = RGB(120, 120, 120);   // 候选词后面的拼音
static const COLORREF kClrHiPinyin   = RGB(205, 225, 255);   // 高亮项的拼音(浅蓝白)

/*---------------------------------------------------------------------------
 * 候选格中"候选词 + (可选)拼音"的总宽度(不含序号/左右内边距)
 * showPy 为真且拼音非空时才加上"间隔 + 拼音宽度"
 *-------------------------------------------------------------------------*/
static int BlockWidth(HDC dc, const std::wstring& word, const std::wstring& py,
                      bool showPy)
{
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(dc, word.c_str(), (int)word.size(), &sz);
    int w = sz.cx;
    if (showPy && !py.empty())
    {
        SIZE sp = { 0, 0 };
        GetTextExtentPoint32W(dc, py.c_str(), (int)py.size(), &sp);
        w += kPinyinGap + sp.cx;
    }
    return w;
}

/*==============================================================================
 * 构造/析构
 *============================================================================*/
CandidateWindow::CandidateWindow() = default;

CandidateWindow::~CandidateWindow()
{
    Destroy();
}

/*==============================================================================
 * EnsureCreated —— 创建窗口与字体(每个 UI 线程一次)
 *============================================================================*/
bool CandidateWindow::EnsureCreated()
{
    if (hwnd_ != nullptr)
        return true;

    // 窗口类整个进程注册一次即可;多线程下重复注册失败并无害
    static LONG s_registered = 0;
    if (InterlockedCompareExchange(&s_registered, 1, 0) == 0)
    {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc   = CandidateWindow::WndProc;
        wc.hInstance     = g_hInst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;        // 双缓冲自绘,不需要背景刷
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
    }

    // 注意样式:无边框弹出窗 + 置顶 + 不激活
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kClassName, L"", WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, g_hInst, this);
    if (hwnd_ == nullptr)
        return false;

    // 候选字体(雅黑;大小在"JyutIME 设置"里可改)
    CreateFontIfNeed();
    return true;
}

/*==============================================================================
 * CreateFontIfNeed —— 按"字体大小"设置创建/重建字体
 *============================================================================*/
void CandidateWindow::CreateFontIfNeed()
{
    int size = Settings::FontSize();     // 12~36 像素
    if (font_ != nullptr && size == fontSize_)
        return;                          // 大小没变,沿用

    if (font_ != nullptr)
        DeleteObject(font_);
    font_ = CreateFontW(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    fontSize_ = size;
}

/*==============================================================================
 * Show —— 显示候选列表
 *============================================================================*/
void CandidateWindow::Show(const std::vector<std::wstring>& items,
                           const std::vector<std::wstring>& pinyins, size_t sel,
                           int pageSize, const RECT& anchor)
{
    if (!EnsureCreated())
        return;

    toastMode_ = false;
    KillTimer(hwnd_, kToastTimerId);
    items_    = items;
    pinyins_  = pinyins;
    sel_      = sel;
    pageSize_ = (pageSize >= 1 && pageSize <= 9) ? pageSize : 9;  // 非法值回 9

    CreateFontIfNeed();                  // 字体大小设置改了就换字体
    LayoutAndSize(anchor);                       // 算布局 + 挪窗口

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);        // 显示但不抢焦点
    InvalidateRect(hwnd_, nullptr, TRUE);
    UpdateWindow(hwnd_);
}

/*==============================================================================
 * ShowToast —— 显示一个短暂的小提示(如"中"/"英")
 *============================================================================*/
void CandidateWindow::ShowToast(const std::wstring& text, const RECT& anchor)
{
    if (!EnsureCreated())
        return;

    toastMode_ = true;
    toastText_ = text;
    items_.clear();
    sel_ = 0;

    LayoutAndSize(anchor);

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, TRUE);
    UpdateWindow(hwnd_);

    SetTimer(hwnd_, kToastTimerId, kToastTimeMs, nullptr); // 到时自动隐藏
}

/*==============================================================================
 * Hide / Destroy
 *============================================================================*/
void CandidateWindow::Hide()
{
    if (hwnd_ != nullptr)
    {
        KillTimer(hwnd_, kToastTimerId);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void CandidateWindow::Destroy()
{
    if (hwnd_ != nullptr)
    {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (font_ != nullptr)
    {
        DeleteObject(font_);
        font_ = nullptr;
    }
}

/*==============================================================================
 * LayoutAndSize —— 计算每格矩形与窗口尺寸,并把窗口移到锚点附近
 *============================================================================*/
void CandidateWindow::LayoutAndSize(const RECT& anchor)
{
    HDC hdc = GetDC(hwnd_);
    HDC mem = CreateCompatibleDC(hdc);
    HFONT oldFont = (HFONT)SelectObject(mem, font_);

    const size_t count = items_.size();
    pageStart_ = toastMode_ ? 0 : (sel_ / (size_t)pageSize_) * (size_t)pageSize_;
    size_t pageEnd = toastMode_ ? 0
                    : (pageStart_ + (size_t)pageSize_ < count
                        ? pageStart_ + (size_t)pageSize_ : count);

    // ---- 逐格测量(横排/竖排由"外观"页的设置决定) ----
    cellRects_.clear();
    const bool vertical = !toastMode_ && Settings::CandidateVertical();
    const bool showPy   = !toastMode_ && Settings::ShowPinyin();  // 外观页设置:显示完整拼音
    int x = kMargin, y = kMargin, rowH = 0;
    wchar_t num[8];

    if (toastMode_)
    {
        SIZE sz = { 0, 0 };
        GetTextExtentPoint32W(mem, toastText_.c_str(), (int)toastText_.size(), &sz);
        size_.cx = sz.cx + 4 * kCellPadX;
        size_.cy = sz.cy + 2 * kCellPadY + 2 * kMargin;
    }
    else if (vertical)
    {
        // 竖排:一个候选一行,所有格统一用最宽那格的宽度,看起来整齐
        std::vector<int> widths, heights;
        int maxW = 0;
        for (size_t i = pageStart_; i < pageEnd; ++i)
        {
            _snwprintf_s(num, _TRUNCATE, L"%u", (unsigned)(i - pageStart_ + 1));
            SIZE szNum = { 0, 0 }, szText = { 0, 0 };
            GetTextExtentPoint32W(mem, num, (int)wcslen(num), &szNum);
            GetTextExtentPoint32W(mem, items_[i].c_str(), (int)items_[i].size(), &szText);

            // 拼音显示时,格子宽度要算上"词 + 间隔 + 拼音"
            const std::wstring& py = (i < pinyins_.size()) ? pinyins_[i] : std::wstring();
            int blockW = BlockWidth(mem, items_[i], py, showPy);
            int w = kCellPadX + szNum.cx + kNumGap + blockW + kCellPadX;
            int h = (szNum.cy > szText.cy ? szNum.cy : szText.cy) + 2 * kCellPadY;
            widths.push_back(w);
            heights.push_back(h);
            if (w > maxW) maxW = w;
        }

        int cy = kMargin;
        for (size_t k = 0; k < widths.size(); ++k)
        {
            RECT rc = { kMargin, cy, kMargin + maxW, cy + heights[k] };
            cellRects_.push_back(rc);
            cy += heights[k] + kCellGap;
        }
        size_.cx = maxW + 2 * kMargin;
        size_.cy = (cy > kMargin ? cy - kCellGap : kMargin) + kMargin;
    }
    else
    {
        for (size_t i = pageStart_; i < pageEnd; ++i)
        {
            _snwprintf_s(num, _TRUNCATE, L"%u", (unsigned)(i - pageStart_ + 1));
            SIZE szNum = { 0, 0 }, szText = { 0, 0 };
            GetTextExtentPoint32W(mem, num, (int)wcslen(num), &szNum);
            GetTextExtentPoint32W(mem, items_[i].c_str(), (int)items_[i].size(), &szText);

            // 拼音显示时,格子宽度要算上"词 + 间隔 + 拼音"
            const std::wstring& py = (i < pinyins_.size()) ? pinyins_[i] : std::wstring();
            int blockW = BlockWidth(mem, items_[i], py, showPy);
            int w = kCellPadX + szNum.cx + kNumGap + blockW + kCellPadX;
            int h = (szNum.cy > szText.cy ? szNum.cy : szText.cy) + 2 * kCellPadY;

            RECT rc = { x, y, x + w, y + h };
            cellRects_.push_back(rc);
            x += w + kCellGap;
            if (h > rowH) rowH = h;
        }

        size_.cx = x - kCellGap + kMargin;
        size_.cy = rowH + 2 * kMargin;
    }

    SelectObject(mem, oldFont);
    DeleteDC(mem);
    ReleaseDC(hwnd_, hdc);

    if (size_.cx < 40) size_.cx = 40;
    if (size_.cy < 24) size_.cy = 24;

    // ---- 摆放:默认在锚点(文字插入点)下方;放不下就翻到上方 ----
    RECT work = anchor;
    HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    if (mon != nullptr && GetMonitorInfoW(mon, &mi))
        work = mi.rcWork;

    int wx = anchor.left;
    int wy = anchor.bottom + 4;
    if (wy + size_.cy > work.bottom)              // 下方放不下 -> 放上方
        wy = anchor.top - size_.cy - 4;
    if (wx + size_.cx > work.right)               // 右边超出屏幕 -> 左移
        wx = work.right - size_.cx;
    if (wx < work.left)  wx = work.left;
    if (wy < work.top)   wy = work.top;

    SetWindowPos(hwnd_, HWND_TOPMOST, wx, wy, size_.cx, size_.cy,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

/*==============================================================================
 * OnPaint —— 双缓冲绘制
 *============================================================================*/
void CandidateWindow::OnPaint()
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd_, &ps);

    RECT rc;
    GetClientRect(hwnd_, &rc);

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);

    // 圆角背景 + 边框
    HPEN   pen   = CreatePen(PS_SOLID, 1, kClrBorder);
    HBRUSH brush = CreateSolidBrush(kClrBg);
    HPEN   oldPen   = (HPEN)SelectObject(mem, pen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(mem, brush);
    RoundRect(mem, 0, 0, rc.right, rc.bottom, kRound, kRound);
    SelectObject(mem, oldPen);
    SelectObject(mem, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    HFONT oldFont = (HFONT)SelectObject(mem, font_);
    SetBkMode(mem, TRANSPARENT);

    if (toastMode_)
        DrawToast(mem, rc);
    else
        DrawItems(mem, rc);

    SelectObject(mem, oldFont);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);

    EndPaint(hwnd_, &ps);
}

/*==============================================================================
 * DrawItems —— 画候选条目("1 你  2 好 ...",高亮项反色)
 *============================================================================*/
void CandidateWindow::DrawItems(HDC hdc, const RECT& rcClient)
{
    wchar_t num[8];

    for (size_t k = 0; k < cellRects_.size(); ++k)
    {
        size_t idx = pageStart_ + k;
        if (idx >= items_.size())
            break;
        const RECT& rc = cellRects_[k];
        bool hi = (idx == sel_);

        // 高亮格先铺底色
        if (hi)
        {
            HBRUSH hb = CreateSolidBrush(kClrHiBg);
            FillRect(hdc, &rc, hb);
            DeleteObject(hb);
        }

        // 序号
        _snwprintf_s(num, _TRUNCATE, L"%u", (unsigned)(k + 1));
        SetTextColor(hdc, hi ? kClrHiNum : kClrNum);
        RECT rcNum = { rc.left + kCellPadX, rc.top, rc.right, rc.bottom };
        DrawTextW(hdc, num, -1, &rcNum, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        // 候选词
        SIZE szNum = { 0, 0 };
        GetTextExtentPoint32W(hdc, num, (int)wcslen(num), &szNum);
        SIZE szWord = { 0, 0 };
        GetTextExtentPoint32W(hdc, items_[idx].c_str(), (int)items_[idx].size(), &szWord);
        const int textLeft = rc.left + kCellPadX + szNum.cx + kNumGap;
        RECT rcText = { textLeft, rc.top, rc.right - kCellPadX, rc.bottom };
        SetTextColor(hdc, hi ? kClrHiText : kClrText);
        DrawTextW(hdc, items_[idx].c_str(), -1, &rcText,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        // 候选词后面的完整拼音(灰色,如 "識 sik1";"外观"页可开关)
        if (Settings::ShowPinyin() && idx < pinyins_.size() && !pinyins_[idx].empty())
        {
            RECT rcPy = { textLeft + szWord.cx + kPinyinGap,
                          rc.top, rc.right - kCellPadX, rc.bottom };
            SetTextColor(hdc, hi ? kClrHiPinyin : kClrPinyin);
            DrawTextW(hdc, pinyins_[idx].c_str(), -1, &rcPy,
                      DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
    }

    // 右下角小字显示页码 "2/7"
    if (!items_.empty() && items_.size() > (size_t)pageSize_)
    {
        wchar_t page[32];
        _snwprintf_s(page, _TRUNCATE, L"%u/%u",
                     (unsigned)(sel_ / (size_t)pageSize_ + 1),
                     (unsigned)((items_.size() + (size_t)pageSize_ - 1) / (size_t)pageSize_));
        SetTextColor(hdc, kClrPageText);
        RECT rcPage = rcClient;
        rcPage.left = rcClient.right - 8 - 60;
        rcPage.top  = rcClient.bottom - 18;
        DrawTextW(hdc, page, -1, &rcPage, DT_SINGLELINE | DT_RIGHT | DT_NOPREFIX);
    }
}

/*==============================================================================
 * DrawToast —— 画小提示
 *============================================================================*/
void CandidateWindow::DrawToast(HDC hdc, const RECT& rcClient)
{
    SetTextColor(hdc, kClrText);
    RECT rc = rcClient;
    InflateRect(&rc, -2 * kCellPadX, -kCellPadY);
    DrawTextW(hdc, toastText_.c_str(), -1, &rc,
              DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
}

/*==============================================================================
 * 窗口过程
 *============================================================================*/
LRESULT CALLBACK CandidateWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // 从窗口取出"宿主对象"指针(创建时存入)
    CandidateWindow* self = (CandidateWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE)
    {
        self = (CandidateWindow*)((CREATESTRUCTW*)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = hwnd;
    }

    if (self != nullptr)
    {
        LRESULT r = self->HandleMessage(msg, wParam, lParam);
        if (msg == WM_NCDESTROY)            // 窗口彻底销毁后清空句柄
        {
            self->hwnd_ = nullptr;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return r;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CandidateWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_PAINT:
        OnPaint();
        return 0;

    case WM_ERASEBKGND:                     // 自绘,阻止系统擦背景(防闪烁)
        return 1;

    case WM_MOUSEACTIVATE:                  // 鼠标点击也不抢焦点
        return MA_NOACTIVATE;

    case WM_LBUTTONDOWN:
    {
        if (toastMode_)
        {
            Hide();
            return 0;
        }
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        for (size_t k = 0; k < cellRects_.size(); ++k)
        {
            if (PtInRect(&cellRects_[k], pt))
            {
                size_t idx = pageStart_ + k;
                if (onSelect_ && idx < items_.size())
                    onSelect_(idx);          // 通知 TextService 上屏该候选
                return 0;
            }
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kToastTimerId)
            Hide();
        return 0;

    case WM_GETFONT:                     // 让外部能查到当前字体(测试用)
        return (LRESULT)font_;

    default:
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}
