/*==============================================================================
 * LangBarButton.h —— 语言栏(状态栏)上的中/英切换按钮
 *
 * 这是 TSF 输入法往 Windows 状态栏放图标的正统做法(和微软拼音的
 * "中/拼"图标同一套机制):实现 ITfLangBarItemButton 交给语言栏管理器,
 * 语言栏负责把它画到任务栏输入指示区。
 *
 *   - 图标:深色圆角底 + 白字,中文模式显示"中",英文模式显示"英";
 *   - 单击左键:切换中/英文输入(回调 TextService);
 *   - 状态变化:Refresh() 通知语言栏重画图标。
 *============================================================================*/

#pragma once

#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>          // 语言栏接口(ITfLangBarItemButton 等)

class CTextService;          // 按钮的宿主(输入法本体)

class CLangBarButton : public ITfLangBarItemButton,
                       public ITfSource
{
public:
    // 右键菜单的命令 ID(OnMenuSelect 也用同一套)
    enum MenuCommand
    {
        CMD_TOGGLE_SCRIPT = 1,   // 简体/繁体切换
        CMD_OPEN_SETTINGS = 2,   // 打开设置
    };

    explicit CLangBarButton(CTextService* pSvc);
    ~CLangBarButton();

    // 状态变化后调用:通知语言栏重画图标
    void Refresh();

    // ---------------- IUnknown ----------------
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ---------------- ITfLangBarItem ----------------
    STDMETHODIMP GetInfo(TF_LANGBARITEMINFO* pInfo) override;
    STDMETHODIMP GetStatus(DWORD* pdwStatus) override;
    STDMETHODIMP Show(BOOL fShow) override;
    STDMETHODIMP GetTooltipString(BSTR* pbstrToolTip) override;

    // ---------------- ITfLangBarItemButton ----------------
    STDMETHODIMP OnClick(TfLBIClick click, POINT pt, const RECT* prcArea) override;
    STDMETHODIMP InitMenu(ITfMenu* pMenu) override;
    STDMETHODIMP OnMenuSelect(UINT wID) override;
    STDMETHODIMP GetIcon(HICON* phIcon) override;
    STDMETHODIMP GetText(BSTR* pbstrText) override;

    // ---------------- ITfSource(语言栏向按钮挂接 ITfLangBarItemSink) ----
    STDMETHODIMP AdviseSink(REFGUID rguidSink, IUnknown* punkSink,
                            DWORD* pdwCookie) override;
    STDMETHODIMP UnadviseSink(DWORD dwCookie) override;

private:
    // 右键弹出菜单(菜单里只有两项:简/繁切换、打开设置)
    void ShowPopupMenu(const POINT& pt);
    bool OnMenuCommand(UINT cmd);         // 执行菜单命令;返回是否认识该命令
    HWND GetMenuOwner();                  // 弹出菜单的"属主"隐藏窗口(懒创建)

    LONG m_ref = 1;
    CTextService*    m_pSvc;      // 宿主(不加引用计数,由宿主负责销毁按钮)
    ITfLangBarItemSink* m_pSink = nullptr;  // 语言栏的回调(Refresh 时通知它)
    HWND m_hMenuOwner = nullptr;  // 菜单属主窗口(没有属主的菜单不会自动消失)
};
