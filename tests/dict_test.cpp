/*==============================================================================
 * tests/dict_test.cpp —— 词典引擎独立测试
 *
 * 用法:  dict_test.exe [词典文件路径]
 * 编译(cl,在 VS2019 开发者命令行下):
 *   cl /EHsc /utf-8 dict_test.cpp ..\JyutIME\src\Dictionary.cpp /Fe:dict_test.exe
 *============================================================================*/

#include <windows.h>
#include <stdio.h>
#include <fcntl.h>
#include <io.h>

#include <chrono>
#include <string>
#include <vector>

#include "../JyutIME/src/Dictionary.h"
#include "../JyutIME/src/OpenCc.h"
#include "../JyutIME/src/Settings.h"
#include "../JyutIME/src/Memory.h"

// Dictionary.cpp 引用了这两个全局变量,测试程序里给出定义
HINSTANCE g_hInst       = nullptr;
LONG      g_dllRefCount = 0;

/*---------------------------------------------------------------------------
 * 读整个文件到内存(stdio 实现,UTF-8 原样读入)
 *-------------------------------------------------------------------------*/
static bool ReadWholeFile(const char* path, std::string& out)
{
    FILE* fp = nullptr;
    if (fopen_s(&fp, path, "rb") != 0 || fp == nullptr)
        return false;
    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    out.resize((size_t)len);
    size_t got = len > 0 ? fread(&out[0], 1, (size_t)len, fp) : 0;
    fclose(fp);
    out.resize(got);
    return got == (size_t)len;
}

static int g_fail = 0;

/*---------------------------------------------------------------------------
 * 打印某个输入的候选列表(含常用度得分)
 *-------------------------------------------------------------------------*/
/*---------------------------------------------------------------------------
 * 测试默认规则:模糊拼音全部关闭。
 * 模糊规则直接作为参数传给 Lookup(不读注册表),所以测试结果不受用户
 * 实时修改设置的影响,也不会把用户勾好的模糊选项改掉。
 *-------------------------------------------------------------------------*/
static const FuzzyRules kNoFuzzy;

/*---------------------------------------------------------------------------
 * 演示:打出前 n 个候选(withMemory=false 忽略记忆,
 * 避免真人边打字边跑测试时,实时学习数据干扰结果)
 *-------------------------------------------------------------------------*/
static void Show(const wchar_t* label, const wchar_t* input, size_t n = 8,
                 bool withMemory = false, const FuzzyRules* rules = &kNoFuzzy)
{
    std::vector<DictEntry> cands;
    Dictionary::Instance().Lookup(input, cands, 200, withMemory, rules);
    wprintf(L"  %-8ls %-10ls ->", label, input);
    for (size_t i = 0; i < cands.size() && i < n; ++i)
        wprintf(L" %ls(%d)", cands[i].word.c_str(), cands[i].score);
    wprintf(L"\n");
}

/*---------------------------------------------------------------------------
 * 断言:候选列表第 index 名(0 起)应为某词
 *-------------------------------------------------------------------------*/
static void ExpectAt(const wchar_t* input, size_t index, const wchar_t* expect,
                     bool withMemory = false, const FuzzyRules* rules = &kNoFuzzy)
{
    std::vector<DictEntry> cands;
    Dictionary::Instance().Lookup(input, cands, 200, withMemory, rules);
    bool ok = index < cands.size() && cands[index].word == expect;
    wprintf(L"  [%ls] 第 %u 名应为 %-6ls : %-6ls  %ls\n",
            input, (unsigned)(index + 1), expect,
            index < cands.size() ? cands[index].word.c_str() : L"(无)",
            ok ? L"OK" : L"FAIL");
    if (!ok) ++g_fail;
}

/*---------------------------------------------------------------------------
 * 断言:候选列表第 index 名(0 起)的完整拼音(带声调)应为某串
 * 用于"候选窗显示完整拼音"功能:拼音来自词典第二列(如 nei5 hou2)
 *-------------------------------------------------------------------------*/
static void ExpectPinyin(const wchar_t* input, size_t index, const wchar_t* expect,
                         bool withMemory = false, const FuzzyRules* rules = &kNoFuzzy)
{
    std::vector<DictEntry> cands;
    Dictionary::Instance().Lookup(input, cands, 200, withMemory, rules);
    bool ok = index < cands.size() && cands[index].pinyin == expect;
    wprintf(L"  [%ls] 第 %u 名的拼音应为 %-16ls : %-16ls  %ls\n",
            input, (unsigned)(index + 1), expect,
            index < cands.size() ? cands[index].pinyin.c_str() : L"(无)",
            ok ? L"OK" : L"FAIL");
    if (!ok) ++g_fail;
}

/*---------------------------------------------------------------------------
 * 断言:候选列表前 topN 名内应包含某词
 *-------------------------------------------------------------------------*/
static void ExpectIn(const wchar_t* input, const wchar_t* expect, size_t topN,
                     bool withMemory = false, const FuzzyRules* rules = &kNoFuzzy)
{
    std::vector<DictEntry> cands;
    Dictionary::Instance().Lookup(input, cands, 200, withMemory, rules);
    size_t pos = (size_t)-1;
    for (size_t i = 0; i < cands.size(); ++i)
        if (cands[i].word == expect) { pos = i; break; }
    bool ok = pos != (size_t)-1 && pos < topN;
    wprintf(L"  [%ls] 前 %u 名内应含 %-6ls : ", input, (unsigned)topN, expect);
    if (pos == (size_t)-1)
        wprintf(L"(未找到)");
    else
        wprintf(L"第 %u 名", (unsigned)(pos + 1));
    wprintf(L"  %ls\n", ok ? L"OK" : L"FAIL");
    if (!ok) ++g_fail;
}

/*---------------------------------------------------------------------------
 * 断言:候选列表前 topN 名内"不应"包含某词
 *-------------------------------------------------------------------------*/
static void ExpectNotIn(const wchar_t* input, const wchar_t* expect, size_t topN,
                        bool withMemory = false, const FuzzyRules* rules = &kNoFuzzy)
{
    std::vector<DictEntry> cands;
    Dictionary::Instance().Lookup(input, cands, 200, withMemory, rules);
    size_t pos = (size_t)-1;
    for (size_t i = 0; i < cands.size(); ++i)
        if (cands[i].word == expect) { pos = i; break; }
    bool ok = (pos == (size_t)-1) || pos >= topN;
    wprintf(L"  [%ls] 前 %u 名内不应含 %-6ls : %ls  %ls\n",
            input, (unsigned)topN, expect,
            pos == (size_t)-1 ? L"(未出现)" : L"(出现了)",
            ok ? L"OK" : L"FAIL");
    if (!ok) ++g_fail;
}

int wmain(int argc, wchar_t** argv)
{
    // 控制台输出用 UTF-8,保证中文不乱码
    SetConsoleOutputCP(65001);
    _setmode(_fileno(stdout), _O_U8TEXT);

    // ---- 1) 加载词典(先灌 OpenCC 繁->简词表) ----
    const wchar_t* path = (argc > 1) ? argv[1] : L"..\\JyutIME\\jyutping.dict.yaml";
    char pathA[MAX_PATH * 2] = {};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, pathA, sizeof(pathA) - 1, nullptr, nullptr);

    std::string ocPhrases, ocChars, text;
    if (!ReadWholeFile("..\\opencc\\TSPhrases.txt", ocPhrases) ||
        !ReadWholeFile("..\\opencc\\TSCharacters.txt", ocChars))
    {
        wprintf(L"读不到 opencc\\ 下的词表文件\n");
        return 2;
    }
    OpenCc::Instance().LoadFromText(ocPhrases.data(), ocPhrases.size(),
                                    ocChars.data(), ocChars.size());

    if (!ReadWholeFile(pathA, text))
    {
        wprintf(L"读不到词典文件: %ls\n", path);
        return 2;
    }

    auto t0 = std::chrono::steady_clock::now();
    if (!Dictionary::Instance().LoadFromText(text.data(), text.size()))
    {
        wprintf(L"词典解析失败\n");
        return 2;
    }
    auto t1 = std::chrono::steady_clock::now();
    wprintf(L"词典加载: %u 条词条, 用时 %u ms\n",
            (unsigned)Dictionary::Instance().size(),
            (unsigned)std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());

    // ---- 2) 候选排序一览 ----
    Memory::Clear();          // 记忆会改变候选排序,先清空保证测试确定性
    // 模糊拼音/简繁都存注册表(设置程序随时可改、立即生效),
    // 测试要确定的结果,这里全部钉死
    Settings::SetOutputTraditional(false);   // 上屏字体仍按设置(简/繁)测,先固定简体
    wprintf(L"\n[候选排序]\n");
    Show(L"单音节", L"nei");
    Show(L"单音节", L"hou");
    Show(L"单音节", L"ngo");
    Show(L"单音节", L"keoi");
    Show(L"单音节", L"ge");
    Show(L"单音节", L"sik");
    Show(L"单音节", L"hai");
    Show(L"单音节", L"m");
    Show(L"多音节", L"neihou");
    Show(L"带分隔符", L"nei'hou");
    Show(L"前缀提示", L"neih");

    // ---- 3) 排序断言 ----
    wprintf(L"\n[排序断言]\n");
    ExpectAt(L"neihou", 0, L"你好");
    ExpectAt(L"nei'hou", 0, L"你好");
    ExpectIn(L"neihou", L"你", 200);      // 词语后面也列单字(你 = nei)
    ExpectIn(L"neihou", L"泥", 200);      // 泥 = nei
    ExpectIn(L"nei", L"你", 5);
    ExpectIn(L"hou", L"好", 5);
    ExpectIn(L"ngo", L"我", 3);
    ExpectIn(L"keoi", L"佢", 3);
    ExpectIn(L"ge", L"嘅", 3);
    ExpectIn(L"sik", L"食", 5);
    ExpectIn(L"hai", L"系", 5);
    ExpectIn(L"mgoi", L"唔该", 3);
    // 字数过滤:打"nei"(1个字)时不出两个字的词;打"neih"(差一个字母)时又能出
    ExpectNotIn(L"nei", L"你好", 200);
    ExpectIn(L"neih", L"你好", 200);

    // ---- 3) 繁->简转换正确性(OpenCC 词表 + 按词义修正) ----
    wprintf(L"\n[繁->简转换]\n");
    ExpectIn(L"zyuzok",    L"著作", 5);   // "著"写字义保留
    ExpectIn(L"zoeksaam",  L"着衫", 3);   // "著"穿义作"着"
    ExpectIn(L"dakzing",   L"特征", 3);   // 特徵 -> 特征
    ExpectIn(L"manzingming", L"文徵明", 3); // 人名保留"徵"
    ExpectIn(L"zehau",     L"借口", 3);   // 藉口 -> 借口
    ExpectIn(L"longzik",   L"狼藉", 3);   // "狼藉"保留"藉"
    ExpectIn(L"haumin",    L"后面", 3);   // 後面 -> 后面
    ExpectIn(L"sammo",     L"什么", 3);   // 什麼 -> 什么
    ExpectIn(L"zungji",    L"钟意", 8);   // 鍾意 -> 钟意(同音词多,排名稍后)
    ExpectIn(L"hoifaat",   L"开发", 3);   // 開發 -> 开发

    // ---- 4) 繁体模式(设置里的"上屏字体") ----
    wprintf(L"\n[繁体模式]\n");
    Settings::SetOutputTraditional(true);
    ExpectAt(L"neihou", 0, L"你好");      // 不涉及繁简的词不变
    ExpectIn(L"mgoi", L"唔該", 3);        // 词典原样(繁体)
    ExpectIn(L"zyuzok", L"著作", 5);      // 著作
    ExpectIn(L"zoeksaam", L"著衫", 3);    // 著衫(不是"着衫")
    ExpectIn(L"dakzing", L"特徵", 3);     // 特徵(不是"特征")
    Settings::SetOutputTraditional(false); // 恢复默认简体
    ExpectIn(L"mgoi", L"唔该", 3);        // 恢复后又是简体

    // ---- 5) 模糊拼音(每个开关独立;规则直接作为参数传给 Lookup) ----
    // 注意:不写注册表,所以测试不会改掉用户勾好的模糊选项,
    // 结果也不会被用户实时修改的设置干扰(规则只来自这里的变量)
    wprintf(L"\n[模糊拼音]\n");
    FuzzyRules fzKW;   fzKW.kw  = true;   // 只开 k/kw
    FuzzyRules fzGW;   fzGW.gw  = true;   // 只开 g/gw
    FuzzyRules fzAA;   fzAA.aa  = true;   // 只开 a/aa 韵腹系列
    FuzzyRules fzNL;   fzNL.nl  = true;   // 只开 n/l 声母
    FuzzyRules fzOE;   fzOE.oe  = true;   // 只开 oe/eo 韵腹系列
    FuzzyRules fzNAS;  fzNAS.nas = true;  // 只开鼻音单独韵母 m/ng

    ExpectNotIn(L"gong", L"广", 200);     // 不模糊:gong 出不了"廣(gwong)"
    ExpectNotIn(L"kan",  L"群", 200);     // 不模糊:kan  出不了"群(kwan)"
    ExpectNotIn(L"dan",  L"单", 200);     // 不模糊:dan  出不了"單(daan)"
    ExpectNotIn(L"bak",  L"白", 200);     // 不模糊:bak  出不了"白(baak)"

    ExpectIn(L"kan",  L"群", 20, false, &fzKW);      // kan  出"群(kwan)"
    ExpectIn(L"kwan", L"勤", 20, false, &fzKW);      // 反向:kwan 出"勤(kan)"
    ExpectNotIn(L"gong", L"广", 200, false, &fzKW);  // g/gw 没开:廣(gwong)照样出不了
    ExpectNotIn(L"kan", L"群", 200);                 // 不传规则:恢复精确

    ExpectIn(L"gong",  L"广", 20, false, &fzGW);     // gong  出"廣(gwong)"
    ExpectIn(L"gwong", L"讲", 20, false, &fzGW);     // 反向:gwong 出"講(gong)"
    ExpectNotIn(L"kan", L"群", 200, false, &fzGW);   // k/kw 没开:群(kwan)照样出不了
    ExpectNotIn(L"gong", L"广", 200);

    ExpectIn(L"dan", L"单", 20, false, &fzAA);       // dan  出"單(daan)"
    ExpectIn(L"dai", L"大", 20, false, &fzAA);       // dai  出"大(daai)"
    ExpectIn(L"bak", L"白", 20, false, &fzAA);       // bak  出"白(baak)"(ak/aak)
    ExpectNotIn(L"dan", L"单", 200);                 // 不传规则:恢复精确

    ExpectIn(L"lei", L"你", 20, false, &fzNL);       // lei  出"你(nei)"
    ExpectIn(L"nei", L"李", 20, false, &fzNL);       // 反向:nei 出"李(lei)"
    ExpectIn(L"lou", L"脑", 20, false, &fzNL);       // lou  出"腦(nou)"
    ExpectNotIn(L"lei", L"你", 200);

    ExpectIn(L"heo",   L"靴", 20, false, &fzOE);     // eo   出"靴(hoe)"
    ExpectIn(L"loei",  L"雷", 20, false, &fzOE);     // oei  出"雷(leoi)"
    ExpectIn(L"zoen",  L"津", 20, false, &fzOE);     // oen  出"津(zeon)"
    ExpectIn(L"loet",  L"律", 20, false, &fzOE);     // oet  出"律(leot)"
    ExpectIn(L"heong", L"香", 20, false, &fzOE);     // eong 出"香(hoeng)"
    ExpectIn(L"jeok",  L"约", 20, false, &fzOE);     // eok  出"約(joek)"
    ExpectNotIn(L"heo", L"靴", 200);

    ExpectIn(L"ng",    L"唔", 20, false, &fzNAS);    // ng    出"唔(m)"
    ExpectIn(L"m",     L"五", 20, false, &fzNAS);    // 反向:m 出"五(ng)"(全靠本规则)
    ExpectIn(L"nggoi", L"唔该", 20, false, &fzNAS);  // 词里同样:nggoi 出"唔該(mgoi)"
    ExpectIn(L"ngo",   L"我", 5,  false, &fzNAS);    // 我(ngo)是声母 ng,不受影响
    // 关掉就恢复精确。注意:不能反向断言"ng 不出唔"——词典里"唔"本身
    // 就有 m/ng 两行异读,"唔"读 ng 是词典事实,与本开关无关
    ExpectNotIn(L"m", L"五", 200);        // m 出不了"五(五只有 ng 音)"

    // ---- 6) 长句:整句拼音自动切成词典里的词拼句 ----
    wprintf(L"\n[长句]\n");
    ExpectAt(L"neihousikfaan", 0, L"你好食饭");  // 你好 + 食饭
    ExpectAt(L"neihousik", 0, L"你好食");        // 最后一段没打完也先拼好
    ExpectAt(L"mgoineihou", 0, L"唔该你好");      // 唔該 + 你好
    Settings::SetOutputTraditional(true);
    ExpectAt(L"neihousikfaan", 0, L"你好食飯");  // 繁体模式拼繁体
    Settings::SetOutputTraditional(false);

    // ---- 6b) 候选的完整拼音(带声调;候选窗的"显示完整拼音"选项用) ----
    wprintf(L"\n[完整拼音]\n");
    ExpectPinyin(L"nei", 0, L"nei5");                 // 你
    ExpectPinyin(L"neihou", 0, L"nei5 hou2");         // 你好
    ExpectPinyin(L"mgoi", 0, L"m4 goi1");             // 唔该
    ExpectPinyin(L"neihousikfaan", 0, L"nei5 hou2 sik6 faan6");  // 整句:你好食饭

    // ---- 7) 记忆:上屏过的词提到第一,用户造词也能出 ----
    // (这几个断言要用记忆,显式传 withMemory=true)
    wprintf(L"\n[记忆]\n");
    Memory::Add("nei", L"\x5462");                 // 学:打 nei 时选了"呢"
    ExpectAt(L"nei", 0, L"\x5462", true);          // 记忆词升到第一
    ExpectAt(L"nei", 1, L"\x4F60", true);          // 原第一"你"退居第二
    Memory::Add("neihou", L"\x4F60\x4F60", L"nei5 nei5"); // 学用户造词,连同完整拼音
    ExpectAt(L"neihou", 0, L"\x4F60\x4F60", true); // 候选最前补出这个词
    // 用户造词的拼音要和普通候选一样带声调(来自记忆里存的完整拼音)
    ExpectPinyin(L"neihou", 0, L"nei5 nei5", true);

    // 旧版记忆记录没有第四列拼音:按单字读音把拼音补出来
    // ("泥泥"不在词典里;记忆键 neinei 切成 nei + nei,泥读 nei6)
    Memory::Add("neinei", L"\u6CE5\u6CE5");
    ExpectPinyin(L"neinei", 0, L"nei6 nei6", true);

    Memory::Clear();                               // 清空后恢复原排序
    ExpectAt(L"nei", 0, L"\x4F60");
    ExpectAt(L"neihou", 0, L"\x4F60\x597D");

    // ---- 8) 性能:连续查 5000 次 ----
    const wchar_t* keys[] = { L"nei", L"neihou", L"hou", L"sik", L"go",
                              L"jat", L"hai", L"mgoi", L"keoi", L"zing" };
    auto t2 = std::chrono::steady_clock::now();
    std::vector<DictEntry> cands;
    for (int i = 0; i < 5000; ++i)
        Dictionary::Instance().Lookup(keys[i % 10], cands, 200);
    auto t3 = std::chrono::steady_clock::now();
    wprintf(L"\n[性能] 5000 次查词共 %u ms (平均 %.3f ms/次)\n",
            (unsigned)std::chrono::duration_cast<std::chrono::milliseconds>(t3 - t2).count(),
            std::chrono::duration_cast<std::chrono::duration<double>>(t3 - t2).count() * 1000.0 / 5000.0);

    wprintf(L"\n%s (失败 %d 项)\n", g_fail == 0 ? L"全部通过" : L"存在失败", g_fail);
    return g_fail == 0 ? 0 : 1;
}
