/*==============================================================================
 * CandidateWindow.h —— 候选窗(悬浮在光标附近的选词小窗)
 *
 * 一个纯 Win32 的小窗口:
 *   - 不抢焦点(WS_EX_NOACTIVATE),点它也不会把焦点从输入窗口抢走;
 *   - 横排显示 "1 你  2 好  3 ...",当前高亮项反色;
 *   - 鼠标点击某个候选 = 选中它(回调通知 TextService 上屏);
 *   - 也可用于显示 "中/英" 切换的小提示(ShowToast)。
 *============================================================================*/

#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class CandidateWindow
{
public:
    CandidateWindow();
    ~CandidateWindow();

    // 创建窗口(懒创建;同一 UI 线程只需一次)
    bool EnsureCreated();

    // 显示候选列表。
    //   items    —— 全部候选文本
    //   pinyins  —— 每个候选的完整拼音(带声调,如 "nei5 hou2"),与 items 一一对应;
    //               用户造词等没有读音的可留空字符串
    //   sel      —— 高亮候选的下标(全局)
    //   pageSize —— 每页显示多少个(在"JyutIME 设置"里可改,1~9)
    //   anchor   —— 锚点矩形(屏幕坐标),一般取文字插入点,窗口显示在它下方
    // 拼音显不显示由"外观"页的设置决定(读 Settings::ShowPinyin() 现读)
    void Show(const std::vector<std::wstring>& items,
              const std::vector<std::wstring>& pinyins, size_t sel,
              int pageSize, const RECT& anchor);

    // 显示一个小提示(如"中"/"英"),约 1 秒后自动消失
    void ShowToast(const std::wstring& text, const RECT& anchor);

    // 隐藏
    void Hide();

    // 销毁窗口
    void Destroy();

    // 鼠标点击候选时的回调(参数为候选的全局下标)
    void SetSelectHandler(std::function<void(size_t)> handler)
    {
        onSelect_ = std::move(handler);
    }

    bool IsVisible() const { return hwnd_ != nullptr && ::IsWindowVisible(hwnd_); }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateFontIfNeed();            // 按设置创建/重建字体
    void OnPaint();                     // 绘制
    void LayoutAndSize(const RECT& anchor); // 计算布局、移动窗口到锚点旁
    void DrawItems(HDC hdc, const RECT& rcClient);
    void DrawToast(HDC hdc, const RECT& rcClient);

    HWND        hwnd_ = nullptr;
    HFONT       font_ = nullptr;
    int         fontSize_ = 0;          // 当前字体大小(设置改了会重建)

    // 候选数据
    std::vector<std::wstring> items_;
    std::vector<std::wstring> pinyins_;     // 每个候选的完整拼音(与 items_ 平行)
    size_t      sel_ = 0;
    size_t      pageStart_ = 0;
    int         pageSize_ = 9;            // 每页候选个数(来自设置)
    std::vector<RECT> cellRects_;       // 当前页每一格的矩形(窗口客户区坐标),用于鼠标命中

    // 提示(toast)模式
    bool        toastMode_ = false;
    std::wstring toastText_;

    std::function<void(size_t)> onSelect_; // 点击候选的回调

    SIZE        size_ = { 0, 0 };        // 当前窗口尺寸
};
