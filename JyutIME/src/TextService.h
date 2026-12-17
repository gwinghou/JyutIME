/*==============================================================================
 * TextService.h —— JyutIME 的 TSF 文本服务(输入法本体)
 *
 * 实现的接口:
 *   ITfTextInputProcessorEx : TSF 创建/激活输入法
 *   ITfKeyEventSink         : 接收按键(输入法的核心入口)
 *   ITfThreadMgrEventSink   : 感知焦点切换(及时收起候选窗)
 *   ITfCompositionSink      : 感知组合串被程序强行终止
 *   ITfDisplayAttributeProvider : 提供组合串的显示属性(下划线)
 *
 * 工作原理(简化):
 *   1) 用户按字母键 -> m_input 记下粤拼字母,查词典得到候选;
 *   2) 通过"编辑会话"(ITfEditSession)把 m_input 写进程序文档(组合串),
 *      程序就会像普通输入法那样给这段字母画下划线;
 *   3) 候选窗显示候选;按空格/数字上屏 -> 把组合串替换成选中的词,
 *      调 EndComposition 结束组合。
 *============================================================================*/

#pragma once

#include <windows.h>
#include <msctf.h>

#include <memory>
#include <string>
#include <vector>

#include "CandidateWindow.h"
#include "Dictionary.h"

class CLangBarButton;      // 语言栏上的中/英切换按钮(实现在 LangBarButton.h)

class CTextService : public ITfTextInputProcessorEx,
                     public ITfKeyEventSink,
                     public ITfThreadMgrEventSink,
                     public ITfCompositionSink,
                     public ITfDisplayAttributeProvider
{
public:
    CTextService();
    ~CTextService();

    // ---------------- IUnknown ----------------
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ---------------- ITfTextInputProcessor / Ex ----------------
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) override;
    STDMETHODIMP Deactivate() override;

    // ---------------- ITfKeyEventSink ----------------
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam,
                               BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam,
                             BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam,
                           BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam,
                         BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ---------------- ITfThreadMgrEventSink ----------------
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus,
                            ITfDocumentMgr* pdimPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // ---------------- ITfCompositionSink ----------------
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite,
                                         ITfComposition* pComposition) override;

    // ---------------- ITfDisplayAttributeProvider ----------------
    STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID rguid,
                                         ITfDisplayAttributeInfo** ppInfo) override;

    // ---------------- 语言栏按钮/中英状态 ----------------
    void OnModeButtonClick();             // 语言栏按钮被单击 -> 切换中/英
    void ShowStatusToast(const wchar_t* text); // 在光标旁弹一个短暂提示
    bool IsEnglishMode() const { return m_englishMode; }

private:
    /*---------------------------------------------------------------------------
     * 一次"写文档"操作的快照。
     * 快照的目的是:即使编辑会话被排队异步执行,也不会丢失/错乱操作内容。
     *-------------------------------------------------------------------------*/
    struct FlushRequest
    {
        enum class Op { None, Update, Commit, Cancel };

        Op   op   = Op::None;
        std::wstring text;                 // Update:组合文本;Commit:上屏文本
        std::wstring rest;                 // Commit:选了单字候选时,剩下要继续打的字母
        std::shared_ptr<const std::vector<DictEntry>> cands; // 当时候选快照
        size_t sel = 0;                    // 当时高亮下标
        ITfContext* pCtx = nullptr;        // 目标文档(AddRef)
    };

    /*---------------------------------------------------------------------------
     * 编辑会话:TSF 在持有"编辑锁"时回调 DoEditSession,
     * 只有在这里才允许修改文档内容。
     *-------------------------------------------------------------------------*/
    class CEditSession : public ITfEditSession
    {
    public:
        explicit CEditSession(CTextService* pSvc) : m_pSvc(pSvc) { m_pSvc->AddRef(); }
        ~CEditSession() { if (req.pCtx) req.pCtx->Release(); m_pSvc->Release(); }

        STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override
        {
            if (ppvObj == nullptr) return E_POINTER;
            if (riid == IID_IUnknown || riid == IID_ITfEditSession)
            {
                *ppvObj = this;
                AddRef();
                return S_OK;
            }
            *ppvObj = nullptr;
            return E_NOINTERFACE;
        }
        STDMETHODIMP_(ULONG) AddRef() override
        {
            return (ULONG)InterlockedIncrement(&m_ref);
        }
        STDMETHODIMP_(ULONG) Release() override
        {
            ULONG r = (ULONG)InterlockedDecrement(&m_ref);
            if (r == 0) delete this;
            return r;
        }
        STDMETHODIMP DoEditSession(TfEditCookie ec) override;

        FlushRequest req;                  // 本次要执行的操作快照

    private:
        LONG m_ref = 1;
        CTextService* m_pSvc;
    };

    // ---------------- 内部工具 ----------------
    bool ProcessKey(WPARAM vk, bool apply);   // 按键处理;apply=false 仅询问不改变状态
    void HandleShiftKeyUp(ITfContext* pic);    // Shift 松开:判断是不是"单击",OnTestKeyUp/OnKeyUp 共用
    void ToggleEnglishMode(ITfContext* pic);  // 切换中/英(Shift 单击/语言栏按钮共用)
    void DoLookup();                          // 根据 m_input 查词典
    void LearnChoice(const std::wstring& word,
                     const std::string& key = std::string(),
                     size_t typedLen = 0,
                     const std::wstring& pinyin = std::wstring()); // 记忆:记住用户选了这个词(连同完整拼音)
    void RequestFlush(ITfContext* pic);       // 请求一次编辑会话
    HRESULT FlushState(TfEditCookie ec, const FlushRequest& req); // 真正写文档
    HRESULT EnsureComposition(TfEditCookie ec, ITfContext* pic); // 开始组合
    HRESULT SetCompositionText(TfEditCookie ec, const std::wstring& text);
    HRESULT MoveCaretToEnd(TfEditCookie ec, ITfContext* pic); // 光标跟到文本末尾
    void ClearComposition();                  // 释放组合对象
    void ResetInputState();                   // 清空输入状态
    void ShowCandidateWindow(TfEditCookie ec, const FlushRequest& req);
    RECT GetAnchorRect(ITfContext* pic, TfEditCookie ec); // 候选窗锚点(屏幕坐标)

    void OnCandidateClicked(size_t index);    // 候选窗鼠标点击

    // ---------------- 状态 ----------------
    LONG m_ref = 1;

    ITfThreadMgr*  m_pThreadMgr = nullptr;    // TSF 线程管理器
    TfClientId     m_tid = TF_CLIENTID_NULL;  // 本输入法的客户端 ID
    DWORD          m_dwThreadMgrCookie = TF_INVALID_COOKIE;

    ITfComposition* m_pComposition = nullptr; // 当前组合串
    ITfContext*     m_pCompositionCtx = nullptr; // 组合串所在文档

    std::wstring  m_input;                    // 正在输入的粤拼字母,如 L"neihou"
    std::shared_ptr<const std::vector<DictEntry>> m_cands; // 当前候选
    size_t        m_sel = 0;                  // 高亮候选下标
    std::wstring  m_commitText;               // 待上屏文本
    std::wstring  m_restInput;                // 单字候选上屏后,剩下要继续打的字母

    // 记忆:最近连续上屏的拼音和词(3 秒内连成"用户造词",见 LearnChoice)
    std::string   m_chainKey;
    std::wstring  m_chainWord;
    std::wstring  m_chainPinyin;              // 连起来那个词各字的完整拼音(候选窗显示用)
    DWORD         m_chainTick = 0;
    FlushRequest::Op m_pendingOp = FlushRequest::Op::None; // 待写入文档的操作

    bool          m_englishMode = false;      // 中/英模式(false = 中文)

    // Shift 单击切换中/英的检测
    bool   m_fShiftDown = false;
    bool   m_fShiftConsumed = false;
    DWORD  m_dwShiftDownTick = 0;

    CandidateWindow m_wnd;                    // 候选窗
    CLangBarButton* m_pLangButton = nullptr;  // 语言栏中/英切换按钮
};
