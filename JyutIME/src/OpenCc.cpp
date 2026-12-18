/*==============================================================================
 * OpenCc.cpp —— OpenCC 词表加载与转换实现
 *============================================================================*/

#include <windows.h>

#include <mutex>

#include "OpenCc.h"
#include "Globals.h"
#include "resource.h"

/*==============================================================================
 * 单例
 *============================================================================*/
OpenCc& OpenCc::Instance()
{
    static OpenCc s_opencc;
    return s_opencc;
}

/*==============================================================================
 * EnsureLoaded —— 加载词表(线程安全)
 *============================================================================*/
bool OpenCc::EnsureLoaded()
{
    if (loaded_)                 // 快速路径:已加载
        return true;

    static std::mutex s_mutex;
    std::lock_guard<std::mutex> lock(s_mutex);
    if (loaded_)
        return true;

    // 词表原本从 opencc\ 文件夹以 RCDATA 内嵌进 DLL;现在 .bin 打包时已经
    // 算好简体字段,运行期不再使用 OpenCC,JyutIME.rc 已移除这两个资源。
    // 这里保留资源加载逻辑仅兼容可能内嵌了资源的旧构建/测试环境,
    // 正常路径下找不到资源会返回 false;测试/工具请先调用 LoadFromText。
    struct { int id; } files[] = { { IDR_OC_PHRASES }, { IDR_OC_CHARS } };
    for (const auto& f : files)
    {
        HRSRC hrsrc = FindResourceW(g_hInst, MAKEINTRESOURCEW(f.id), (LPCWSTR)RT_RCDATA);
        if (hrsrc == nullptr)
            return false;
        HGLOBAL hglob = LoadResource(g_hInst, hrsrc);
        const char* data = (const char*)LockResource(hglob);
        DWORD size = SizeofResource(g_hInst, hrsrc);
        if (data == nullptr || size == 0)
            return false;
        ParseDict(data, (size_t)size);
    }

    loaded_ = !map_.empty();
    return loaded_;
}

/*==============================================================================
 * LoadFromText —— 从内存加载两份词典(测试用)
 *============================================================================*/
bool OpenCc::LoadFromText(const char* phrases, size_t phrasesBytes,
                          const char* chars, size_t charsBytes)
{
    map_.clear();
    maxLen_ = 1;
    if (phrases != nullptr) ParseDict(phrases, phrasesBytes);   // 词组优先
    if (chars != nullptr)   ParseDict(chars, charsBytes);
    loaded_ = !map_.empty();
    return loaded_;
}

/*==============================================================================
 * ParseDict —— 解析一份词典文本
 * 格式:"词条 <TAB> 简体(多个用空格分隔)";'#' 开头是注释。
 * 已经有的映射不覆盖(先加载的词组表优先)。
 *============================================================================*/
void OpenCc::ParseDict(const char* text, size_t bytes)
{
    if (text == nullptr || bytes == 0)
        return;

    // 整段转成 UTF-16
    int wlen = MultiByteToWideChar(CP_UTF8, 0, text, (int)bytes, nullptr, 0);
    if (wlen <= 0)
        return;
    std::wstring buf;
    buf.resize((size_t)wlen);
    MultiByteToWideChar(CP_UTF8, 0, text, (int)bytes, &buf[0], wlen);

    size_t pos = 0;
    while (pos < buf.size())
    {
        size_t eol = buf.find(L'\n', pos);
        if (eol == std::wstring::npos)
            eol = buf.size();

        // 取一行(去掉行尾 \r)
        size_t lineEnd = eol;
        if (lineEnd > pos && buf[lineEnd - 1] == L'\r')
            --lineEnd;

        // 拆 "词 <TAB> 值..."
        if (pos < lineEnd && buf[pos] != L'#')
        {
            size_t tab = buf.find(L'\t', pos);
            if (tab != std::wstring::npos && tab < lineEnd)
            {
                // 值可能有多个("值1 值2"),只取第一个
                size_t valEnd = buf.find(L' ', tab + 1);
                if (valEnd == std::wstring::npos || valEnd > lineEnd)
                    valEnd = lineEnd;

                std::wstring key = buf.substr(pos, tab - pos);
                std::wstring val = buf.substr(tab + 1, valEnd - tab - 1);
                if (!key.empty() && !val.empty())
                {
                    map_.emplace(key, val);      // 已存在的(词组表)优先
                    if (key.size() > maxLen_)
                        maxLen_ = key.size();
                }
            }
        }

        pos = eol + 1;
    }
}

/*==============================================================================
 * Convert —— 最长匹配转换
 * 从左到右扫描:在词表里找当前位置能匹配到的最长词条,替换之;
 * 匹配不到就原样放行一个字。
 *============================================================================*/
std::wstring OpenCc::Convert(const std::wstring& trad) const
{
    std::wstring out;
    out.reserve(trad.size());

    size_t i = 0;
    while (i < trad.size())
    {
        // 从长到短尝试匹配
        size_t maxTry = maxLen_;
        if (maxTry > trad.size() - i)
            maxTry = trad.size() - i;

        const std::wstring* hit = nullptr;
        size_t hitLen = 0;
        for (size_t len = maxTry; len >= 1; --len)
        {
            auto it = map_.find(trad.substr(i, len));
            if (it != map_.end())
            {
                hit = &it->second;
                hitLen = len;
                break;
            }
        }

        if (hit != nullptr)
        {
            out += *hit;
            i += hitLen;
        }
        else
        {
            out += trad[i];      // 词表没有的字(包括已经简体的)原样放行
            ++i;
        }
    }
    return out;
}
