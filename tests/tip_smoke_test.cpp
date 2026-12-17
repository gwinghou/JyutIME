/*==============================================================================
 * tests/tip_smoke_test.cpp —— JyutIME 端到端冒烟测试
 *
 * 做三件事:
 *   A) 不经注册表,直接加载 JyutIME.dll 创建输入法对象,
 *      在真实的 TSF 文档上下文里模拟按键,检查最终上屏的文字;
 *   B) 调用 DllRegisterServer 注册,验证:
 *        - COM 能按注册表创建输入法对象;
 *        - TSF 能发现语言配置文件(区分 HKLM/HKCU 注册是否有效);
 *        - 候选窗"显示完整拼音"选项(窗口变宽);
 *   C) 报告结果。
 *
 * 编译(在 VS2019 开发者命令行里):
 *   cl /EHsc /utf-8 tip_smoke_test.cpp /Fe:tip_smoke_test.exe ^
 *      /link ole32.lib oleaut32.lib uuid.lib user32.lib advapi32.lib
 *============================================================================*/

#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>          // 语言栏接口(ITfLangBarItemMgr 等)
#include <ctffunc.h>         // GUID_LBI_INPUTMODE(输入模式按钮专用 GUID)
#include <stdio.h>
#include <fcntl.h>
#include <io.h>

#include <string>

// initguid.h 让下面 Guids.h 里的 DEFINE_GUID 生成"真正的定义",
// 这样测试程序不需要链接 JyutIME 的 obj 文件也能用这些 GUID。
#include <initguid.h>
#include "../JyutIME/src/Guids.h"
#include "../JyutIME/src/Settings.h"
#include "../JyutIME/src/LangBarButton.h"   // 右键菜单命令 ID
#include "../JyutIME/src/Memory.h"

static int g_fail = 0;

static void Check(bool ok, const wchar_t* what)
{
    wprintf(L"  [%ls] %ls\n", ok ? L" OK " : L"FAIL", what);
    if (!ok) ++g_fail;
}

/*---------------------------------------------------------------------------
 * 读取整个文档文本的编辑会话
 *-------------------------------------------------------------------------*/
class CReadTextSession : public ITfEditSession
{
public:
    explicit CReadTextSession(ITfContext* ctx) : m_ctx(ctx) { m_ctx->AddRef(); }
    ~CReadTextSession() { m_ctx->Release(); }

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
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG r = (ULONG)InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return r;
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        ITfRange* pStart = nullptr;
        ITfRange* pEnd = nullptr;
        if (FAILED(m_ctx->GetStart(ec, &pStart)) || pStart == nullptr)
            return E_FAIL;
        if (FAILED(m_ctx->GetEnd(ec, &pEnd)) || pEnd == nullptr)
        {
            pStart->Release();
            return E_FAIL;
        }
        pStart->ShiftEndToRange(ec, pEnd, TF_ANCHOR_END); // 选中整个文档

        WCHAR buf[1024] = {};
        ULONG got = 0;
        if (SUCCEEDED(pStart->GetText(ec, 0, buf, 1023, &got)))
            text.assign(buf, got);

        // 顺便检查:光标(选区)是否停在文档末尾(打字时应跟在字后面)
        caretAtEnd = false;
        {
            TF_SELECTION sel = {};
            ULONG fetched = 0;
            if (SUCCEEDED(m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
                fetched == 1)
            {
                BOOL eq = FALSE;
                sel.range->IsEqualStart(ec, pEnd, TF_ANCHOR_START, &eq);
                caretAtEnd = (eq != FALSE);
                sel.range->Release();
            }
        }

        pStart->Release();
        pEnd->Release();
        return S_OK;
    }

    std::wstring text;
    bool caretAtEnd = false;

private:
    LONG m_ref = 1;
    ITfContext* m_ctx;
};

/*---------------------------------------------------------------------------
 * 把插入点(选区)移动到文档开头或结尾的编辑会话
 *   (真实程序打字后光标会自动前移;本测试用合成上下文,需要手动维护)
 *-------------------------------------------------------------------------*/
class CMoveCaretSession : public ITfEditSession
{
public:
    CMoveCaretSession(ITfContext* ctx, bool toEnd) : m_ctx(ctx), m_toEnd(toEnd)
    {
        m_ctx->AddRef();
    }
    ~CMoveCaretSession() { m_ctx->Release(); }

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
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG r = (ULONG)InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return r;
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        ITfRange* pRange = nullptr;
        HRESULT hr = m_toEnd ? m_ctx->GetEnd(ec, &pRange) : m_ctx->GetStart(ec, &pRange);
        if (FAILED(hr) || pRange == nullptr)
            return E_FAIL;
        TF_SELECTION sel = {};
        sel.range = pRange;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        hr = m_ctx->SetSelection(ec, 1, &sel);
        pRange->Release();
        return hr;
    }

private:
    LONG m_ref = 1;
    ITfContext* m_ctx;
    bool m_toEnd;
};

/*---------------------------------------------------------------------------
 * 工具:读文档文本 / 移动光标
 *-------------------------------------------------------------------------*/
static std::wstring ReadText(ITfContext* ctx, TfClientId tid, bool* pCaretAtEnd = nullptr)
{
    CReadTextSession* es = new CReadTextSession(ctx);
    HRESULT hrSession = S_OK;
    ctx->RequestEditSession(tid, es, TF_ES_SYNC | TF_ES_READ, &hrSession);
    std::wstring t = es->text;
    if (pCaretAtEnd != nullptr)
        *pCaretAtEnd = es->caretAtEnd;
    es->Release();
    return t;
}

static void MoveCaret(ITfContext* ctx, TfClientId tid, bool toEnd)
{
    CMoveCaretSession* es = new CMoveCaretSession(ctx, toEnd);
    HRESULT hrSession = S_OK;
    ctx->RequestEditSession(tid, es, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
    es->Release();
}

/*---------------------------------------------------------------------------
 * 断言:文档内容应为期望文本(失败时打印实际内容)
 *-------------------------------------------------------------------------*/
static void CheckText(ITfContext* ctx, TfClientId tid,
                      const wchar_t* expected, const wchar_t* label)
{
    std::wstring actual = ReadText(ctx, tid);
    bool ok = (actual == expected);
    wprintf(L"  [%ls] %ls\n", ok ? L" OK " : L"FAIL", label);
    if (!ok)
    {
        wprintf(L"        期望: \"%ls\"\n", expected);
        wprintf(L"        实际: \"%ls\"\n", actual.c_str());
        ++g_fail;
    }
}

/*---------------------------------------------------------------------------
 * 模拟按下一个键(测试阶段 + 处理阶段 + 抬起),完全按 TSF 的调用习惯
 *-------------------------------------------------------------------------*/
static BOOL SendKey(ITfKeyEventSink* sink, ITfContext* ctx, WPARAM vk)
{
    BOOL eatenTest = FALSE, eatenDown = FALSE, eatenUpTest = FALSE, eatenUp = FALSE;
    sink->OnTestKeyDown(ctx, vk, 0, &eatenTest);
    sink->OnKeyDown(ctx, vk, 0, &eatenDown);
    sink->OnTestKeyUp(ctx, vk, 0, &eatenUpTest);
    sink->OnKeyUp(ctx, vk, 0, &eatenUp);
    return eatenDown;      // 返回"处理阶段"是否吃掉了这个键
}

// 依次按下一串字母
static void SendText(ITfKeyEventSink* sink, ITfContext* ctx, const char* letters)
{
    for (const char* p = letters; *p; ++p)
        SendKey(sink, ctx, (WPARAM)(unsigned char)(*p - 'a' + 'A'));
}

/*==============================================================================
 * 主流程
 *============================================================================*/
int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(65001);
    _setmode(_fileno(stdout), _O_U8TEXT);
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
    const bool saveShowPy = Settings::ShowPinyin();
    Settings::SetShowPinyin(false);        // 先关掉,测试 19 再单独验证
    Settings::SetOutputTraditional(false);
    Settings::SetFuzzyKW(false);
    Settings::SetFuzzyGW(false);
    Settings::SetFuzzyFinals(false);
    Settings::SetFuzzyNL(false);
    Settings::SetFuzzyOE(false);
    Settings::SetFuzzyNasal(false);

    // DLL 路径:默认用 x64 Release(可用命令行参数覆盖)
    const wchar_t* dllPath = (argc > 1) ? argv[1] : L"..\\x64\\Release\\JyutIME.dll";

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr))
    {
        wprintf(L"CoInitializeEx 失败: 0x%08X\n", (unsigned)hr);
        return 2;
    }

    /*---------------------------------------------------------------------------
     * A) 直接加载 DLL,驱动输入法打字
     *-------------------------------------------------------------------------*/
    wprintf(L"\n[A] 直接驱动输入法(不依赖注册表),DLL: %ls\n", dllPath);

    HMODULE hDll = LoadLibraryW(dllPath);
    if (hDll == nullptr)
    {
        wprintf(L"  加载 DLL 失败(err=%u)\n", GetLastError());
        CoUninitialize();
        return 2;
    }

    typedef HRESULT(STDAPICALLTYPE* FN_GETCLASSOBJECT)(REFCLSID, REFIID, void**);
    auto fnGetClassObject = (FN_GETCLASSOBJECT)GetProcAddress(hDll, "DllGetClassObject");
    if (fnGetClassObject == nullptr)
    {
        wprintf(L"  找不到 DllGetClassObject\n");
        return 2;
    }

    // TSF 线程管理器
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

    // 创建输入法对象
    IClassFactory* pFactory = nullptr;
    hr = fnGetClassObject(CLSID_JyutIme, IID_IClassFactory, (void**)&pFactory);
    if (FAILED(hr))
    {
        wprintf(L"  DllGetClassObject 失败: 0x%08X\n", (unsigned)hr);
        return 2;
    }
    ITfTextInputProcessorEx* pTip = nullptr;
    hr = pFactory->CreateInstance(nullptr, IID_ITfTextInputProcessorEx, (void**)&pTip);
    pFactory->Release();
    if (FAILED(hr))
    {
        wprintf(L"  创建输入法对象失败: 0x%08X\n", (unsigned)hr);
        return 2;
    }
    Check(true, L"创建输入法对象成功");

    // 文档管理器 + 上下文 + 初始插入点
    ITfDocumentMgr* pDocMgr = nullptr;
    pThreadMgr->CreateDocumentMgr(&pDocMgr);
    ITfContext* pCtx = nullptr;
    TfEditCookie ecTextStore = 0;
    pDocMgr->CreateContext(tid, 0, nullptr, &pCtx, &ecTextStore);
    pDocMgr->Push(pCtx);
    pThreadMgr->SetFocus(pDocMgr);
    MoveCaret(pCtx, tid, true);

    // 激活输入法
    hr = pTip->ActivateEx(pThreadMgr, tid, 0);
    Check(SUCCEEDED(hr), L"ActivateEx 成功");

    ITfKeyEventSink* pSink = nullptr;
    pTip->QueryInterface(IID_ITfKeyEventSink, (void**)&pSink);
    Check(pSink != nullptr, L"取到按键接收器(ITfKeyEventSink)");

    if (pSink != nullptr)
    {
        // ---- 测试 1:打 neihou + 空格 => 你好 ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "neihou");
        SendKey(pSink, pCtx, VK_SPACE);
        CheckText(pCtx, tid, L"\x4F60\x597D", L"neihou+空格 => 你好");

        // ---- 测试 2:打 nei + 数字1 => 你 ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "nei");
        SendKey(pSink, pCtx, '1');
        CheckText(pCtx, tid, L"\x4F60\x597D\x4F60", L"nei+1 => 你(第一候选)");

        // ---- 测试 3:打 ngo + 空格 => 我 ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "ngo");
        SendKey(pSink, pCtx, VK_SPACE);
        CheckText(pCtx, tid, L"\x4F60\x597D\x4F60\x6211", L"ngo+空格 => 我");

        // ---- 测试 4:打 keoi 再 Esc => 取消,文档不变 ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "keoi");
        SendKey(pSink, pCtx, VK_ESCAPE);
        CheckText(pCtx, tid, L"\x4F60\x597D\x4F60\x6211", L"keoi+Esc => 取消输入");

        // ---- 测试 5:打 mgoi + 空格 => 唔该(简体) ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "mgoi");
        SendKey(pSink, pCtx, VK_SPACE);
        CheckText(pCtx, tid, L"\x4F60\x597D\x4F60\x6211\x5514\x8BE5", L"mgoi+空格 => 唔该");

        // ---- 测试 6:回车 = 原样上屏字母 ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "hello");
        SendKey(pSink, pCtx, VK_RETURN);
        CheckText(pCtx, tid, L"\x4F60\x597D\x4F60\x6211\x5514\x8BE5hello", L"hello+回车 => 原样上屏");

        // ---- 测试 7:退格删光字母 => 自动取消 ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "nei");
        SendKey(pSink, pCtx, VK_BACK);
        SendKey(pSink, pCtx, VK_BACK);
        SendKey(pSink, pCtx, VK_BACK);
        CheckText(pCtx, tid, L"\x4F60\x597D\x4F60\x6211\x5514\x8BE5hello",
                  L"退格清空 => 自动取消");

        // ---- 测试 8:单击 Shift 切到英文模式,字母不再被吃 ----
        SendKey(pSink, pCtx, VK_SHIFT);            // 单击 Shift
        BOOL eaten = SendKey(pSink, pCtx, 'A');
        Check(eaten == FALSE, L"英文模式:字母键放行给程序");
        SendKey(pSink, pCtx, VK_SHIFT);            // 再单击 Shift 切回中文
        eaten = SendKey(pSink, pCtx, 'A');
        Check(eaten == TRUE, L"中文模式:字母键被输入法接收");
        SendKey(pSink, pCtx, VK_ESCAPE);           // 清掉刚才的输入

        // ---- 测试 9:每页候选个数是可设置的(JyutIME 设置 写注册表,输入法即时读) ----
        std::wstring base = L"\x4F60\x597D\x4F60\x6211\x5514\x8BE5hello";

        Settings::SetCandidatesPerPage(2);         // 每页只给 2 个候选
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "nei");              // 候选:1 你  2 呢  3 尼 ...
        SendKey(pSink, pCtx, '3');                 // 第 3 个超出本页 -> 不应上屏
        CheckText(pCtx, tid, (base + L"nei").c_str(), L"每页2个:数字3超出范围,不上屏");

        SendKey(pSink, pCtx, '2');                 // 第 2 个候选 = 呢
        CheckText(pCtx, tid, (base + L"\x5462").c_str(), L"每页2个:数字2 => 呢(第2候选)");

        Settings::SetCandidatesPerPage(9);         // 恢复默认 9 个
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "ngo");
        SendKey(pSink, pCtx, '1');                 // 恢复后数字 1 又正常
        CheckText(pCtx, tid, (base + L"\x5462\x6211").c_str(), L"恢复默认9个:数字1 => 我");

        // ---- 测试 10:候选窗字体大小可设置(改完立即生效) ----
        Settings::SetFontSize(28);
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "nei");              // 候选窗弹出
        {
            HWND hCand = FindWindowW(L"JyutIME.CandidateWindow", nullptr);
            HFONT hFont = (hCand != nullptr)
                          ? (HFONT)SendMessageW(hCand, WM_GETFONT, 0, 0) : nullptr;
            LOGFONTW lf = {};
            if (hFont != nullptr)
                GetObjectW(hFont, sizeof(lf), &lf);
            Check(hFont != nullptr && lf.lfHeight == -28, L"候选窗字体=28 生效");
        }
        SendKey(pSink, pCtx, VK_ESCAPE);           // 清掉输入
        Settings::SetFontSize(20);                 // 恢复默认

        // ---- 测试 11:打字时光标要跟在字后面(停在文本末尾) ----
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "nei");
        {
            bool caretEnd = false;
            ReadText(pCtx, tid, &caretEnd);
            Check(caretEnd, L"输入中:光标在组合串末尾");
        }
        SendKey(pSink, pCtx, VK_ESCAPE);
        MoveCaret(pCtx, tid, true);
        SendText(pSink, pCtx, "ngo");
        SendKey(pSink, pCtx, VK_SPACE);
        {
            bool caretEnd = false;
            ReadText(pCtx, tid, &caretEnd);
            Check(caretEnd, L"上屏后:光标在文字末尾");
        }

        // ---- 测试 12:语言栏(状态栏)上的中/英切换按钮 ----
        {
            ITfLangBarItemMgr* pLbm = nullptr;
            if (SUCCEEDED(pThreadMgr->QueryInterface(IID_ITfLangBarItemMgr, (void**)&pLbm)))
            {
                ITfLangBarItem* pItem = nullptr;
                // 用 GUID_LBI_INPUTMODE 查找(任务栏"中/英"按钮就靠它认出来)
                HRESULT hrItem = pLbm->GetItem(GUID_LBI_INPUTMODE, &pItem);
                Check(SUCCEEDED(hrItem) && pItem != nullptr, L"语言栏按钮已创建");
                if (pItem != nullptr)
                {
                    ITfLangBarItemButton* pBtn = nullptr;
                    if (SUCCEEDED(pItem->QueryInterface(IID_ITfLangBarItemButton,
                                                        (void**)&pBtn)))
                    {
                        HICON hIcon = nullptr;
                        pBtn->GetIcon(&hIcon);
                        Check(hIcon != nullptr, L"按钮图标可获取");
                        if (hIcon != nullptr)
                            DestroyIcon(hIcon);

                        RECT rcArea = { 0, 0, 16, 16 };
                        POINT pt = { 0, 0 };
                        pBtn->OnClick(TF_LBI_CLK_LEFT, pt, &rcArea);   // 单击 -> 英文
                        BOOL eatenBtn = SendKey(pSink, pCtx, 'A');
                        Check(eatenBtn == FALSE, L"单击按钮切英文:字母放行给程序");

                        pBtn->OnClick(TF_LBI_CLK_LEFT, pt, &rcArea);   // 再单击 -> 中文
                        eatenBtn = SendKey(pSink, pCtx, 'A');
                        Check(eatenBtn == TRUE, L"再单击切回中文:字母被输入法接收");
                        SendKey(pSink, pCtx, VK_ESCAPE);               // 清掉输入

                        // 右键菜单的"简/繁体切换"命令(OnMenuSelect 和右键菜单
                        // 共用同一条命令路径,这里直接触发命令做验证)
                        bool tradBefore = Settings::OutputTraditional();
                        pBtn->OnMenuSelect(CLangBarButton::CMD_TOGGLE_SCRIPT);
                        Check(Settings::OutputTraditional() != tradBefore,
                              L"菜单命令:简/繁切换生效");
                        pBtn->OnMenuSelect(CLangBarButton::CMD_TOGGLE_SCRIPT);
                        Check(Settings::OutputTraditional() == tradBefore,
                              L"菜单命令:再切一次恢复原状");

                        pBtn->Release();
                    }
                    pItem->Release();
                }
                pLbm->Release();
            }
        }

        // ---- 测试 13:长句输入(整句拼音自动切成词拼句) ----
        {
            std::wstring beforeSent = ReadText(pCtx, tid);
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "neihousikfaan");
            SendKey(pSink, pCtx, VK_SPACE);
            CheckText(pCtx, tid,
                      (beforeSent + L"\x4F60\x597D\x98DF\x996D").c_str(),
                      L"长句:neihousikfaan+空格 => 你好食饭");

            // 上屏时要把候选的完整拼音一起记进记忆(用户造词显示拼音要用)
            bool pySaved = false;
            for (const Memory::Record& r : Memory::All())
                if (r.key == "neihousikfaan" &&
                    r.word == L"\x4F60\x597D\x98DF\x996D" &&
                    r.pinyin == L"nei5 hou2 sik6 faan6")
                    pySaved = true;
            Check(pySaved, L"记忆:上屏候选时连同完整拼音一起记录下来");
        }

        // ---- 测试 14:记忆(选过的词下次排第一) ----
        {
            Memory::Clear();                  // 顺序要确定,先清空记忆
            std::wstring beforeMem = ReadText(pCtx, tid);
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "nei");
            SendKey(pSink, pCtx, '2');        // 故意选第 2 个"呢",让记忆学下来
            SendText(pSink, pCtx, "nei");
            SendKey(pSink, pCtx, VK_SPACE);   // 空格取第一 —— 应是被记住的"呢"
            CheckText(pCtx, tid,
                      (beforeMem + L"\x5462\x5462").c_str(),
                      L"记忆:nei 选过'呢'后,'呢'排第一");
        }

        // ---- 测试 15:词语输入时的单字候选(选单字后剩下的字母继续打) ----
        {
            std::wstring beforePart = ReadText(pCtx, tid);
            MoveCaret(pCtx, tid, true);
            // neihou 的候选:你好/您好/你(第3)/呢/乜/尼/泥……
            // 选第 3 个"你"(单字,键只有 nei),剩下的 "hou" 应该留在组合串里
            SendText(pSink, pCtx, "neihou");
            SendKey(pSink, pCtx, '3');
            CheckText(pCtx, tid, (beforePart + L"\x4F60hou").c_str(),
                      L"单字候选:neihou 选第3个'你' => 上屏你,剩下 hou 继续组合");
            SendKey(pSink, pCtx, VK_ESCAPE);  // 取消剩下的字母
            CheckText(pCtx, tid, (beforePart + L"\x4F60").c_str(),
                      L"单字候选:取消剩余字母后只剩你");
        }

        // ---- 测试 16:候选窗竖排/横排(看窗口是竖长还是横长) ----
        {
            Settings::SetCandidateVertical(true);    // 竖排
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "nei");            // 候选:你 呢 乜 尼 泥……
            {
                RECT rc = {};
                HWND hCand = FindWindowW(L"JyutIME.CandidateWindow", nullptr);
                bool tall = hCand != nullptr && IsWindowVisible(hCand) &&
                            GetWindowRect(hCand, &rc) &&
                            (rc.bottom - rc.top) > (rc.right - rc.left);
                Check(tall, L"竖排:候选窗高大于宽(候选竖着一列)");
            }
            SendKey(pSink, pCtx, VK_ESCAPE);

            Settings::SetCandidateVertical(false);   // 横排(恢复默认)
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "nei");
            {
                RECT rc = {};
                HWND hCand = FindWindowW(L"JyutIME.CandidateWindow", nullptr);
                bool wide = hCand != nullptr && IsWindowVisible(hCand) &&
                            GetWindowRect(hCand, &rc) &&
                            (rc.right - rc.left) > (rc.bottom - rc.top);
                Check(wide, L"横排:候选窗宽大于高(候选横着一行)");
            }
            SendKey(pSink, pCtx, VK_ESCAPE);
        }

        // ---- 测试 17:全角/半角(全角时字母上屏为全角) ----
        {
            Settings::SetFullWidth(true);
            std::wstring beforeFw = ReadText(pCtx, tid);
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "abc");
            SendKey(pSink, pCtx, VK_RETURN);   // 回车原样上屏字母 -> 全角 ａｂｃ
            CheckText(pCtx, tid, (beforeFw + L"\xFF41\xFF42\xFF43").c_str(),
                      L"全角:abc+回车 => ａｂｃ");

            // 英文模式下:字母由输入法转成全角再上屏
            SendKey(pSink, pCtx, VK_SHIFT);    // 单击 Shift 切到英文
            SendKey(pSink, pCtx, 'X');         // 应上屏全角 ｘ
            SendKey(pSink, pCtx, VK_SHIFT);    // 切回中文
            CheckText(pCtx, tid, (beforeFw + L"\xFF41\xFF42\xFF43\xFF58").c_str(),
                      L"全角:英文模式打 X => ｘ");
            Settings::SetFullWidth(false);     // 恢复半角
        }

        // ---- 测试 18:中文标点(中文模式转换,英文模式保持英文标点) ----
        {
            std::wstring beforePunct = ReadText(pCtx, tid);
            MoveCaret(pCtx, tid, true);
            // 中文模式:标点键 -> 中文标点
            SendKey(pSink, pCtx, VK_OEM_COMMA);   // ，
            SendKey(pSink, pCtx, VK_OEM_PERIOD);  // 。
            SendKey(pSink, pCtx, VK_OEM_1);       // ；
            SendKey(pSink, pCtx, VK_OEM_2);       // ／
            CheckText(pCtx, tid, (beforePunct + L"\xFF0C\x3002\xFF1B\xFF0F").c_str(),
                      L"中文标点:中文模式打 , . ; / => ，。；／");

            // 英文模式:标点不转换,放行给应用程序(保持英文标点)
            SendKey(pSink, pCtx, VK_SHIFT);       // 切到英文
            BOOL eatenEn = SendKey(pSink, pCtx, VK_OEM_COMMA);
            Check(eatenEn == FALSE, L"英文标点:英文模式标点放行(不转换)");
            SendKey(pSink, pCtx, VK_SHIFT);       // 切回中文
        }

        // ---- 测试 19:候选窗显示完整拼音(外观页选项,改完立即生效) ----
        {
            Settings::SetShowPinyin(false);
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "nei");         // 你(nei5) 呢(nei1) 乜(mat1) ...
            RECT rcOff = {};
            HWND hCand = FindWindowW(L"JyutIME.CandidateWindow", nullptr);
            GetWindowRect(hCand, &rcOff);
            SendKey(pSink, pCtx, VK_ESCAPE);

            Settings::SetShowPinyin(true);        // 打开:候选词后面多出拼音,窗口应变宽
            MoveCaret(pCtx, tid, true);
            SendText(pSink, pCtx, "nei");
            RECT rcOn = {};
            hCand = FindWindowW(L"JyutIME.CandidateWindow", nullptr);
            GetWindowRect(hCand, &rcOn);
            Check((rcOn.right - rcOn.left) > (rcOff.right - rcOff.left),
                  L"显示完整拼音:候选窗变宽(每个候选后面带拼音)");
            SendKey(pSink, pCtx, VK_ESCAPE);
            Settings::SetShowPinyin(false);
        }

        pTip->Deactivate();
        pSink->Release();
    }

    pCtx->Release();
    pDocMgr->Release();
    pTip->Release();
    pThreadMgr->Release();

    /*---------------------------------------------------------------------------
     * B) 注册并验证系统能否发现
     *-------------------------------------------------------------------------*/
    wprintf(L"\n[B] 注册与发现\n");

    typedef HRESULT(STDAPICALLTYPE* FN_REGSERVER)();
    auto fnReg = (FN_REGSERVER)GetProcAddress(hDll, "DllRegisterServer");
    if (fnReg != nullptr)
    {
        hr = fnReg();
        wprintf(L"        DllRegisterServer 返回 0x%08X\n", (unsigned)hr);
        Check(SUCCEEDED(hr), L"DllRegisterServer 成功(注册输入法)");
    }

    // 按注册表创建 COM 对象(验证 InprocServer32 注册)
    ITfTextInputProcessorEx* pTip2 = nullptr;
    hr = CoCreateInstance(CLSID_JyutIme, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ITfTextInputProcessorEx, (void**)&pTip2);
    Check(SUCCEEDED(hr), L"CoCreateInstance 按注册表创建输入法成功");
    if (SUCCEEDED(hr))
        pTip2->Release();

    // TSF 是否发现语言配置文件
    ITfInputProcessorProfiles* pProfiles = nullptr;
    hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ITfInputProcessorProfiles, (void**)&pProfiles);
    if (SUCCEEDED(hr))
    {
        // 对照组:先查系统自带的"微软拼音",证明这个查询方法本身有效
        {
            CLSID clsidMsPinyin = { 0x81D4E9C9, 0x1D3B, 0x41BC,
                { 0x9E, 0x6C, 0x4B, 0x40, 0xBF, 0x79, 0xE3, 0x5E } };
            GUID guidMsPinyin = { 0xFA550B04, 0x5AD7, 0x411F,
                { 0xA5, 0xAC, 0xCA, 0x03, 0x8E, 0xC5, 0x15, 0xD7 } };
            BSTR desc = nullptr;
            HRESULT hr2 = pProfiles->GetLanguageProfileDescription(
                clsidMsPinyin, 0x0804, guidMsPinyin, &desc);
            wprintf(L"        对照:查系统自带微软拼音 => 0x%08X", (unsigned)hr2);
            if (SUCCEEDED(hr2) && desc != nullptr)
                wprintf(L" (%ls)", desc);
            wprintf(L"\n");
            if (desc != nullptr) SysFreeString(desc);
        }

        // 本输入法只注册在中文(简体,中国)0x0804 下
        {
            BSTR desc = nullptr;
            hr = pProfiles->GetLanguageProfileDescription(CLSID_JyutIme, 0x0804,
                                                         GUID_PROFILE_JYUTIME, &desc);
            wprintf(L"        GetLanguageProfileDescription(简体中文 0x0804) => 0x%08X\n",
                    (unsigned)hr);
            Check(SUCCEEDED(hr), L"TSF 发现语言配置文件(简体中文 0x0804)");
            if (desc != nullptr)
            {
                wprintf(L"        配置文件名称: %ls\n", desc);
                SysFreeString(desc);
            }
        }

        // 繁体语言下不应注册(负向检查)
        {
            BSTR desc = nullptr;
            HRESULT hr2 = pProfiles->GetLanguageProfileDescription(CLSID_JyutIme, 0x0C04,
                                                                  GUID_PROFILE_JYUTIME, &desc);
            Check(FAILED(hr2), L"繁体中文-香港 0x0C04 未注册(按预期)");
            if (desc != nullptr) SysFreeString(desc);
        }
        pProfiles->Release();
    }
    else
    {
        wprintf(L"        创建 ITfInputProcessorProfiles 失败: 0x%08X\n", (unsigned)hr);
    }

    FreeLibrary(hDll);
    CoUninitialize();

    // 恢复用户原来的设置(测试开始时关掉的模糊/简繁)
    Settings::SetOutputTraditional(saveTrad);
    Settings::SetFuzzyKW(saveKW);
    Settings::SetFuzzyGW(saveGW);
    Settings::SetFuzzyFinals(saveAA);
    Settings::SetFuzzyNL(saveNL);
    Settings::SetFuzzyOE(saveOE);
    Settings::SetFuzzyNasal(saveNAS);
    Settings::SetShowPinyin(saveShowPy);

    wprintf(L"\n%s (失败 %d 项)\n", g_fail == 0 ? L"全部通过" : L"存在失败", g_fail);
    return g_fail == 0 ? 0 : 1;
}
