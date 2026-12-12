/*==============================================================================
 * DisplayAttribute.cpp —— 组合串显示属性的实现
 *============================================================================*/

#include <windows.h>
#include <msctf.h>
#include <oleauto.h>

#include <new>

#include "DisplayAttribute.h"
#include "Guids.h"

/*==============================================================================
 * CDisplayAttributeInfo
 *============================================================================*/

STDMETHODIMP CDisplayAttributeInfo::QueryInterface(REFIID riid, void** ppvObj)
{
    if (ppvObj == nullptr)
        return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_ITfDisplayAttributeInfo)
    {
        *ppvObj = this;
        AddRef();
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfo::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_ref);
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfo::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0)
        delete this;
    return r;
}

// 属性的 GUID:组合串(正在输入的字母)
STDMETHODIMP CDisplayAttributeInfo::GetGUID(GUID* pguid)
{
    if (pguid == nullptr)
        return E_POINTER;
    *pguid = GUID_DISPLAY_ATTRIBUTE_INPUT;
    return S_OK;
}

// 属性说明(显示在输入法设置里)
STDMETHODIMP CDisplayAttributeInfo::GetDescription(BSTR* pbstrDesc)
{
    if (pbstrDesc == nullptr)
        return E_POINTER;
    *pbstrDesc = SysAllocString(L"JyutIME 组合串");
    return (*pbstrDesc != nullptr) ? S_OK : E_OUTOFMEMORY;
}

// 具体外观:文字/背景颜色不变,加一条下划线,表示"正在输入"
STDMETHODIMP CDisplayAttributeInfo::GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda)
{
    if (pda == nullptr)
        return E_POINTER;

    ZeroMemory(pda, sizeof(*pda));
    pda->crText.type = TF_CT_NONE;      // 文字颜色:不变
    pda->crBk.type   = TF_CT_NONE;      // 背景颜色:不变
    pda->lsStyle     = TF_LS_SOLID;     // 下划线:实线
    pda->fBoldLine   = FALSE;
    pda->crLine.type = TF_CT_NONE;      // 下划线颜色:系统默认
    pda->bAttr       = TF_ATTR_INPUT;   // 状态:正在输入
    return S_OK;
}

// 允许用户改外观?本输入法不支持,直接忽略
STDMETHODIMP CDisplayAttributeInfo::SetAttributeInfo(const TF_DISPLAYATTRIBUTE* /*pda*/)
{
    return E_NOTIMPL;
}

// 恢复默认外观
STDMETHODIMP CDisplayAttributeInfo::Reset()
{
    return S_OK;
}

/*==============================================================================
 * CEnumDisplayAttributeInfo —— 只枚举一个属性的简单枚举器
 *============================================================================*/

STDMETHODIMP CEnumDisplayAttributeInfo::QueryInterface(REFIID riid, void** ppvObj)
{
    if (ppvObj == nullptr)
        return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IEnumTfDisplayAttributeInfo)
    {
        *ppvObj = this;
        AddRef();
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CEnumDisplayAttributeInfo::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_ref);
}

STDMETHODIMP_(ULONG) CEnumDisplayAttributeInfo::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0)
        delete this;
    return r;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Clone(IEnumTfDisplayAttributeInfo** ppEnum)
{
    if (ppEnum == nullptr)
        return E_POINTER;
    CEnumDisplayAttributeInfo* p = new (std::nothrow) CEnumDisplayAttributeInfo();
    if (p == nullptr)
        return E_OUTOFMEMORY;
    p->m_index = m_index;
    *ppEnum = p;
    return S_OK;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Next(ULONG ulCount,
                                             ITfDisplayAttributeInfo** rgInfo,
                                             ULONG* pcFetched)
{
    if (rgInfo == nullptr)
        return E_POINTER;

    ULONG fetched = 0;
    while (fetched < ulCount && m_index < 1)   // 总共只有一个属性
    {
        rgInfo[fetched] = new (std::nothrow) CDisplayAttributeInfo();
        if (rgInfo[fetched] == nullptr)
            break;
        ++fetched;
        ++m_index;
    }

    if (pcFetched != nullptr)
        *pcFetched = fetched;

    return (fetched == ulCount) ? S_OK : S_FALSE;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Reset()
{
    m_index = 0;
    return S_OK;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Skip(ULONG ulCount)
{
    if (ulCount > 1)                    // 只有一个,跳过 1 个以上一定到底
        m_index = 1;
    else
        m_index += ulCount;
    return (m_index <= 1) ? S_OK : S_FALSE;
}
