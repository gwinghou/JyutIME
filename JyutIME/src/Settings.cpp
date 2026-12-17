/*==============================================================================
 * Settings.cpp —— 设置的注册表读写实现
 *============================================================================*/

#include <windows.h>

#include "Settings.h"

/*---------------------------------------------------------------------------
 * 注册表位置与取值范围
 *-------------------------------------------------------------------------*/
static const wchar_t* kKeyPath   = L"Software\\JyutIME";      // HKCU 下的键
static const wchar_t* kValueName = L"CandidatesPerPage";     // 每页候选个数
static const wchar_t* kValueTrad = L"TraditionalOutput";     // 上屏繁体(0/1)
static const wchar_t* kValueFont = L"FontSize";               // 候选窗字体大小
static const wchar_t* kValueVertical = L"CandidateVertical";  // 候选窗排列(1=竖排)
static const wchar_t* kValueFullWidth = L"FullWidth";         // 全角(1)/半角(0)
static const wchar_t* kValueShowPinyin = L"ShowPinyin";       // 候选词显示完整拼音(1=显示)
static const wchar_t* kValueFzKW = L"FuzzyKW";                // 模糊声母 k/kw
static const wchar_t* kValueFzGW = L"FuzzyGW";                // 模糊声母 g/gw
static const wchar_t* kValueFzAA = L"FuzzyAA";                // 模糊韵腹 a/aa 系列
static const wchar_t* kValueFzNL = L"FuzzyNL";                // 模糊声母 n/l
static const wchar_t* kValueFzOE = L"FuzzyOE";                // 模糊韵腹 oe/eo 系列
static const wchar_t* kValueFzNas = L"FuzzyNasal";            // 模糊鼻音韵母 m/ng

static const int kDefaultCount = 9;   // 没设置过时的默认值
static const int kMinCount     = 1;
static const int kMaxCount     = 9;   // 数字键只有 1-9,最多一页 9 个

static const int kDefaultFont = 20;   // 默认字体大小(像素)
static const int kMinFont     = 12;
static const int kMaxFont     = 64;

// 读一个 DWORD 设置;读不到返回 defValue
static DWORD ReadDword(const wchar_t* valueName, DWORD defValue)
{
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return defValue;

    DWORD value = 0, size = sizeof(value), type = 0;
    LONG r = RegQueryValueExW(hKey, valueName, nullptr, &type, (BYTE*)&value, &size);
    RegCloseKey(hKey);

    if (r != ERROR_SUCCESS || type != REG_DWORD)
        return defValue;
    return value;
}

// 写一个 DWORD 设置
static bool WriteDword(const wchar_t* valueName, DWORD value)
{
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
        return false;

    LONG r = RegSetValueExW(hKey, valueName, 0, REG_DWORD,
                            (const BYTE*)&value, sizeof(value));
    RegCloseKey(hKey);
    return (r == ERROR_SUCCESS);
}

/*==============================================================================
 * CandidatesPerPage —— 读取每页候选个数
 * 读不到或数值非法都回默认值 9,保证任何情况下输入法都能正常工作。
 *============================================================================*/
int Settings::CandidatesPerPage()
{
    DWORD value = ReadDword(kValueName, (DWORD)kDefaultCount);
    if (value < (DWORD)kMinCount || value > (DWORD)kMaxCount)
        return kDefaultCount;                     // 数值越界当没设置
    return (int)value;
}

/*==============================================================================
 * SetCandidatesPerPage —— 保存每页候选个数
 *============================================================================*/
bool Settings::SetCandidatesPerPage(int count)
{
    // 收拢到 1~9
    if (count < kMinCount) count = kMinCount;
    if (count > kMaxCount) count = kMaxCount;
    return WriteDword(kValueName, (DWORD)count);
}

/*==============================================================================
 * OutputTraditional —— 上屏用繁体吗(默认简体)
 *============================================================================*/
bool Settings::OutputTraditional()
{
    return ReadDword(kValueTrad, 0) != 0;
}

/*==============================================================================
 * SetOutputTraditional —— 保存"上屏字体"设置
 *============================================================================*/
bool Settings::SetOutputTraditional(bool traditional)
{
    return WriteDword(kValueTrad, traditional ? 1 : 0);
}

/*==============================================================================
 * FontSize —— 候选窗字体大小(像素)
 *============================================================================*/
int Settings::FontSize()
{
    DWORD value = ReadDword(kValueFont, (DWORD)kDefaultFont);
    if (value < (DWORD)kMinFont || value > (DWORD)kMaxFont)
        return kDefaultFont;
    return (int)value;
}

bool Settings::SetFontSize(int size)
{
    if (size < kMinFont) size = kMinFont;
    if (size > kMaxFont) size = kMaxFont;
    return WriteDword(kValueFont, (DWORD)size);
}

bool Settings::CandidateVertical()
{
    return ReadDword(kValueVertical, 0) != 0;
}

bool Settings::SetCandidateVertical(bool vertical)
{
    return WriteDword(kValueVertical, vertical ? 1 : 0);
}

bool Settings::ShowPinyin()
{
    return ReadDword(kValueShowPinyin, 0) != 0;
}

bool Settings::SetShowPinyin(bool enable)
{
    return WriteDword(kValueShowPinyin, enable ? 1 : 0);
}

bool Settings::FullWidth()
{
    return ReadDword(kValueFullWidth, 0) != 0;
}

bool Settings::SetFullWidth(bool fullWidth)
{
    return WriteDword(kValueFullWidth, fullWidth ? 1 : 0);
}

/*==============================================================================
 * 模糊拼音开关(k/kw、g/gw;a/aa 系列)
 *============================================================================*/
bool Settings::FuzzyKW()
{
    return ReadDword(kValueFzKW, 0) != 0;
}

bool Settings::SetFuzzyKW(bool enable)
{
    return WriteDword(kValueFzKW, enable ? 1 : 0);
}

bool Settings::FuzzyGW()
{
    return ReadDword(kValueFzGW, 0) != 0;
}

bool Settings::SetFuzzyGW(bool enable)
{
    return WriteDword(kValueFzGW, enable ? 1 : 0);
}

bool Settings::FuzzyFinals()
{
    return ReadDword(kValueFzAA, 0) != 0;
}

bool Settings::SetFuzzyFinals(bool enable)
{
    return WriteDword(kValueFzAA, enable ? 1 : 0);
}

bool Settings::FuzzyNL()
{
    return ReadDword(kValueFzNL, 0) != 0;
}

bool Settings::SetFuzzyNL(bool enable)
{
    return WriteDword(kValueFzNL, enable ? 1 : 0);
}

bool Settings::FuzzyOE()
{
    return ReadDword(kValueFzOE, 0) != 0;
}

bool Settings::SetFuzzyOE(bool enable)
{
    return WriteDword(kValueFzOE, enable ? 1 : 0);
}

bool Settings::FuzzyNasal()
{
    return ReadDword(kValueFzNas, 0) != 0;
}

bool Settings::SetFuzzyNasal(bool enable)
{
    return WriteDword(kValueFzNas, enable ? 1 : 0);
}
