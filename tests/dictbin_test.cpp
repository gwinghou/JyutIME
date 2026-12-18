/*==============================================================================
 * tests/dictbin_test.cpp —— 预编译二进制词典(.bin + mmap)的校验测试
 *
 * 检查三件事:
 *   1) JyutIME\jyutping.dict.bin 与"由 jyutping.dict.yaml 现场编译出的映像"
 *      逐字节一致(防止改了词典/OpenCC 词表后忘了重新打包);
 *   2) LoadFromFile 走 CreateFileMapping/MapViewOfFile 只读映射后,
 *      查询结果与旧文本加载语义一致(常用词/繁简/模糊/造句/单字/扩展 B 区字);
 *   3) 打印映射加载耗时和加载前后私有内存,验证"映射几乎不占私有内存"。
 *
 * 编译:
 *   cl /nologo /EHsc /utf-8 /W3 dictbin_test.cpp ^
 *      "..\JyutIME\src\Dictionary.cpp" "..\JyutIME\src\DictBuilder.cpp" ^
 *      "..\JyutIME\src\OpenCc.cpp" "..\JyutIME\src\Settings.cpp" ^
 *      "..\JyutIME\src\Memory.cpp" ^
 *      /Fe:dictbin_test.exe /link user32.lib advapi32.lib psapi.lib
 *
 * 注意:Lookup(..., withMemory=false) 用于排除用户实时记忆的干扰。
 *============================================================================*/

#include <windows.h>
#include <psapi.h>
#include <stdio.h>

#include <cstring>
#include <string>
#include <vector>

#include "../JyutIME/src/DictBuilder.h"
#include "../JyutIME/src/DictFormat.h"
#include "../JyutIME/src/Dictionary.h"
#include "../JyutIME/src/OpenCc.h"

// Dictionary.cpp / OpenCc.cpp 引用的全局变量(测试程序里给出定义)
HINSTANCE g_hInst       = nullptr;
LONG      g_dllRefCount = 0;

static int g_fail = 0;

static void Expect(bool ok, const char* what)
{
    printf("  %-52s : %s\n", what, ok ? "OK" : "FAIL");
    if (!ok) ++g_fail;
}

static bool ReadAllBytes(const wchar_t* path, std::string& out)
{
    out.clear();
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > 0x7FFFFFFF)
    {
        CloseHandle(h);
        return false;
    }
    out.resize((size_t)size.QuadPart);
    DWORD got = 0;
    const BOOL ok = (size.QuadPart == 0)
        ? TRUE
        : ReadFile(h, &out[0], (DWORD)out.size(), &got, nullptr);
    CloseHandle(h);
    return ok && got == out.size();
}

static size_t PrivateBytes()
{
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
        return 0;
    return (size_t)pmc.PrivateUsage;
}

static size_t WorkingSetBytes()
{
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
        return 0;
    return (size_t)pmc.WorkingSetSize;
}

int wmain()
{
    // ---- 读源文件和 .bin ----
    std::string yaml, phrases, chars, bin;
    if (!ReadAllBytes(L"..\\JyutIME\\jyutping.dict.yaml", yaml))
    {
        printf("ERROR: cannot read jyutping.dict.yaml\n");
        return 2;
    }
    if (!ReadAllBytes(L"..\\opencc\\TSPhrases.txt", phrases) ||
        !ReadAllBytes(L"..\\opencc\\TSCharacters.txt", chars))
    {
        printf("ERROR: cannot read opencc tables\n");
        return 2;
    }
    if (!ReadAllBytes(L"..\\JyutIME\\jyutping.dict.bin", bin))
    {
        printf("ERROR: cannot read jyutping.dict.bin (run tools\\pack_dict.cmd first)\n");
        return 2;
    }

    // ---- 1) .bin 是否与 yaml 现场编译的结果逐字节一致 ----
    if (!OpenCc::Instance().LoadFromText(phrases.data(), phrases.size(),
                                         chars.data(), chars.size()))
    {
        printf("ERROR: OpenCc load failed\n");
        return 2;
    }
    std::vector<uint8_t> blob;
    if (!BuildDictBlob(yaml.data(), yaml.size(), blob))
    {
        printf("ERROR: BuildDictBlob failed\n");
        return 2;
    }
    Expect(blob.size() == bin.size() &&
           std::memcmp(blob.data(), bin.data(), bin.size()) == 0,
           "jyutping.dict.bin == fresh build from yaml");

    // ---- 2) 只读映射加载 + 测量 ----
    const size_t priv0  = PrivateBytes();
    const size_t ws0    = WorkingSetBytes();

    LARGE_INTEGER freq{}, t0{}, t1{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    const bool loaded = Dictionary::Instance().LoadFromFile(L"..\\JyutIME\\jyutping.dict.bin");
    QueryPerformanceCounter(&t1);
    Expect(loaded, "Dictionary::LoadFromFile (mmap) succeeded");

    const double loadMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
    const size_t priv1 = PrivateBytes();
    const size_t ws1   = WorkingSetBytes();
    printf("  load(mmap) = %.3f ms | private: %zu KB -> %zu KB (+%lld KB) | working set: %zu KB -> %zu KB\n",
           loadMs, priv0 / 1024, priv1 / 1024, (long long)(priv1 - priv0) / 1024,
           ws0 / 1024, ws1 / 1024);

    if (!loaded)
        return 1;

    Expect(Dictionary::Instance().size() == 179672, "entry count == 179672");

    std::vector<DictEntry> cands;

    // ---- 3) 常用词 / 拼音 / inLen ----
    Dictionary::Instance().Lookup(L"neihou", cands, 200, false);
    Expect(!cands.empty() && cands[0].word == L"\u4F60\u597D" && cands[0].inLen == 6,
           "neihou -> 你好 first, inLen=6");
    Expect(!cands.empty() && cands[0].pinyin == L"nei5 hou2",
           "neihou -> pinyin nei5 hou2");

    Dictionary::Instance().Lookup(L"mgoi", cands, 200, false);
    bool hasMgoi = false;
    for (const DictEntry& e : cands)
        if (e.word == L"\u5514\u8A72" || e.word == L"\u5514\u8BE5") { hasMgoi = true; break; }
    Expect(hasMgoi, "mgoi -> 唔該/唔该 present");

    // ---- 4) 长句候选 ----
    Dictionary::Instance().Lookup(L"neihousikfaan", cands, 200, false);
    Expect(!cands.empty() &&
           (cands[0].word == L"\u4F60\u597D\u98DF\u98EF" ||
            cands[0].word == L"\u4F60\u597D\u98DF\u996D") &&
           cands[0].pinyin == L"nei5 hou2 sik6 faan6",
           "neihousikfaan -> sentence 你好食飯/你好食饭 first");

    // ---- 5) 扩展 B 区单字候选:lip -> 𨋢(简体显示为 䢂,见 opencc\TSCharacters.txt) ----
    Dictionary::Instance().Lookup(L"lip", cands, 200, false);
    bool hasLip = false;
    for (const DictEntry& e : cands)
        if ((e.word == L"\U000282E2" || e.word == L"\u4882") && e.inLen == 3)
        {
            hasLip = true;
            break;
        }
    Expect(hasLip, "lip -> 𨋢/䢂 single candidate with inLen=3");

    // ---- 6) 模糊拼音:k/kw -> 打 kan 能出 kwan 的词 ----
    FuzzyRules kwOnly;
    kwOnly.kw = true;
    Dictionary::Instance().Lookup(L"kan", cands, 200, false, &kwOnly);
    bool hasKwan = false;
    for (const DictEntry& e : cands)
        if (e.key == "kwan") { hasKwan = true; break; }
    Expect(hasKwan, "fuzzy kw: kan -> candidates with key kwan");

    // 查询后再看一次内存(映射页被访问后仍在共享文件页里,私有内存不应明显增长)
    const size_t priv2 = PrivateBytes();
    printf("  private after lookups: %zu KB (+%lld KB vs before load)\n",
           priv2 / 1024, (long long)(priv2 - priv0) / 1024);

    printf("\n%s (failures: %d)\n", g_fail == 0 ? "ALL PASSED" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
}