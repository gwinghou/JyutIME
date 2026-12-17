/*==============================================================================
 * Memory.cpp —— 记忆功能的实现
 *
 * 存储:进程内缓存一张表 + 注册表持久化(REG_MULTI_SZ,见 Memory.h 格式)。
 *
 * 一致性:每次读/写前先看注册表项的"最后修改时间"——变了就重读。
 * 这样多个程序(记事本/浏览器各有一份 DLL)学到的词互通,
 * 测试(或别的工具)直接清空注册表时缓存也会自动失效。
 *============================================================================*/

#include <windows.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

#include "Memory.h"

namespace
{
    // 一条记忆:词 + 上屏次数 + 完整拼音(第四列,旧记录可能为空)
    struct Member
    {
        std::wstring word;
        int          count = 0;
        std::wstring pinyin;
    };

    // key(归一拼音字母) -> 该拼音上屏过的词;每个 key 内按次数降序
    using WordList = std::vector<Member>;
    using Store    = std::map<std::string, WordList>;

    Store        g_store;       // 进程内缓存
    FILETIME     g_syncTime = {};// 上次同步时注册表项的最后修改时间
    std::mutex   g_lock;        // 输入法每个线程各有一个实例,加把锁保险

    const wchar_t* kKeyPath   = L"Software\\JyutIME";  // 注册表路径(和设置共用)
    const wchar_t* kValueName = L"WordMemory";         // 注册表值名
    const size_t  kMaxEntries = 512;                  // 记忆条数上限

    /*---------------------------------------------------------------------------
     * QueryKeyTime —— 取注册表项的最后修改时间(项不存在返回 false)
     *-------------------------------------------------------------------------*/
    bool QueryKeyTime(FILETIME& ft)
    {
        ft = FILETIME{ 0, 0 };
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return false;
        bool ok = RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, nullptr, nullptr,
                                   nullptr, nullptr, nullptr, nullptr, nullptr, &ft)
                  == ERROR_SUCCESS;
        RegCloseKey(hKey);
        return ok;
    }

    /*---------------------------------------------------------------------------
     * LoadLocked —— 注册表 -> g_store(整体重读,调用方持锁)
     *-------------------------------------------------------------------------*/
    void LoadLocked()
    {
        g_store.clear();

        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return;

        DWORD type = 0, bytes = 0;
        if (RegQueryValueExW(hKey, kValueName, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS
            && type == REG_MULTI_SZ && bytes >= sizeof(wchar_t))
        {
            // 多字符串 = 若干条 "...\0",以 "\0\0" 结尾
            std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 2, L'\0');
            if (RegQueryValueExW(hKey, kValueName, nullptr, &type,
                                 (LPBYTE)buf.data(), &bytes) == ERROR_SUCCESS)
            {
                for (const wchar_t* p = buf.data(); *p != L'\0'; )
                {
                    std::wstring line(p);
                    p += line.size() + 1;

                    // 每行:"key <TAB> word <TAB> count [<TAB> pinyin]"
                    size_t t1 = line.find(L'\t');
                    size_t t2 = (t1 == std::wstring::npos) ? std::wstring::npos
                                                           : line.find(L'\t', t1 + 1);
                    if (t1 == std::wstring::npos || t2 == std::wstring::npos)
                        continue;
                    size_t t3 = line.find(L'\t', t2 + 1);   // 第四列(旧记录没有)
                    size_t countEnd = (t3 == std::wstring::npos) ? line.size() : t3;

                    // 键只是 ASCII 字母,逐字符收窄(避免 MSVC C4244 告警)
                    std::string key;
                    key.reserve(t1);
                    for (size_t i = 0; i < t1; ++i)
                        key.push_back((char)line[i]);
                    std::wstring word  = line.substr(t1 + 1, t2 - t1 - 1);
                    int count = _wtoi(line.substr(t2 + 1, countEnd - t2 - 1).c_str());
                    std::wstring pinyin = (t3 == std::wstring::npos)
                                          ? std::wstring() : line.substr(t3 + 1);
                    if (!key.empty() && !word.empty() && count > 0)
                        g_store[key].push_back(Member{ word, count, pinyin });
                }
            }
        }
        RegCloseKey(hKey);

        // 每个 key 内按次数降序,让 Get 直接返回即可
        for (auto& kv : g_store)
            std::stable_sort(kv.second.begin(), kv.second.end(),
                [](const Member& a, const Member& b) { return a.count > b.count; });
    }

    /*---------------------------------------------------------------------------
     * SyncLocked —— 注册表被(别的程序/测试)改过就重读缓存
     *-------------------------------------------------------------------------*/
    void SyncLocked()
    {
        FILETIME ft = {};
        if (!QueryKeyTime(ft))
            return;                            // 项还不存在:缓存保持现状(空)
        if (CompareFileTime(&ft, &g_syncTime) == 0)
            return;                            // 没变
        g_syncTime = ft;
        LoadLocked();
    }

    /*---------------------------------------------------------------------------
     * SaveLocked —— g_store -> 注册表(调用方持锁)
     * 总量超过上限就丢"上屏次数"少的,保证注册表不会越积越大。
     *-------------------------------------------------------------------------*/
    void SaveLocked()
    {
        // 摊平成记录列表,按次数降序排好后截断
        std::vector<std::tuple<std::string, std::wstring, int, std::wstring>> all;
        for (const auto& kv : g_store)
            for (const Member& m : kv.second)
                all.push_back(std::make_tuple(kv.first, m.word, m.count, m.pinyin));

        std::sort(all.begin(), all.end(),
            [](const std::tuple<std::string, std::wstring, int, std::wstring>& a,
               const std::tuple<std::string, std::wstring, int, std::wstring>& b)
            { return std::get<2>(a) > std::get<2>(b); });

        if (all.size() > kMaxEntries)
            all.resize(kMaxEntries);

        // 组装 REG_MULTI_SZ:每行一条 + 行尾 \0,最后再补一个 \0
        std::vector<wchar_t> buf;
        for (const auto& e : all)
        {
            std::wstring line = std::wstring(std::get<0>(e).begin(),
                                             std::get<0>(e).end())
                              + L"\t" + std::get<1>(e)
                              + L"\t" + std::to_wstring(std::get<2>(e));
            if (!std::get<3>(e).empty())
                line += L"\t" + std::get<3>(e);        // 第四列:完整拼音
            buf.insert(buf.end(), line.begin(), line.end());
            buf.push_back(L'\0');
        }
        buf.push_back(L'\0');

        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, nullptr, 0,
                            KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS)
        {
            RegSetValueExW(hKey, kValueName, 0, REG_MULTI_SZ,
                           (const BYTE*)buf.data(),
                           (DWORD)(buf.size() * sizeof(wchar_t)));
            RegCloseKey(hKey);
        }

        // 缓存与注册表保持一致(丢掉被截断的),并记下新的修改时间
        g_store.clear();
        for (const auto& e : all)
            g_store[std::get<0>(e)].push_back(
                Member{ std::get<1>(e), std::get<2>(e), std::get<3>(e) });
        QueryKeyTime(g_syncTime);
    }
}

/*==============================================================================
 * Memory::Get —— 取记忆词(按次数降序)
 *============================================================================*/
std::vector<std::pair<std::wstring, int>> Memory::Get(const std::string& key)
{
    std::lock_guard<std::mutex> guard(g_lock);
    SyncLocked();                              // 别处学了新词就先同步

    std::vector<std::pair<std::wstring, int>> result;
    auto it = g_store.find(key);
    if (it != g_store.end())
    {
        for (const Member& m : it->second)
            result.push_back(std::make_pair(m.word, m.count));
    }
    return result;
}

/*==============================================================================
 * Memory::GetRecords —— 取记忆记录(含完整拼音,按次数降序)
 *============================================================================*/
std::vector<Memory::Record> Memory::GetRecords(const std::string& key)
{
    std::lock_guard<std::mutex> guard(g_lock);
    SyncLocked();                              // 别处学了新词就先同步

    std::vector<Record> result;
    auto it = g_store.find(key);
    if (it != g_store.end())
    {
        for (const Member& m : it->second)
            result.push_back(Record{ key, m.word, m.count, m.pinyin });
    }
    return result;
}

/*==============================================================================
 * Memory::All —— 取全部记忆记录(给模糊音匹配用,见 Memory.h)
 *============================================================================*/
std::vector<Memory::Record> Memory::All()
{
    std::lock_guard<std::mutex> guard(g_lock);
    SyncLocked();                              // 别处学了新词就先同步

    std::vector<Record> all;
    for (const auto& kv : g_store)
        for (const Member& m : kv.second)
            all.push_back(Record{ kv.first, m.word, m.count, m.pinyin });
    return all;
}

/*==============================================================================
 * Memory::Add —— 记一次"这个拼音 -> 用户选了这个词"
 *============================================================================*/
void Memory::Add(const std::string& key, const std::wstring& word,
                 const std::wstring& pinyin)
{
    if (key.empty() || word.empty())
        return;

    std::lock_guard<std::mutex> guard(g_lock);
    SyncLocked();                              // 先合并别处的记录,再累加

    WordList& list = g_store[key];
    bool found = false;
    for (Member& m : list)
    {
        if (m.word == word)                    // 这个词学过:次数 +1
        {
            ++m.count;
            if (!pinyin.empty())
                m.pinyin = pinyin;             // 补上/更新完整拼音(旧记录原来为空)
            found = true;
            break;
        }
    }
    if (!found)
        list.push_back(Member{ word, 1, pinyin });

    // 次数变了,重新按降序排(保证 Get 返回的顺序就是候选提升顺序)
    std::stable_sort(list.begin(), list.end(),
        [](const Member& a, const Member& b) { return a.count > b.count; });

    SaveLocked();
}

/*==============================================================================
 * Memory::Clear —— 清空全部记忆
 *============================================================================*/
void Memory::Clear()
{
    std::lock_guard<std::mutex> guard(g_lock);
    g_store.clear();

    // 把注册表里的值也删掉
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, KEY_WRITE, &hKey) == ERROR_SUCCESS)
    {
        RegDeleteValueW(hKey, kValueName);
        RegCloseKey(hKey);
    }
    QueryKeyTime(g_syncTime);                  // 记下删除后的修改时间
}
