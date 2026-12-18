/*==============================================================================
 * TextService.cpp —— TSF 文本服务实现(输入法核心)
 *
 * 主要流程再简述一遍:
 *   OnTestKeyDown/OnKeyDown —— 按键进来,ProcessKey() 决定吃不吃这个键,
 *                              并更新内存里的输入状态(m_input / m_cands);
 *   RequestFlush            —— 把"要把状态写进文档"这件事做成编辑会话请求;
 *   FlushState              —— TSF 拿到编辑锁后回调,真正改文档:
 *                              组合串写入/替换/结束,并刷新候选窗。
 *============================================================================*/

#include <windows.h>
#include <msctf.h>

#include <new>
#include <thread>

#include "TextService.h"
#include "Dictionary.h"
#include "DisplayAttribute.h"
#include "Globals.h"
#include "LangBarButton.h"
#include "Memory.h"
#include "Settings.h"

/*==============================================================================
 * 构造/析构 —— 借用全局引用计数,防止 COM 在对象存活时卸载本 DLL
 *============================================================================*/
CTextService::CTextService()
{
    DllAddRef();
}

CTextService::~CTextService()
{
    if (m_pComposition != nullptr)   m_pComposition->Release();
    if (m_pCompositionCtx != nullptr) m_pCompositionCtx->Release();
    if (m_pLangButton != nullptr)    m_pLangButton->Release();
    if (m_pThreadMgr != nullptr)     m_pThreadMgr->Release();
    DllRelease();
}

/*==============================================================================
 * IUnknown
 *============================================================================*/
STDMETHODIMP CTextService::QueryInterface(REFIID riid, void** ppvObj)
{
    if (ppvObj == nullptr)
        return E_POINTER;

    if (riid == IID_IUnknown ||
        riid == IID_ITfTextInputProcessor ||
        riid == IID_ITfTextInputProcessorEx)
        *ppvObj = static_cast<ITfTextInputProcessorEx*>(this);
    else if (riid == IID_ITfKeyEventSink)
        *ppvObj = static_cast<ITfKeyEventSink*>(this);
    else if (riid == IID_ITfThreadMgrEventSink)
        *ppvObj = static_cast<ITfThreadMgrEventSink*>(this);
    else if (riid == IID_ITfCompositionSink)
        *ppvObj = static_cast<ITfCompositionSink*>(this);
    else if (riid == IID_ITfDisplayAttributeProvider)
        *ppvObj = static_cast<ITfDisplayAttributeProvider*>(this);
    else
    {
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CTextService::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_ref);
}

STDMETHODIMP_(ULONG) CTextService::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0)
        delete this;
    return r;
}

/*==============================================================================
 * ITfTextInputProcessor —— 输入法被系统激活
 *============================================================================*/
STDMETHODIMP CTextService::Activate(ITfThreadMgr* ptim, TfClientId tid)
{
    return ActivateEx(ptim, tid, 0);
}

STDMETHODIMP CTextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD /*dwFlags*/)
{
    if (ptim == nullptr)
        return E_INVALIDARG;

    m_pThreadMgr = ptim;
    m_pThreadMgr->AddRef();
    m_tid = tid;

    // 1) 监听线程管理器事件(焦点切换等),及时收起候选窗
    ITfSource* pSource = nullptr;
    if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfSource, (void**)&pSource)))
    {
        pSource->AdviseSink(IID_ITfThreadMgrEventSink,
                            static_cast<ITfThreadMgrEventSink*>(this),
                            &m_dwThreadMgrCookie);
        pSource->Release();
    }

    // 2) 向 TSF 登记:我要收按键
    ITfKeystrokeMgr* pKeyMgr = nullptr;
    if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeyMgr)))
    {
        pKeyMgr->AdviseKeyEventSink(m_tid, this, TRUE);
        pKeyMgr->Release();
    }

    // 3) 语言栏(状态栏)上的中/英切换按钮:图标显示"中"/"英",单击切换
    ITfLangBarItemMgr* pLangBarMgr = nullptr;
    if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfLangBarItemMgr, (void**)&pLangBarMgr)))
    {
        m_pLangButton = new (std::nothrow) CLangBarButton(this);
        if (m_pLangButton != nullptr)
            pLangBarMgr->AddItem(m_pLangButton);
        pLangBarMgr->Release();
    }

    // 4) 候选窗被鼠标点击时,回调上屏
    m_wnd.SetSelectHandler([this](size_t idx) { OnCandidateClicked(idx); });

    // 5) 后台线程预热词典(约 0.4 秒),避免第一次按键卡顿
    DllAddRef();
    std::thread([]() {
        Dictionary::Instance().EnsureLoaded();
        DllRelease();
    }).detach();

    return S_OK;
}

/*==============================================================================
 * ITfTextInputProcessor —— 输入法被停用
 *============================================================================*/
STDMETHODIMP CTextService::Deactivate()
    {
    // 还有没上屏的输入?尽量取消掉,免得在文档里留下字母
    if (m_pComposition != nullptr && m_pCompositionCtx != nullptr)
    {
        m_pendingOp = FlushRequest::Op::Cancel;
        RequestFlush(m_pCompositionCtx);
    }

    // 拆掉事件监听
    if (m_pThreadMgr != nullptr)
    {
        if (m_dwThreadMgrCookie != TF_INVALID_COOKIE)
        {
            ITfSource* pSource = nullptr;
            if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfSource, (void**)&pSource)))
            {
                pSource->UnadviseSink(m_dwThreadMgrCookie);
                pSource->Release();
            }
            m_dwThreadMgrCookie = TF_INVALID_COOKIE;
        }

        ITfKeystrokeMgr* pKeyMgr = nullptr;
        if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeyMgr)))
        {
            pKeyMgr->UnadviseKeyEventSink(m_tid);
            pKeyMgr->Release();
        }

        // 摘掉语言栏上的中/英按钮
        if (m_pLangButton != nullptr)
        {
            ITfLangBarItemMgr* pLangBarMgr = nullptr;
            if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfLangBarItemMgr,
                                                       (void**)&pLangBarMgr)))
            {
                pLangBarMgr->RemoveItem(m_pLangButton);
                pLangBarMgr->Release();
            }
            m_pLangButton->Release();
            m_pLangButton = nullptr;
        }

        m_pThreadMgr->Release();
        m_pThreadMgr = nullptr;
    }

    ClearComposition();
    ResetInputState();
    m_wnd.Destroy();
    return S_OK;
}

/*==============================================================================
 * ITfKeyEventSink —— 按键处理
 *
 * TSF 的习惯是先调 OnTestKeyDown 问"要不要这个键",要的话再调 OnKeyDown。
 * 但"不要"的键不会再进 OnKeyDown,所以 Shift 单击检测这类
 * "即使不吃键也要记录"的逻辑,两个阶段都要做(重复调用无副作用)。
 *============================================================================*/
STDMETHODIMP CTextService::OnSetFocus(BOOL fForeground)
{
    // 本输入法获得/失去前台输入焦点
    if (!fForeground)
        m_wnd.Hide();                        // 失去前台就把候选窗收起来
    return S_OK;
}

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten)
{
    if (pfEaten == nullptr)
        return E_POINTER;

    if (wParam == VK_SHIFT)
    {
        // 记录 Shift 按下(单击 Shift 用于切换中/英)
        if (!m_fShiftDown)
        {
            m_fShiftDown      = true;
            m_fShiftConsumed  = false;
            m_dwShiftDownTick = GetTickCount();
        }
        *pfEaten = FALSE;                    // 从不吞 Shift
        return S_OK;
    }
    m_fShiftConsumed = true;                 // 别的键都算"用掉了"这次 Shift

    bool eaten = ProcessKey(wParam, false);  // 只询问,不改状态
    if (m_pendingOp != FlushRequest::Op::None)
        RequestFlush(pic);                   // 个别"不吃键也要取消输入"的情况

    *pfEaten = eaten ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten)
{
    if (pfEaten == nullptr)
        return E_POINTER;

    if (wParam == VK_SHIFT)
    {
        if (!m_fShiftDown)
        {
            m_fShiftDown      = true;
            m_fShiftConsumed  = false;
            m_dwShiftDownTick = GetTickCount();
        }
        *pfEaten = FALSE;
        return S_OK;
    }
    m_fShiftConsumed = true;

    bool eaten = ProcessKey(wParam, true);   // 真正处理:改状态
    if (m_pendingOp != FlushRequest::Op::None)
        RequestFlush(pic);                   // 把新状态写进文档

    *pfEaten = eaten ? TRUE : FALSE;
    return S_OK;
}

/*==============================================================================
 * HandleShiftKeyUp —— Shift 松开:判断是不是"单击",是就切换中/英
 *
 * OnTestKeyUp 和 OnKeyUp 都调用这段逻辑。按 TSF 的规则,程序只有在 OnTestKeyUp
 * 回答"要这个键"之后才会再调 OnKeyUp;本输入法从不吞 Shift,所以按规则写的程序
 * (新版微信等)只会调 OnTestKeyUp。m_fShiftDown 保证无论来几次都只切换一次。
 *============================================================================*/
void CTextService::HandleShiftKeyUp(ITfContext* pic)
{
    if (!m_fShiftDown)                      // 已经处理过,不再切第二次
        return;

    // 单击 Shift(按下到松开没有按过别的键)= 切换中/英
    bool toggle = !m_fShiftConsumed &&
                  (GetTickCount() - m_dwShiftDownTick) < 400;
    m_fShiftDown = false;
    if (toggle)
        ToggleEnglishMode(pic);
}

STDMETHODIMP CTextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten)
{
    if (pfEaten == nullptr)
        return E_POINTER;
    *pfEaten = FALSE;

    if (wParam == VK_SHIFT)
        HandleShiftKeyUp(pic);
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM, BOOL* pfEaten)
{
    if (pfEaten == nullptr)
        return E_POINTER;
    *pfEaten = FALSE;

    // 和 OnTestKeyUp 共用同一段逻辑;先到的那次负责切换,后到的那次什么都不做
    if (wParam == VK_SHIFT)
        HandleShiftKeyUp(pic);
    return S_OK;
}

/*==============================================================================
 * ToggleEnglishMode —— 切换中/英文模式(Shift 单击 / 语言栏按钮 共用)
 *============================================================================*/
void CTextService::ToggleEnglishMode(ITfContext* pic)
{
    m_englishMode = !m_englishMode;

    // 切到英文时,若还有没上屏的字母,直接取消
    if (m_englishMode && !m_input.empty())
    {
        m_pendingOp = FlushRequest::Op::Cancel;
        RequestFlush(pic != nullptr ? pic : m_pCompositionCtx);
    }

    // 弹个"中"/"英"小提示
    RECT anchor = GetAnchorRect(pic != nullptr ? pic : m_pCompositionCtx, 0);
    m_wnd.ShowToast(m_englishMode ? L"英" : L"中", anchor);

    // 语言栏图标跟着换("中" <-> "英")
    if (m_pLangButton != nullptr)
        m_pLangButton->Refresh();
}

/*==============================================================================
 * OnModeButtonClick —— 语言栏(状态栏)按钮被单击
 *============================================================================*/
void CTextService::OnModeButtonClick()
{
    ToggleEnglishMode(m_pCompositionCtx);
}

/*==============================================================================
 * ShowStatusToast —— 在光标旁弹一个短暂提示(如"繁"/"简")
 *============================================================================*/
void CTextService::ShowStatusToast(const wchar_t* text)
{
    RECT anchor = GetAnchorRect(m_pCompositionCtx, 0);
    m_wnd.ShowToast(text, anchor);
}

// 没有注册过保留键,不需要处理
STDMETHODIMP CTextService::OnPreservedKey(ITfContext*, REFGUID, BOOL* pfEaten)
{
    if (pfEaten != nullptr)
        *pfEaten = FALSE;
    return S_OK;
}

/*==============================================================================
 * PartialRest —— 判断是不是"单字候选",是的话算出剩下要继续打的字母
 *
 * 查词时会把"输入开头几个音节"的单字也列进候选(见 Dictionary::Lookup),
 * 例如输入 neihou 时的 你(nei)/呢(nei)/泥(nei)。
 * 选这种候选只上屏那一个字,后面的字母(hou)要留在组合串里继续打。
 * 返回的是归一化小写字母(如 L"hou");不是单字候选就返回空,按整词上屏。
 *
 * 单字对应输入开头几个字母,由查词时记在候选的 inLen 里(DictEntry::inLen,见 Lookup 的 4b 段)。
 * 这里不拿词典拼写和输入比较:开了模糊音时两者可能不一样(如打 wan 出"还"waan),
 * 一比较就会误判成整词上屏,把剩下的字母丢掉。
 *============================================================================*/
 static std::wstring PartialRest(const std::wstring& input, const DictEntry& e)
{
    if (e.inLen == 0)
        return std::wstring();                 // 码比输入长或没有码(如打 nei 出的"你好"):整词上屏

    // 输入归一成小写字母(和 Dictionary::Lookup 的归一方式一致:' 不算字母)
    std::string norm;
    norm.reserve(input.size());
    for (wchar_t c : input)
    {
        if (c >= L'A' && c <= L'Z')
            c = c - L'A' + L'a';
        if (c >= L'a' && c <= L'z')
            norm.push_back((char)c);
    }

    if (e.inLen >= norm.size())
        return std::wstring();                 // 这个单字正好用完全部字母:整词上屏

    std::string rest = norm.substr(e.inLen);   // 剩下的字母继续打
    return std::wstring(rest.begin(), rest.end());
}

/*==============================================================================
 * ToFullWidth —— 半角转全角(用于"全角/半角"设置)
 *
 *   字母 ａ-ｚ/Ａ-Ｚ、数字 ０-９、空格(全角空格 U+3000)
 * 其它字符原样输出(中文候选本来就是全角,不用转)。
 *============================================================================*/
static std::wstring ToFullWidth(const std::wstring& text)
{
    std::wstring r;
    r.reserve(text.size());
    for (wchar_t c : text)
    {
        if (c == L' ')
            r.push_back(L'\x3000');                      // 全角空格
        else if (c >= L'0' && c <= L'9')
            r.push_back((wchar_t)(0xFF10 + (c - L'0'))); // ０-９
        else if (c >= L'A' && c <= L'Z')
            r.push_back((wchar_t)(0xFF21 + (c - L'A'))); // Ａ-Ｚ
        else if (c >= L'a' && c <= L'z')
            r.push_back((wchar_t)(0xFF41 + (c - L'a'))); // ａ-ｚ
        else
            r.push_back(c);
    }
    return r;
}

/*==============================================================================
 * ChinesePunct —— 中文模式的标点转换:半角标点键 -> 中文标点
 *
 * 只在"没在打拼音"的时候用(打字中途的标点照旧放行,见 ProcessKey);
 * 英文模式不经过这里(直接放行),所以英文模式下打的还是英文标点。
 * 返回空字符串表示"这个键不转换,照原样交给应用程序"。
 *
 * 参数 apply 与 ProcessKey 的含义一致:
 *   - false:OnTestKeyDown 的"探测"阶段,只回答能不能吃这个键,
 *           绝不能修改任何状态(否则引号方向会被推进两次);
 *   - true :OnKeyDown 的"正式处理"阶段,才真正翻转双引号方向并返回要上屏的标点。
 *============================================================================*/
static std::wstring ChinesePunct(WPARAM vk, bool apply)
{
    const bool shift = (GetKeyState(VK_SHIFT) < 0);
    static bool s_quoteOpen = true;           // 双引号 “ ” 交替

    if (shift)                                // 带 Shift 的那些
    {
        switch (vk)
        {
        case '1': return L"\xFF01";           // ！
        case '2': return L"\xFF20";           // ＠
        case '3': return L"\xFF03";           // ＃
        case '4': return L"\xFFE5";           // ￥
        case '5': return L"\xFF05";           // ％
        case '6': return L"\x2026\x2026";     // ……(省略号)
        case '7': return L"\xFF06";           // ＆
        case '8': return L"\xFF0A";           // ＊
        case '9': return L"\xFF08";           // （
        case '0': return L"\xFF09";           // ）
        case VK_OEM_COMMA:  return L"\x300A"; // 《
        case VK_OEM_PERIOD: return L"\x300B"; // 》
        case VK_OEM_1:      return L"\xFF1A"; // ：
        case VK_OEM_2:      return L"\xFF1F"; // ？
        case VK_OEM_4:      return L"\xFF5B"; // ｛
        case VK_OEM_5:      return L"\xFF5C"; // ｜
        case VK_OEM_6:      return L"\xFF5D"; // ｝
        case VK_OEM_MINUS:  return L"\x2014\x2014"; // ——(破折号)
        case VK_OEM_PLUS:   return L"\xFF0B"; // ＋
        case VK_OEM_7:                        // " -> 先“ 后”（只在正式处理时翻转）
            if (apply)
            {
                s_quoteOpen = !s_quoteOpen;
                return s_quoteOpen ? L"\x201D" : L"\x201C";
            }
            // 探测阶段:返回非空即可（调用方只用它判断"吃不吃键"），
            // 不能改 s_quoteOpen，否则 OnTestKeyDown + OnKeyDown 会翻两次，
            // 实际提交的引号就永远是同一个方向。
            return L"\x201C";
        }
        return std::wstring();
    }

    switch (vk)                               // 不带 Shift 的
    {
    case VK_OEM_COMMA:  return L"\xFF0C";     // ，
    case VK_OEM_PERIOD: return L"\x3002";     // 。
    case VK_OEM_1:      return L"\xFF1B";     // ；
    case VK_OEM_2:      return L"\xFF0F";     // ／
    case VK_OEM_4:      return L"\x3010";     // 【
    case VK_OEM_5:      return L"\x3001";     // 、
    case VK_OEM_6:      return L"\x3011";     // 】
    case VK_OEM_MINUS:  return L"\xFF0D";     // －
    case VK_OEM_PLUS:   return L"\xFF1D";     // ＝
    }
    return std::wstring();
}

/*==============================================================================
 * ProcessKey —— 具体按键逻辑
 *
 * 参数 apply=false 只回答"要不要吃这个键";apply=true 才真正修改状态。
 * 返回 true 表示吃掉这个键(不给应用程序)。
 *============================================================================*/
bool CTextService::ProcessKey(WPARAM vk, bool apply)
{
    const bool composing = !m_input.empty();

    // ---- Ctrl/Alt 组合键 = 应用程序快捷键:一律放行 ----
    // 以前只在"正在输入"时才放行:没在打拼音时按 Ctrl+C / Ctrl+V,字母 c/v
    // 会被当成粤拼吃进组合串,复制粘贴因此完全失效(英文+全角模式下还会
    // 上屏一个全角字母)。现在不管在不在输入,带 Ctrl/Alt 的键都直接交给程序;
    // 如果还有没上屏的拼音,先取消,免得组合串挡住程序的快捷键。
    const bool ctrlOrAlt = (GetKeyState(VK_CONTROL) < 0) || (GetKeyState(VK_MENU) < 0);
    if (ctrlOrAlt)
    {
        // 只按 Ctrl/Alt 本身不算快捷键:不打断正在打的拼音
        // (以前按一下 Ctrl 就把组合串取消了,再按 C 又变成新的拼音输入)
        const bool onlyModifier = (vk == VK_CONTROL || vk == VK_LCONTROL ||
                                   vk == VK_RCONTROL || vk == VK_MENU ||
                                   vk == VK_LMENU || vk == VK_RMENU);
        if (composing && !onlyModifier)
            m_pendingOp = FlushRequest::Op::Cancel;
        return false;
    }

    // ---- CapsLock:按大写英文处理(和微软拼音的习惯一致) ----
    // CapsLock 键本身放行,由系统切换状态;正在打的拼音先取消,免得大写
    // 字母被粘到组合串后面。打开 CapsLock 后,字母不再进粤拼组合串,
    // 直接放行给程序,由系统按锁定状态输出 A-Z。
    if (vk == VK_CAPITAL)
    {
        if (composing)
            m_pendingOp = FlushRequest::Op::Cancel;
        return false;
    }
    if ((GetKeyState(VK_CAPITAL) & 1) != 0 && vk >= 'A' && vk <= 'Z')
    {
        if (composing)
            m_pendingOp = FlushRequest::Op::Cancel;
        return false;
    }

    // ---- 英文模式 ----
    if (m_englishMode)
    {
        // 全角模式下:字母/数字/空格由输入法转成全角再上屏;半角则照旧放行
        if (Settings::FullWidth() &&
            ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == VK_SPACE))
        {
            if (apply)
            {
                // 字母按实际 Shift 状态决定大小写(没按 Shift 就转小写)
                wchar_t c = (wchar_t)vk;
                if (c >= L'A' && c <= L'Z' && !(GetKeyState(VK_SHIFT) < 0))
                    c = c - L'A' + L'a';
                m_commitText = ToFullWidth(std::wstring(1, c));
                m_restInput.clear();
                m_pendingOp = FlushRequest::Op::Commit;
            }
            return true;
        }
        return false;
    }

    // ---- 标点符号:中文模式下转换成中文标点(英文模式在上面已放行) ----
    // 只在"没在打拼音"时转换;打拼音中途按标点照旧放行(不打断输入)。
    if (!composing)
    {
        const std::wstring punct = ChinesePunct(vk, apply);
        if (!punct.empty())
        {
            if (apply)
            {
                m_commitText = punct;
                m_restInput.clear();
                m_pendingOp = FlushRequest::Op::Commit;
            }
            return true;
        }
    }

    // ---- 字母键:开始/继续输入粤拼 ----
    if (vk >= 'A' && vk <= 'Z')
    {
        if (apply)
        {
            m_input.push_back((wchar_t)(vk - 'A' + L'a'));
            DoLookup();
            m_pendingOp = FlushRequest::Op::Update;
        }
        return true;
    }

    // ---- 撇号键('):音节分隔符,显示但不参与匹配 ----
    if (vk == VK_OEM_7)
    {
        if (!composing)
            return false;                   // 没在输入时照常给程序
        if (apply)
        {
            m_input.push_back(L'\'');
            m_pendingOp = FlushRequest::Op::Update;
        }
        return true;
    }

    // ---- 还没开始输入:其它键(空格/数字/回车...)一律放行 ----
    if (!composing)
        return false;

    // ==================== 以下是"正在输入"时的按键 ====================
    switch (vk)
    {
    case VK_SPACE:                           // 空格:上屏高亮候选
    case VK_RETURN:                          // 回车:原样上屏字母(当英文用)
        if (apply)
        {
            if (vk == VK_SPACE && m_cands && !m_cands->empty())
            {
                const DictEntry& chosen = (*m_cands)[m_sel];
                m_commitText = chosen.word;
                m_restInput  = PartialRest(m_input, chosen);  // 单字候选:剩下字母继续打
                LearnChoice(m_commitText, chosen.key, chosen.inLen, chosen.pinyin);        // 记忆:记住用户选了这个词
            }
            else
            {
                // 原样上屏字母(不记忆);全角模式下转成全角(ａｂｃ)
                m_commitText = Settings::FullWidth() ? ToFullWidth(m_input) : m_input;
                m_restInput.clear();
            }
            m_pendingOp = FlushRequest::Op::Commit;
        }
        return true;

    case VK_ESCAPE:                          // Esc:放弃本次输入
        if (apply)
            m_pendingOp = FlushRequest::Op::Cancel;
        return true;

    case VK_BACK:                            // 退格:删掉一个字母
        if (apply)
        {
            m_input.pop_back();
            if (m_input.empty())
                m_pendingOp = FlushRequest::Op::Cancel;
            else
            {
                DoLookup();
                m_pendingOp = FlushRequest::Op::Update;
            }
        }
        return true;

    case VK_DOWN:                            // 下一个候选
    case VK_TAB:
        if (apply && m_cands && m_sel + 1 < m_cands->size())
        {
            ++m_sel;
            m_pendingOp = FlushRequest::Op::Update;
        }
        return true;

    case VK_UP:                              // 上一个候选
        if (apply && m_sel > 0)
        {
            --m_sel;
            m_pendingOp = FlushRequest::Op::Update;
        }
        return true;

    case VK_NEXT:                            // 下一页
    case VK_RIGHT:
        if (apply && m_cands && !m_cands->empty())
        {
            const size_t pageSize = (size_t)Settings::CandidatesPerPage();
            size_t n = m_cands->size();
            m_sel = (m_sel + pageSize < n) ? m_sel + pageSize : n - 1;
            m_pendingOp = FlushRequest::Op::Update;
        }
        return true;

    case VK_PRIOR:                           // 上一页
    case VK_LEFT:
        if (apply)
        {
            const size_t pageSize = (size_t)Settings::CandidatesPerPage();
            m_sel = (m_sel > pageSize) ? m_sel - pageSize : 0;
            m_pendingOp = FlushRequest::Op::Update;
        }
        return true;

    default:
        break;
    }

    // ---- 数字键 1-9:选中当前页第 n 个候选 ----
    if (vk >= '1' && vk <= '9')
    {
        if (apply && m_cands)
        {
            // 候选个数可在"JyutIME 设置"里改(1~9),按住设置为准
            const size_t pageSize = (size_t)Settings::CandidatesPerPage();
            size_t slot = (size_t)(vk - '1');              // 当前页里第几个
            size_t idx  = (m_sel / pageSize) * pageSize + slot;
            if (slot < pageSize && idx < m_cands->size())  // 必须落在当前页内
            {
                const DictEntry& chosen = (*m_cands)[idx];
                m_sel        = idx;
                m_commitText = chosen.word;
                m_restInput  = PartialRest(m_input, chosen);  // 单字候选:剩下字母继续打
                LearnChoice(m_commitText, chosen.key, chosen.inLen, chosen.pinyin);        // 记忆:记住用户选了这个词
                m_pendingOp  = FlushRequest::Op::Commit;
            }
            // 超出当前页范围:吞掉键,什么都不做
        }
        return true;
    }

    // ---- 其它键(功能键等):放行,输入状态保持不变 ----
    return false;
}

/*==============================================================================
 * DoLookup —— 查词典,更新候选
 *============================================================================*/
void CTextService::DoLookup()
{
    auto cands = std::make_shared<std::vector<DictEntry>>();
    Dictionary::Instance().EnsureLoaded();      // 第一次会同步加载(通常已预热)
    Dictionary::Instance().Lookup(m_input.c_str(), *cands, JYUTIME_MAX_CANDS);
    m_cands = std::move(cands);
    m_sel   = 0;
}

/*==============================================================================
 * RequestFlush —— 把当前状态写进文档(通过编辑会话)
 *
 * TSF 规定:只有在"编辑会话"(拿到编辑锁)里才能改文档。
 * 优先请求同步执行;程序正在模态/锁定时改排异步,稍后自动执行。
 *============================================================================*/
void CTextService::RequestFlush(ITfContext* pic)
{
    if (pic == nullptr || m_pendingOp == FlushRequest::Op::None)
        return;

    // 把这次要做的事做成"快照"放进编辑会话,
    // 这样即使异步执行也不会丢失或错乱
    CEditSession* es = new (std::nothrow) CEditSession(this);
    if (es == nullptr)
    {
        m_pendingOp = FlushRequest::Op::None;
        return;
    }

    es->req.op    = m_pendingOp;
    es->req.text  = (m_pendingOp == FlushRequest::Op::Commit) ? m_commitText : m_input;
    es->req.rest  = m_restInput;
    es->req.cands = m_cands;
    es->req.sel   = m_sel;
    es->req.pCtx  = pic;
    pic->AddRef();
    m_pendingOp = FlushRequest::Op::None;

    HRESULT hrSession = S_OK;
    HRESULT hr = pic->RequestEditSession(m_tid, es,
                                         TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
    if (FAILED(hr) || FAILED(hrSession))
    {
        // 同步没拿到锁 -> 排队异步执行(TSF 稍后回调 DoEditSession)
        pic->RequestEditSession(m_tid, es,
                                TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
    }

    es->Release();       // TSF 若还在排队会自行 AddRef
}

/*==============================================================================
 * CEditSession::DoEditSession —— TSF 拿到编辑锁后的回调
 *============================================================================*/
STDMETHODIMP CTextService::CEditSession::DoEditSession(TfEditCookie ec)
{
    return m_pSvc->FlushState(ec, req);
}

/*==============================================================================
 * FlushState —— 真正修改文档内容(必须在编辑会话里调用)
 *============================================================================*/
HRESULT CTextService::FlushState(TfEditCookie ec, const FlushRequest& req)
{
    switch (req.op)
    {
    case FlushRequest::Op::Update:
        // 更新组合串文本 + 光标跟到末尾 + 刷新候选窗
        if (req.text.empty())
            return S_OK;
        if (FAILED(EnsureComposition(ec, req.pCtx)))
            return E_FAIL;
        SetCompositionText(ec, req.text);
        MoveCaretToEnd(ec, req.pCtx);
        ShowCandidateWindow(ec, req);
        break;

    case FlushRequest::Op::Commit:
        // 组合串替换成选中的词,结束组合 -> 文字正式进入文档。
        // (英文模式下的全角字符没有组合串:这里临时建一个,写上再立刻结束)
        if (SUCCEEDED(EnsureComposition(ec, req.pCtx)))
        {
            SetCompositionText(ec, req.text);
            MoveCaretToEnd(ec, req.pCtx);          // 光标留在上屏文字后面
            m_pComposition->EndComposition(ec);
            ClearComposition();
        }
        ResetInputState();
        m_wnd.Hide();

        // 选的是"单字候选"(只对应输入开头一两个音节):把剩下的字母接着打。
        // 例:打 neihou 选"你" -> 上屏"你",组合串里剩下 "hou",可以继续选"好"。
        if (!req.rest.empty())
        {
            m_input = req.rest;
            DoLookup();                            // 用剩下的字母重新查词
            if (SUCCEEDED(EnsureComposition(ec, req.pCtx)))
            {
                SetCompositionText(ec, m_input);
                MoveCaretToEnd(ec, req.pCtx);

                FlushRequest upd;                  // 按"更新"刷新候选窗
                upd.op    = FlushRequest::Op::Update;
                upd.text  = m_input;
                upd.cands = m_cands;
                upd.sel   = m_sel;
                upd.pCtx  = req.pCtx;
                ShowCandidateWindow(ec, upd);
            }
        }
        break;

    case FlushRequest::Op::Cancel:
        // 清空组合串并结束组合
        if (m_pComposition != nullptr)
        {
            SetCompositionText(ec, L"");
            m_pComposition->EndComposition(ec);
            ClearComposition();
        }
        ResetInputState();
        m_wnd.Hide();
        break;

    default:
        break;
    }
    return S_OK;
}

/*==============================================================================
 * EnsureComposition —— 必要时开始一个"组合串"
 *
 * 组合串(composition)就是文档里那段带下划线、还没定稿的文本。
 *============================================================================*/
HRESULT CTextService::EnsureComposition(TfEditCookie ec, ITfContext* pic)
{
    if (m_pComposition != nullptr)
        return S_OK;                       // 已经有了
    if (pic == nullptr)
        return E_INVALIDARG;

    // 在插入点处取一个空范围
    ITfInsertAtSelection* pInsert = nullptr;
    HRESULT hr = pic->QueryInterface(IID_ITfInsertAtSelection, (void**)&pInsert);
    if (FAILED(hr))
        return hr;

    ITfRange* pRange = nullptr;
    hr = pInsert->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, &pRange);
    pInsert->Release();
    if (FAILED(hr) || pRange == nullptr)
        return FAILED(hr) ? hr : E_FAIL;

    // 用这个范围开始组合
    ITfContextComposition* pCtxComp = nullptr;
    hr = pic->QueryInterface(IID_ITfContextComposition, (void**)&pCtxComp);
    if (SUCCEEDED(hr))
    {
        hr = pCtxComp->StartComposition(ec, pRange, this, &m_pComposition);
        pCtxComp->Release();
    }
    pRange->Release();

    if (SUCCEEDED(hr) && m_pComposition != nullptr)
    {
        m_pCompositionCtx = pic;
        m_pCompositionCtx->AddRef();
    }
    return hr;
}

/*==============================================================================
 * SetCompositionText —— 修改组合串内容
 *============================================================================*/
HRESULT CTextService::SetCompositionText(TfEditCookie ec, const std::wstring& text)
{
    if (m_pComposition == nullptr)
        return S_FALSE;

    ITfRange* pRange = nullptr;
    HRESULT hr = m_pComposition->GetRange(&pRange);
    if (FAILED(hr) || pRange == nullptr)
        return FAILED(hr) ? hr : E_FAIL;

    hr = pRange->SetText(ec, 0, text.c_str(), (LONG)text.size());
    pRange->Release();
    return hr;
}

/*==============================================================================
 * MoveCaretToEnd —— 把光标(选区)移到组合串/文字的末尾
 *
 * 很重要的一小步:只改文本不移选区的话,不少程序(尤其浏览器内核的编辑框)
 * 的光标会一直停在组合串开头,打出来的字全堆在光标右边、光标永远在最左边,
 * 没法正常打字。把折叠的空选区挪到文本末尾,光标就跟在字后面了。
 *============================================================================*/
HRESULT CTextService::MoveCaretToEnd(TfEditCookie ec, ITfContext* pic)
{
    if (m_pComposition == nullptr || pic == nullptr)
        return S_FALSE;

    ITfRange* pRange = nullptr;
    HRESULT hr = m_pComposition->GetRange(&pRange);
    if (FAILED(hr) || pRange == nullptr)
        return FAILED(hr) ? hr : E_FAIL;

    // 克隆出末尾的空范围 = 光标该在的位置
    ITfRange* pCaret = nullptr;
    hr = pRange->Clone(&pCaret);
    if (SUCCEEDED(hr) && pCaret != nullptr)
    {
        pCaret->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel = {};
        sel.range = pCaret;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        pic->SetSelection(ec, 1, &sel);
        pCaret->Release();
    }

    pRange->Release();
    return hr;
}

/*==============================================================================
 * ClearComposition / ResetInputState —— 清理状态
 *============================================================================*/
void CTextService::ClearComposition()
{
    if (m_pComposition != nullptr)
    {
        m_pComposition->Release();
        m_pComposition = nullptr;
    }
    if (m_pCompositionCtx != nullptr)
    {
        m_pCompositionCtx->Release();
        m_pCompositionCtx = nullptr;
    }
}

void CTextService::ResetInputState()
{
    m_input.clear();
    m_commitText.clear();
    m_restInput.clear();
    m_cands.reset();
    m_sel = 0;
    m_pendingOp = FlushRequest::Op::None;
}

/*==============================================================================
 * ShowCandidateWindow —— 显示/更新候选窗
 *============================================================================*/
void CTextService::ShowCandidateWindow(TfEditCookie ec, const FlushRequest& req)
{
    if (!req.cands || req.cands->empty())
    {
        m_wnd.Hide();
        return;
    }

    // 把候选词条文本和完整拼音交给窗口(拼音显不显示由窗口按设置决定)
    std::vector<std::wstring> texts, pinyins;
    texts.reserve(req.cands->size());
    pinyins.reserve(req.cands->size());
    for (const DictEntry& e : *req.cands)
    {
        texts.push_back(e.word);
        pinyins.push_back(e.pinyin);
    }

    RECT anchor = GetAnchorRect(req.pCtx, ec);
    m_wnd.Show(texts, pinyins, req.sel, Settings::CandidatesPerPage(), anchor);
}

/*==============================================================================
 * GetAnchorRect —— 求候选窗的锚点(屏幕坐标)
 *
 * 优先问应用程序"这段文字画在哪"(最准);
 * 拿不到就用系统光标位置,再不行用鼠标位置。
 *============================================================================*/
RECT CTextService::GetAnchorRect(ITfContext* pic, TfEditCookie ec)
{
    RECT rc = { 0, 0, 0, 0 };

    // 1) 应用程序给出的文字位置
    if (pic != nullptr && ec != 0)
    {
        ITfContextView* pView = nullptr;
        if (SUCCEEDED(pic->GetActiveView(&pView)) && pView != nullptr)
        {
            ITfRange* pRange = nullptr;
            if (m_pComposition != nullptr &&
                SUCCEEDED(m_pComposition->GetRange(&pRange)) && pRange != nullptr)
            {
                BOOL clipped = FALSE;
                if (SUCCEEDED(pView->GetTextExt(ec, pRange, &rc, &clipped)) &&
                    !IsRectEmpty(&rc))
                {
                    pRange->Release();
                    pView->Release();
                    return rc;
                }
                pRange->Release();
            }
            pView->Release();
        }
    }

    // 2) 系统光标(插入点)位置
    HWND hwndFg = GetForegroundWindow();
    GUITHREADINFO gi = { sizeof(gi) };
    DWORD tidFg = (hwndFg != nullptr) ? GetWindowThreadProcessId(hwndFg, nullptr) : 0;
    if (tidFg != 0 && GetGUIThreadInfo(tidFg, &gi))
    {
        if (gi.hwndCaret != nullptr)
        {
            RECT r = gi.rcCaret;
            MapWindowPoints(gi.hwndCaret, nullptr, (POINT*)&r, 2);
            if (!IsRectEmpty(&r))
                return r;
            POINT pt = { 0, 0 };
            ClientToScreen(gi.hwndCaret, &pt);
            rc = { pt.x, pt.y, pt.x, pt.y };
            return rc;
        }
        if (gi.hwndFocus != nullptr)
        {
            POINT pt = { 0, 0 };
            ClientToScreen(gi.hwndFocus, &pt);
            rc = { pt.x, pt.y, pt.x, pt.y };
            return rc;
        }
    }

    // 3) 鼠标位置兜底
    POINT pt = { 0, 0 };
    GetCursorPos(&pt);
    rc = { pt.x, pt.y, pt.x, pt.y };
    return rc;
}

/*==============================================================================
 * LearnChoice —— 记忆:用户用"当前输入的拼音"上屏了这个词
 *
 * 做两件事(数据存在 HKCU,实现见 Memory.h):
 *   1) 自动调频:记一次次数;下次打同样的拼音,这个词排到候选最前;
 *   2) 用户造词:3 秒内连续上屏的词连起来当新词学下来
 *      (如逐字上屏"范""小""勤"后,以后打整句拼音就能出"范小勤")。
 *============================================================================*/
void CTextService::LearnChoice(const std::wstring& word, const std::string& givenKey,
                               size_t typedLen, const std::wstring& pinyin)
{
    // 当前输入归一成小写字母(去掉 ' 分隔符)
    std::string norm;
    norm.reserve(m_input.size());
    for (wchar_t c : m_input)
    {
        if (c >= L'A' && c <= L'Z')
            c = c - L'A' + L'a';
        if (c >= L'a' && c <= L'z')
            norm.push_back((char)c);
    }

    // 输入键(存进记忆、下次查找用的键),按优先级:
    //   1) 候选对应输入开头的几个字母(typedLen > 0,见 PartialRest):照"实际打的字母"记。
    //      开了模糊音时它和词典拼写可能不一样(打 wan 选"还",词典拼写是 waan),
    //      照打的原样记,下次照原样打就能精确命中。单字候选只记它用掉的那几个字母
    //      (打 neihou 选"你"记成 nei -> 你,而不是 neihou -> 你);
    //   2) 候选的码比输入长(如打 nei 选"你好"):记词的全码 neihou -> 你好,以后打全码时提前;
    //   3) 没有码的候选(句子候选):记全部输入。
    std::string key;
    if (typedLen > 0 && typedLen <= norm.size())
        key = norm.substr(0, typedLen);
    else if (!givenKey.empty())
        key = givenKey;
    else
        key = norm;

    if (key.empty() || word.empty())
        return;

    Memory::Add(key, word, pinyin);          // 1) 单词调频(连同完整拼音存下来)

    // 2) 连续上屏的词连成"用户造词"(3 秒内;拼音连起来不超过 24 字母)。
    //    完整拼音也跟着连起来(词与词之间加空格),这样候选窗里显示用户造词时
    //    也有正确读音,不用再猜(如 "我"+"哋" -> "我哋",拼音 "ngo5 dei6")。
    DWORD now = GetTickCount();
    if (!m_chainKey.empty() && (now - m_chainTick) < 3000 &&
        m_chainKey.size() + key.size() <= 24)
    {
        m_chainKey  += key;
        m_chainWord += word;
        if (!pinyin.empty())
        {
            if (!m_chainPinyin.empty())
                m_chainPinyin.push_back(L' ');
            m_chainPinyin += pinyin;
        }
        Memory::Add(m_chainKey, m_chainWord, m_chainPinyin);
    }
    else
    {
        m_chainKey  = key;                   // 链断了:从这个词重新开始
        m_chainWord = word;
        m_chainPinyin = pinyin;
    }
    m_chainTick = now;
}

/*==============================================================================
 * 候选窗鼠标点击 -> 上屏
 *============================================================================*/
void CTextService::OnCandidateClicked(size_t index)
{
    if (!m_cands || index >= m_cands->size())
        return;

    const DictEntry& chosen = (*m_cands)[index];
    m_sel        = index;
    m_commitText = chosen.word;
    m_restInput  = PartialRest(m_input, chosen);  // 单字候选:剩下字母继续打
    LearnChoice(m_commitText, chosen.key, chosen.inLen, chosen.pinyin);        // 记忆:记住用户选了这个词
    m_pendingOp  = FlushRequest::Op::Commit;
    RequestFlush(m_pCompositionCtx);
}

/*==============================================================================
 * ITfThreadMgrEventSink —— 焦点切换等
 *============================================================================*/
STDMETHODIMP CTextService::OnInitDocumentMgr(ITfDocumentMgr*)
{
    return S_OK;
}

STDMETHODIMP CTextService::OnUninitDocumentMgr(ITfDocumentMgr*)
{
    return S_OK;
}

STDMETHODIMP CTextService::OnSetFocus(ITfDocumentMgr* pdimFocus,
                                      ITfDocumentMgr* pdimPrevFocus)
{
    // 换了文档就先把候选窗收起来(组合串由 OnCompositionTerminated 清理)
    if (pdimFocus != pdimPrevFocus)
        m_wnd.Hide();
    return S_OK;
}

STDMETHODIMP CTextService::OnPushContext(ITfContext*)
{
    return S_OK;
}

STDMETHODIMP CTextService::OnPopContext(ITfContext*)
{
    return S_OK;
}

/*==============================================================================
 * ITfCompositionSink —— 组合串被程序强行终止(如用户点了别处)
 *============================================================================*/
STDMETHODIMP CTextService::OnCompositionTerminated(TfEditCookie /*ecWrite*/,
                                                   ITfComposition* pComposition)
{
    if (pComposition == m_pComposition)
    {
        ClearComposition();
        ResetInputState();
        m_wnd.Hide();
    }
    return S_OK;
}

/*==============================================================================
 * ITfDisplayAttributeProvider —— 提供组合串的显示属性
 *============================================================================*/
STDMETHODIMP CTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum)
{
    if (ppEnum == nullptr)
        return E_POINTER;
    *ppEnum = new (std::nothrow) CEnumDisplayAttributeInfo();
    return (*ppEnum != nullptr) ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CTextService::GetDisplayAttributeInfo(REFGUID rguid,
                                                   ITfDisplayAttributeInfo** ppInfo)
{
    if (ppInfo == nullptr)
        return E_POINTER;
    if (rguid != GUID_DISPLAY_ATTRIBUTE_INPUT)
    {
        *ppInfo = nullptr;
        return E_INVALIDARG;
    }
    *ppInfo = new (std::nothrow) CDisplayAttributeInfo();
    return (*ppInfo != nullptr) ? S_OK : E_OUTOFMEMORY;
}
