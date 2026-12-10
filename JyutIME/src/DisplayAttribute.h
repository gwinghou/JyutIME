/*==============================================================================
 * DisplayAttribute.h —— 组合串的显示属性
 *
 * 告诉应用程序:正在输入的粤拼字母用"下划线"标示(和所有输入法一样)。
 * TSF 通过 ITfDisplayAttributeProvider 接口向本输入法查询这些属性。
 *============================================================================*/

#pragma once

#include <windows.h>
#include <msctf.h>

/*---------------------------------------------------------------------------
 * 单个显示属性对象(实现 ITfDisplayAttributeInfo)
 *-------------------------------------------------------------------------*/
class CDisplayAttributeInfo : public ITfDisplayAttributeInfo
{
public:
    CDisplayAttributeInfo() : m_ref(1) {}

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfDisplayAttributeInfo
    STDMETHODIMP GetGUID(GUID* pguid) override;
    STDMETHODIMP GetDescription(BSTR* pbstrDesc) override;
    STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) override;
    STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE* pda) override;
    STDMETHODIMP Reset() override;

private:
    LONG m_ref;
};

/*---------------------------------------------------------------------------
 * 枚举器(实现 IEnumTfDisplayAttributeInfo),只枚举上面那一个属性
 *-------------------------------------------------------------------------*/
class CEnumDisplayAttributeInfo : public IEnumTfDisplayAttributeInfo
{
public:
    CEnumDisplayAttributeInfo() : m_ref(1), m_index(0) {}

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IEnumTfDisplayAttributeInfo
    STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo,
                      ULONG* pcFetched) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Skip(ULONG ulCount) override;

private:
    LONG  m_ref;
    ULONG m_index;   // 当前枚举位置(总共只有 1 个属性,取值 0 或 1)
};
