/*==============================================================================
 * UtfUtil.h —— 按"码点"遍历 UTF-16 宽字符串的小工具
 *
 * 增补平面汉字(如 𠮶 U+20C36、𨋢 U+282E2)在 UTF-16 里是代理对,占 2 个
 * wchar_t;统计字数时必须按码点算,否则会被误当成"两个字"。
 *============================================================================*/

#pragma once

#include <cstdint>
#include <string>

// 返回 s[i] 处的字符码点(代理对合并成一个码点),并把 i 前进到下一个字符。
inline uint32_t NextCodePoint(const std::wstring& s, size_t& i)
{
    wchar_t c = s[i++];
    if (c >= 0xD800 && c <= 0xDBFF && i < s.size())          // 高位代理?
    {
        wchar_t lo = s[i];
        if (lo >= 0xDC00 && lo <= 0xDFFF)                    // 低位代理 -> 合并
        {
            ++i;
            return 0x10000u + (((uint32_t)c - 0xD800) << 10) + ((uint32_t)lo - 0xDC00);
        }
    }
    return (uint32_t)c;
}

// 统计宽字符串包含多少个"字符"(码点)
inline size_t CodePointCount(const std::wstring& s)
{
    size_t i = 0, n = 0;
    while (i < s.size()) { NextCodePoint(s, i); ++n; }
    return n;
}

// 同上,直接数 0 结尾的宽字符串(映射区里的字符串不构造 std::wstring)
inline size_t CodePointCount(const wchar_t* s)
{
    size_t n = 0;
    while (s != nullptr && *s != L'\0')
    {
        wchar_t c = *s++;
        if (c >= 0xD800 && c <= 0xDBFF && *s >= 0xDC00 && *s <= 0xDFFF)
            ++s;
        ++n;
    }
    return n;
}