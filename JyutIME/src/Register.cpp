/*==============================================================================
 * Register.cpp —— DLL 入口、COM 类工厂、注册/反注册
 *
 * 本 DLL 对外只暴露 4 个标准 COM 导出函数(见 JyutIME.def):
 *   DllGetClassObject / DllCanUnloadNow
 *   DllRegisterServer / DllUnregisterServer
 *
 * 注册分两部分:
 *   1) COM 类:HKCR\CLSID\{96441...}\InprocServer32 = DLL 路径
 *      (普通权限运行时 Windows 自动写到 HKCU\Software\Classes)
 *   2) TSF 输入法:...\Microsoft\CTF\TIP\{96441...}\LanguageProfile\0x00000804\{769D...}
 *      优先写 HKLM(需要管理员);写不了就写 HKCU(按用户安装)。
 *============================================================================*/

#include <windows.h>
#include <msctf.h>
#include <olectl.h>      // SELFREG_E_CLASS 等注册失败错误码

#include <new>
#include <string>

#include "Globals.h"
#include "TextService.h"

/*==============================================================================
 * DLL 入口
 *============================================================================*/
BOOL APIENTRY DllMain(HINSTANCE hModule, DWORD ulReasonForCall, LPVOID)
{
    if (ulReasonForCall == DLL_PROCESS_ATTACH)
    {
        g_hInst = hModule;
        DisableThreadLibraryCalls(hModule);   // 不需要线程级通知
    }
    return TRUE;
}

/*==============================================================================
 * COM 类工厂
 *============================================================================*/
class CClassFactory : public IClassFactory
{
public:
    CClassFactory() : m_ref(1) { DllAddRef(); }
    ~CClassFactory() { DllRelease(); }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override
    {
        if (ppvObj == nullptr)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory)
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
        if (r == 0)
            delete this;
        return r;
    }

    // TSF 通过这里创建输入法对象
    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppvObj) override
    {
        if (ppvObj == nullptr)
            return E_POINTER;
        *ppvObj = nullptr;
        if (pUnkOuter != nullptr)
            return CLASS_E_NOAGGREGATION;

        CTextService* p = new (std::nothrow) CTextService();
        if (p == nullptr)
            return E_OUTOFMEMORY;

        HRESULT hr = p->QueryInterface(riid, ppvObj);
        p->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL fLock) override
    {
        if (fLock) DllAddRef(); else DllRelease();
        return S_OK;
    }

private:
    LONG m_ref;
};

/*==============================================================================
 * COM 标准导出
 *============================================================================*/
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppvObj)
{
    if (ppvObj == nullptr)
        return E_POINTER;
    *ppvObj = nullptr;

    if (rclsid != CLSID_JyutIme)
        return CLASS_E_CLASSNOTAVAILABLE;

    CClassFactory* p = new (std::nothrow) CClassFactory();
    if (p == nullptr)
        return E_OUTOFMEMORY;

    HRESULT hr = p->QueryInterface(riid, ppvObj);
    p->Release();
    return hr;
}

STDAPI DllCanUnloadNow()
{
    return (g_dllRefCount == 0) ? S_OK : S_FALSE;
}

/*==============================================================================
 * 注册表小工具
 *============================================================================*/

// 写字符串值(键不存在会自动创建)
// 注意:COM 类注册必须区分位数 —— 64 位 DLL 写 64 位视图、32 位 DLL 写
// 32 位视图(WOW6432Node),这样 64 位程序加载 64 位 DLL、32 位程序加载
// 32 位 DLL,互不干扰。
#ifdef _WIN64
static const REGSAM kComView = KEY_WOW64_64KEY;
#else
static const REGSAM kComView = KEY_WOW64_32KEY;
#endif

static LONG SetRegSz(HKEY hRoot, const std::wstring& subkey, REGSAM view,
                     const wchar_t* name, const wchar_t* data)
{
    HKEY hKey = nullptr;
    LONG r = RegCreateKeyExW(hRoot, subkey.c_str(), 0, nullptr, 0,
                             KEY_WRITE | view, nullptr, &hKey, nullptr);
    if (r != ERROR_SUCCESS)
        return r;
    r = RegSetValueExW(hKey, name, 0, REG_SZ,
                       (const BYTE*)data,
                       (DWORD)((wcslen(data) + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);
    return r;
}

// 写 DWORD 值
static LONG SetRegDword(HKEY hRoot, const std::wstring& subkey, REGSAM view,
                        const wchar_t* name, DWORD data)
{
    HKEY hKey = nullptr;
    LONG r = RegCreateKeyExW(hRoot, subkey.c_str(), 0, nullptr, 0,
                             KEY_WRITE | view, nullptr, &hKey, nullptr);
    if (r != ERROR_SUCCESS)
        return r;
    r = RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE*)&data, sizeof(data));
    RegCloseKey(hKey);
    return r;
}

/*==============================================================================
 * "类别"(Category)注册
 *
 * 这是注册输入法时最容易漏掉、又绝对不能少的一步:
 * 必须告诉系统本 DLL 是"键盘类输入法"(GUID_TFCAT_TIP_KEYBOARD),
 * 否则系统不会把它当输入法列出。同时登记两项能力:
 *   - 提供组合串显示属性(下划线);
 *   - 支持 Windows 8+ 沉浸式(全屏)应用。
 * 注册表结构与系统自带输入法(如微软拼音)完全一致。
 *============================================================================*/
static void RegisterCategories(HKEY hRoot, const std::wstring& tipKey,
                               const std::wstring& clsidStr)
{
    const GUID* cats[] = {
        &GUID_TFCAT_TIP_KEYBOARD,             // 键盘类输入法(必需)
        &GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER, // 组合串显示属性
        &GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,  // 沉浸式应用支持
    };

    for (const GUID* cat : cats)
    {
        wchar_t catBuf[64];
        StringFromGUID2(*cat, catBuf, 64);
        std::wstring catStr = catBuf;

        // Category\Category\{类别}\{输入法CLSID}
        std::wstring k1 = tipKey + L"\\Category\\Category\\" + catStr + L"\\" + clsidStr;
        SetRegSz(hRoot, k1, kComView, nullptr, L"");

        // Category\Item\{输入法CLSID}\{类别}
        std::wstring k2 = tipKey + L"\\Category\\Item\\" + clsidStr + L"\\" + catStr;
        SetRegSz(hRoot, k2, kComView, nullptr, L"");
    }

    // Category\Item\{输入法CLSID} = 描述
    std::wstring itemKey = tipKey + L"\\Category\\Item\\" + clsidStr;
    SetRegSz(hRoot, itemKey, kComView, nullptr, JYUTIME_TIP_DESC);
}

/*==============================================================================
 * 注册输入法(TSF TIP)
 *
 * 只注册到中文(简体,中国)0x00000804 这一个语言下:
 * 在 Windows 的"语言选项 -> 添加键盘"里只会出现这一处,够用且干净。
 *============================================================================*/
static bool RegisterTip(HKEY hRoot, const std::wstring& clsidStr,
                        const std::wstring& profileStr,
                        const wchar_t* dllPath)
{
    const wchar_t* kLangIds[] = { L"0x00000804" };   // 仅中文(简体,中国)
    bool ok = true;

    for (const wchar_t* langId : kLangIds)
    {
        // ...\CTF\TIP\{输入法CLSID}
        std::wstring tipKey = L"SOFTWARE\\Microsoft\\CTF\\TIP\\" + clsidStr;
        ok = (SetRegSz(hRoot, tipKey, kComView, nullptr, JYUTIME_TIP_DESC) == ERROR_SUCCESS) && ok;

        // ...\LanguageProfile\0x00000804\{配置文件GUID}
        std::wstring profKey = tipKey + L"\\LanguageProfile\\" + langId + L"\\" + profileStr;
        ok = (SetRegSz(hRoot, profKey, kComView, nullptr, JYUTIME_DESC) == ERROR_SUCCESS) && ok;
        ok = (SetRegSz(hRoot, profKey, kComView, L"Description", JYUTIME_DESC) == ERROR_SUCCESS) && ok;
        ok = (SetRegDword(hRoot, profKey, kComView, L"Enable", 1) == ERROR_SUCCESS) && ok;
        ok = (SetRegSz(hRoot, profKey, kComView, L"IconFile", dllPath) == ERROR_SUCCESS) && ok;
        ok = (SetRegDword(hRoot, profKey, kComView, L"IconIndex", 0) == ERROR_SUCCESS) && ok;
    }

    // 类别注册(键盘类输入法等),写一次即可
    std::wstring tipKey = L"SOFTWARE\\Microsoft\\CTF\\TIP\\" + clsidStr;
    RegisterCategories(hRoot, tipKey, clsidStr);

    return ok;
}

// 删除输入法注册
static void UnregisterTip(HKEY hRoot, const std::wstring& clsidStr)
{
    std::wstring tipKey = L"SOFTWARE\\Microsoft\\CTF\\TIP\\" + clsidStr;
    RegDeleteTreeW(hRoot, tipKey.c_str());
}

/*==============================================================================
 * COM 类注册
 *
 * 注意:直接写 HKEY_CLASSES_ROOT 在普通权限下会被重定向到 HKLM 而失败,
 * 所以显式地"先试 HKLM\Software\Classes(管理员),再退到
 * HKCU\Software\Classes(按用户注册,不需要管理员)"。
 *============================================================================*/
static bool RegisterComClass(const std::wstring& clsidStr, const wchar_t* dllPath)
{
    std::wstring key = L"Software\\Classes\\CLSID\\" + clsidStr;
    HKEY roots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };

    for (HKEY root : roots)
    {
        if (SetRegSz(root, key, kComView, nullptr, JYUTIME_TIP_DESC) != ERROR_SUCCESS)
            continue;                                   // 这个根写不了,换下一个

        std::wstring inprocKey = key + L"\\InprocServer32";
        if (SetRegSz(root, inprocKey, kComView, nullptr, dllPath) != ERROR_SUCCESS)
            continue;
        if (SetRegSz(root, inprocKey, kComView, L"ThreadingModel", L"Apartment") != ERROR_SUCCESS)
            continue;
        return true;
    }
    return false;
}

static void UnregisterComClass(const std::wstring& clsidStr)
{
    std::wstring key = L"Software\\Classes\\CLSID\\" + clsidStr;
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str());
}

/*==============================================================================
 * DllRegisterServer —— 注册(regsvr32 JyutIME.dll 调用)
 *============================================================================*/
STDAPI DllRegisterServer()
{
    // ---- 0) 取 DLL 自身路径、把 GUID 转成字符串 ----
    wchar_t dllPath[MAX_PATH] = {};
    if (GetModuleFileNameW(g_hInst, dllPath, MAX_PATH) == 0)
        return E_FAIL;

    wchar_t clsidBuf[64], profileBuf[64];
    StringFromGUID2(CLSID_JyutIme, clsidBuf, 64);           // 形如 {XXXX-...}
    StringFromGUID2(GUID_PROFILE_JYUTIME, profileBuf, 64);
    std::wstring clsidStr   = clsidBuf;
    std::wstring profileStr = profileBuf;

    // ---- 1) COM 类注册(让系统能加载本 DLL) ----
    if (!RegisterComClass(clsidStr, dllPath))
        return SELFREG_E_CLASS;

    // ---- 2) TSF 输入法注册:先试 HKLM(管理员),不行就 HKCU(普通用户) ----
    if (!RegisterTip(HKEY_LOCAL_MACHINE, clsidStr, profileStr, dllPath))
    {
        if (!RegisterTip(HKEY_CURRENT_USER, clsidStr, profileStr, dllPath))
            return SELFREG_E_CLASS;
    }

    return S_OK;
}

/*==============================================================================
 * DllUnregisterServer —— 反注册(regsvr32 /u JyutIME.dll 调用)
 *============================================================================*/
STDAPI DllUnregisterServer()
{
    wchar_t clsidBuf[64];
    StringFromGUID2(CLSID_JyutIme, clsidBuf, 64);
    std::wstring clsidStr = clsidBuf;

    // COM 类(HKLM 与 HKCU 都清一遍)
    UnregisterComClass(clsidStr);

    // TSF 输入法(HKLM 与 HKCU 都清一遍)
    UnregisterTip(HKEY_LOCAL_MACHINE, clsidStr);
    UnregisterTip(HKEY_CURRENT_USER, clsidStr);

    return S_OK;
}
