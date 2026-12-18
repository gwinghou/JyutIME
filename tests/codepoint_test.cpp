/*==============================================================================
 * tests/codepoint_test.cpp —— 字数按"码点"计算的回归测试
 *
 * 背景:扩展 B 区粤字(𠮶 U+20C36、𨋢 U+282E2、𠸏 U+20E0F)在 UTF-16 里
 *       是代理对、占 2 个 wchar_t。如果代码用 wstring::size() 当字数,
 *       会出两类错:
 *         1) 单字候选判断("只要 1 个字")把它们误判成两个字 -> 单字候选漏掉;
 *         2) 字数过滤(候选字数 <= 打出来的字数)两边口径不一致 -> 误放行。
 *
 * 本测试用一份合成词典(不碰真实词典、不碰记忆/注册表)验证这两点:
 *   - 打 gojat 时,𠮶 应作为单字候选出现,且 inLen = 2(用掉 "go");
 *   - 3 个字的前缀候选"𠮶日呀"应被字数过滤掉;
 *   - 2 个字的整句候选"𠮶日"应保留。
 *
 * 注意:输入只可能是字母(声调数字不会出现在输入串里),所以合成词典的
 * 拼音列写成 go2/jat6 是为了让"完整拼音"好看,匹配键仍是 go/jat。
 *
 * 编译(在 VS 开发者命令行下,或直接跑 tests\build_and_run.cmd 之前的
 * 手动步骤):
 *   cl /nologo /EHsc /utf-8 /W3 codepoint_test.cpp ^
 *      "..\JyutIME\src\Dictionary.cpp" "..\JyutIME\src\OpenCc.cpp" ^
 *      "..\JyutIME\src\Settings.cpp" "..\JyutIME\src\Memory.cpp" ^
 *      /Fe:codepoint_test.exe /link user32.lib advapi32.lib
 *============================================================================*/

#include <windows.h>
#include <stdio.h>

#include <string>
#include <vector>

#include "../JyutIME/src/Dictionary.h"

// Dictionary.cpp / OpenCc.cpp 引用的全局变量(测试程序里给出定义)
HINSTANCE g_hInst       = nullptr;
LONG      g_dllRefCount = 0;

static int g_fail = 0;

// UTF-16 -> UTF-8(合成词典用)
static std::string Utf8(const std::wstring& w)
{
    if (w.empty())
        return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                        &s[0], n, nullptr, nullptr);
    return s;
}

/*---------------------------------------------------------------------------
 * 合成词典:𠮶(单字) / 日(单字) / 𠮶日呀(3 个字,只作为前缀候选)
 * 故意不放"𠮶日"整词条目,这样 go2jat6 会被切成两段、算出 typedChars = 2。
 *-------------------------------------------------------------------------*/
static const wchar_t* kDict =
    L"# 合成词典:验证代理对汉字的字数统计\n"
    L"\U00020C36\tgo2\t100\n"                 // 𠮶
    L"日\tjat6\t100\n"                        // 日
    L"\U00020C36日呀\tgo2 jat6 aa3\t100\n";   // 𠮶日呀(3 个字,前缀候选)

static void Expect(bool ok, const wchar_t* what)
{
    wprintf(L"  %-46ls : %ls\n", what, ok ? L"OK" : L"FAIL");
    if (!ok) ++g_fail;
}

int wmain()
{
    std::string dict = Utf8(kDict);
    if (!Dictionary::Instance().LoadFromText(dict.c_str(), dict.size()))
    {
        wprintf(L"合成词典加载失败\n");
        return 2;
    }

    std::vector<DictEntry> cands;
    // 不读记忆:避免用户的实时学习数据干扰;也确实不需要它
    Dictionary::Instance().Lookup(L"gojat", cands, 200, false);

    // 1) 单字候选:𠮶 必须出现,且记录"用掉输入开头 2 个字母"(go)
    const DictEntry* single = nullptr;
    for (const DictEntry& e : cands)
        if (e.word == L"\U00020C36") { single = &e; break; }

    Expect(single != nullptr, L"𠮶 作为单字候选出现");
    Expect(single != nullptr && single->inLen == 2, L"𠮶 的单字候选 inLen = 2(用掉 go)");

    // 2) 字数过滤:输入 2 个字(go + jat),3 个字的候选应被滤掉
    bool has3 = false, has2 = false;
    for (const DictEntry& e : cands)
    {
        if (e.word == L"\U00020C36日呀") has3 = true;   // 3 个字
        if (e.word == L"\U00020C36日")   has2 = true;   // 2 个字(整句候选)
    }
    Expect(!has3, L"3 个字的前缀候选「𠮶日呀」被字数过滤");
    Expect(has2, L"2 个字的整句候选「𠮶日」被保留");

    wprintf(L"\n%s (失败 %d 项)\n", g_fail == 0 ? L"全部通过" : L"存在失败", g_fail);
    return g_fail == 0 ? 0 : 1;
}