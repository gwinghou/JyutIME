/*==============================================================================
 * Dictionary.cpp —— 粤拼词典的加载与查词实现
 *
 * 词典数据内嵌在 DLL 的 RCDATA 资源里(见 JyutIME.rc),
 * 第一次查词时才解析(懒加载),之后全部驻留内存。
 *
 * 两个关键细节:
 *   1) 增补平面汉字(如 𠸏 𠰠)在 UTF-16 里是"代理对",占 2 个 wchar_t。
 *      统计字数/字频时必须按"码点"计算,否则这些生僻字会被误当成
 *      "两个字的词组",统计结果完全错乱。
 *   2) 常用度 = 词组区字频 + 人工常用字表加成。
 *      只用字频的话"區"(書面詞多,1320 次)会压过"佢"(口语字,125 次),
 *      所以再加一张粤语口语常用字表把常用字顶上去。
 *============================================================================*/

#include <windows.h>

#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "Dictionary.h"
#include "Globals.h"
#include "Memory.h"
#include "OpenCc.h"
#include "Settings.h"
#include "resource.h"

/*==============================================================================
 * 常用字表:越靠前越常用(粤语口语高频字)
 *
 * 作用:表内第 r 个字得到 (表长 - r) * 200 的常用度加成。
 * 表内任意字的加成都远大于字频差距,保证 嘅/佢/唔/係 这类口语字排最前;
 * 表内字之间仍可由字频微调先后。
 *============================================================================*/
static const wchar_t kCommonChars[] =
    L"嘅唔係我你佢好咗呢個有冇喺到都啲乜嘢無就話要會咁得可以同埋"
    L"嚟返畀知想做去仲先但為所如果樣點睇嗰俾嗌哋人時東西食"
    L"講聽見大細上下多小事";

/*==============================================================================
 * 小工具:按"码点"遍历宽字符串
 *
 * 返回 s[i] 处的字符码点(代理对合并成一个码点),并把 i 前进到下一个字符。
 *============================================================================*/
static uint32_t NextCodePoint(const std::wstring& s, size_t& i)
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

// 统计字符串包含多少个"字符"(码点)
static size_t CodePointCount(const std::wstring& s)
{
    size_t i = 0, n = 0;
    while (i < s.size()) { NextCodePoint(s, i); ++n; }
    return n;
}

/*==============================================================================
 * 繁体 -> 简体转换
 *
 * 转换用 OpenCC 词表(见 OpenCc.h;词表数据在 opencc\ 文件夹,编译时内嵌),
 * 最长匹配的结果与 OpenCC 引擎一致。
 * 只有少量粤语口语词 OpenCC 词表没有覆盖,用下面的小修正表逐词补上;
 * 典型的"一繁对多简"问题它都处理好了(著作/土著保留"著",慰藉/狼藉
 * 保留"藉",魏徵/变徵保留"徵",藉口->借口、特徵->特征 等)。
 *============================================================================*/

// "著"字穿/着义的粤语口语词写"着"(OpenCC 对这些词保留"著"):
static const wchar_t* kZhuoWords[] = {
    L"著好", L"著衣", L"著紅鞋", L"著衫", L"著埋一條褲", L"著草", L"著草鞋",
    L"著起龍袍唔似太子", L"著緊", L"著數", L"著褲", L"著鴛鴦襪",
    L"著龍袍唔似太子", L"著褸",
};

// 人名、古乐音里的"徵"保留字形(OpenCC 会转成"征"):
static const wchar_t* kKeepZheng[] = {
    L"文徵明", L"陸徵祥", L"含宮咀徵", L"含商咀徵",
};

// "藉"字借义的词写"借"(OpenCC 单字默认保留"藉"):
static const wchar_t* kJieWords[] = {
    L"藉以", L"藉此", L"藉詞", L"藉詞推搪", L"藉資挹注", L"藉著", L"藉着",
};

// 判断词是否在修正表里
static bool InWordList(const std::wstring& word, const wchar_t* const* list,
                       size_t count)
{
    for (size_t i = 0; i < count; ++i)
        if (word == list[i])
            return true;
    return false;
}

// 把一个繁体词转换成简体(就地修改)
static void ToSimplified(std::wstring& word)
{
    if (word.empty())
        return;

    // ---- 第 1 步:OpenCC 词表转换(最长匹配) ----
    std::wstring out = OpenCc::Instance().Convert(word);

    // ---- 第 2 步:少量粤语口语词按词义修正 ----
    if (InWordList(word, kZhuoWords, _countof(kZhuoWords)))
    {
        for (wchar_t& c : out)                  // 著衫 -> 着衫
            if (c == L'著') c = L'着';
    }
    else if (InWordList(word, kKeepZheng, _countof(kKeepZheng)))
    {
        for (wchar_t& c : out)                  // 文徵明 -> 文徵明
            if (c == L'征') c = L'徵';
    }
    if (InWordList(word, kJieWords, _countof(kJieWords)))
    {
        for (wchar_t& c : out)                  // 藉以 -> 借以
            if (c == L'藉') c = L'借';
    }

    // ---- 第 3 步:极少数冷僻字词表里没有,逐字补上 ----
    for (wchar_t& c : out)
        if (c == L'搥') c = L'捶';             // 頭搥 -> 头捶

    word.swap(out);
}

/*==============================================================================
 * 单例
 *============================================================================*/
Dictionary& Dictionary::Instance()
{
    static Dictionary s_dict;
    return s_dict;
}

/*==============================================================================
 * EnsureLoaded —— 确保词典已加载(线程安全)
 *============================================================================*/
bool Dictionary::EnsureLoaded()
{
    if (loaded_)                 // 快速路径:已加载
        return true;

    static std::mutex s_mutex;   // 慢速路径加锁,防止两个线程同时解析
    std::lock_guard<std::mutex> lock(s_mutex);
    if (loaded_)
        return true;

    OpenCc::Instance().EnsureLoaded();   // 繁->简词表(内嵌资源)
    loaded_ = LoadFromResource();
    return loaded_;
}

/*==============================================================================
 * LoadFromResource —— 从 DLL 内嵌的 RCDATA 资源读取词典
 *============================================================================*/
bool Dictionary::LoadFromResource()
{
    // 找到名为 IDR_DICT 的 RCDATA 资源
    // (RT_RCDATA 本质是 MAKEINTRESOURCE(10),W 版本需要转成宽字符指针)
    HRSRC hrsrc = FindResourceW(g_hInst, MAKEINTRESOURCEW(IDR_DICT), (LPCWSTR)RT_RCDATA);
    if (hrsrc == nullptr)
        return false;

    HGLOBAL hglob = LoadResource(g_hInst, hrsrc);
    if (hglob == nullptr)
        return false;

    const char* data = (const char*)LockResource(hglob);
    DWORD size = SizeofResource(g_hInst, hrsrc);
    if (data == nullptr || size == 0)
        return false;

    return LoadFromText(data, (size_t)size);
}

// 模糊拼音归一化(实现在 Lookup 前面,加载时生成归一键也要用)
static std::string Canon(const std::string& key, const FuzzyRules& f);

/*==============================================================================
 * LoadFromText —— 解析 UTF-8 格式的词典文本
 *
 * 词典格式(Rime):每行 "词条 <TAB> 粤拼 <TAB> 百分数"
 *   - 第三列百分数没有意义,直接忽略;
 *   - 粤拼音节之间是空格,匹配前把空格去掉;
 *   - '#' 开头的注释、YAML 头等没有制表符的行会被自然跳过。
 *============================================================================*/
bool Dictionary::LoadFromText(const char* utf8Text, size_t bytes)
{
    if (utf8Text == nullptr || bytes == 0)
        return false;

    OpenCc::Instance().EnsureLoaded();   // 测试程序可先用 LoadFromText 灌好词表

    // ---- 1) 整段 UTF-8 -> UTF-16(词条要用宽字符) ----
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Text, (int)bytes, nullptr, 0);
    if (wlen <= 0)
        return false;
    std::wstring text;
    text.resize((size_t)wlen);
    MultiByteToWideChar(CP_UTF8, 0, utf8Text, (int)bytes, &text[0], wlen);

    // ---- 2) 逐行解析出"词条 + 粤拼键" ----
    entries_.clear();
    entries_.reserve(200000);

    size_t pos = 0;
    int order = 0;
    while (pos < text.size())
    {
        // 找行尾(兼容 \r\n 与 \n)
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos)
            eol = text.size();
        size_t lineEnd = eol;
        if (lineEnd > pos && text[lineEnd - 1] == L'\r')
            --lineEnd;

        // 只处理含制表符的数据行
        size_t tab1 = text.find(L'\t', pos);
        if (tab1 != std::wstring::npos && tab1 < lineEnd)
        {
            // 拼音列:第一个制表符之后,到第二个制表符(或行尾)为止
            size_t tab2 = text.find(L'\t', tab1 + 1);
            size_t pyEnd = (tab2 != std::wstring::npos && tab2 < lineEnd) ? tab2 : lineEnd;

            std::wstring word = text.substr(pos, tab1 - pos);

            // 拼音列同时做两件事:
            //   1) 原样(带声调数字、音节间空格)留作"完整拼音"显示,如 "nei5 hou2"
            //   2) 去掉声调数字和分隔符,做成纯小写字母的匹配键,如 "neihou"
            std::wstring pinyin;
            pinyin.reserve(pyEnd - tab1);
            std::string key;
            key.reserve(pyEnd - tab1);
            bool valid = true;
            for (size_t i = tab1 + 1; i < pyEnd; ++i)
            {
                wchar_t c = text[i];
                if (c >= L'A' && c <= L'Z')
                    c = c - L'A' + L'a';
                if (c == L' ' || c == L'\'')
                {
                    // 音节分隔符:匹配键不要,显示时留一个空格隔开音节
                    pinyin.push_back(L' ');
                }
                else if (c >= L'0' && c <= L'9')
                {
                    pinyin.push_back(c);            // 声调数字只用于显示,不参与匹配
                }
                else if (c >= L'a' && c <= L'z')
                {
                    key.push_back((char)c);
                    pinyin.push_back(c);
                }
                else
                {
                    valid = false;                  // 非法字符,整行丢弃
                    break;
                }
            }

            if (valid && !word.empty() && !key.empty())
            {
                // 两个字形:繁体存 word,简体存 wordSimp(OpenCC 转换)
                std::wstring simp = word;
                ToSimplified(simp);

                DictEntry e;
                e.word     = std::move(word);
                e.wordSimp = std::move(simp);
                e.pinyin   = std::move(pinyin);
                e.key      = std::move(key);
                e.ckey     = Canon(e.key, FuzzyRules::AllOn());  // 模糊归一键(全规则)
                e.score    = 0;
                e.order    = order++;
                entries_.push_back(std::move(e));
            }
        }

        pos = eol + 1;
    }

    Build();
    return !entries_.empty();
}

/*==============================================================================
 * Build —— 计算常用度、去重、排序
 *============================================================================*/
void Dictionary::Build()
{
    // ---- 1) 统计"词组区"(两个字及以上)每个字出现的次数 ----
    std::unordered_map<uint32_t, int> value;
    value.reserve(30000);

    for (const DictEntry& e : entries_)
    {
        if (CodePointCount(e.word) >= 2)           // 单字条目不参与统计
        {
            size_t i = 0;
            while (i < e.word.size())
                ++value[NextCodePoint(e.word, i)];
        }
    }

    // ---- 2) 加上人工常用字表的加成 ----
    const int kListLen = (int)(sizeof(kCommonChars) / sizeof(wchar_t) - 1);
    for (int r = 0; r < kListLen; ++r)
        value[(uint32_t)kCommonChars[r]] += (kListLen - r) * 200;

    // ---- 3) 每条词条的常用度 = 各字常用度的平均值 ----
    for (DictEntry& e : entries_)
    {
        size_t i = 0;
        int sum = 0, n = 0;
        while (i < e.word.size())
        {
            uint32_t cp = NextCodePoint(e.word, i);
            auto it = value.find(cp);
            if (it != value.end())
                sum += it->second;
            ++n;
        }
        e.score = (n > 0) ? (sum / n) : 0;
    }

    // ---- 4) 一次排序完成"去重 + 排列":
    //        key 升序;同 key 内常用度降序;同分按词条、按文件顺序稳定。
    //        相同(词条+拼音)的重复条目得分相同、排序后必然相邻,直接去重。----
    std::sort(entries_.begin(), entries_.end(),
        [](const DictEntry& a, const DictEntry& b)
        {
            if (a.key != b.key)     return a.key < b.key;
            if (a.score != b.score) return a.score > b.score;
            if (a.word != b.word)   return a.word < b.word;
            return a.order < b.order;
        });
    entries_.erase(
        std::unique(entries_.begin(), entries_.end(),
            [](const DictEntry& a, const DictEntry& b)
            {
                return a.key == b.key && a.word == b.word;
            }),
        entries_.end());

    // ---- 4b) 单字读音索引:给"用户造词显示拼音"用(见 UserWordPinyin) ----
    //   汉字(码位) -> 这个字的所有单字词条;同一个字可能有几个读音(多行)
    singles_.clear();
    for (const DictEntry& e : entries_)
    {
        if (CodePointCount(e.word) != 1)
            continue;                              // 只要单字
        size_t i = 0;
        uint32_t cp = NextCodePoint(e.word, i);
        singles_[cp].push_back(&e);
    }
    for (auto& kv : singles_)
    {
        std::stable_sort(kv.second.begin(), kv.second.end(),
            [](const DictEntry* a, const DictEntry* b)
            { return a->score > b->score; });      // 常用读音排前面
    }

    // ---- 5) 建"模糊归一键"索引:按 ckey 升序的指针表,模糊匹配时圈范围用 ----
    byCanon_.resize(entries_.size());
    for (size_t i = 0; i < entries_.size(); ++i)
        byCanon_[i] = &entries_[i];
    std::sort(byCanon_.begin(), byCanon_.end(),
        [](const DictEntry* a, const DictEntry* b)
        {
            if (a->ckey != b->ckey) return a->ckey < b->ckey;
            return a->order < b->order;
        });
}

/*==============================================================================
 * IsSyllabicNg —— 判断 key[i..] 的 "ng" 是不是"单独成音节的鼻音韵母"(如"五"ng)
 *
 * 判据:前面是音节边界(开头或辅音)、后面也是(结尾或辅音)。
 *   - ng 在韵尾时(hoeng/saang)前面是元音 -> 不是,不能合并;
 *   - ng 是声母时(我 ngo / 雅 ngaa)后面是元音 -> 不是,不能合并。
 *============================================================================*/
static bool IsSyllabicNg(const std::string& key, size_t i)
{
    auto isVowel = [](char c) {
        return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
    };
    const bool prevOk = (i == 0) || !isVowel(key[i - 1]);
    const bool nextOk = (i + 2 >= key.size()) || !isVowel(key[i + 2]);
    return prevOk && nextOk;
}

/*==============================================================================
 * 模糊拼音归一化
 *
 * 把粤拼键里的模糊对合并成代表形;"输入"和"词库"两边用同一个规则归一后
 * 再比较,模糊对就自然不分了(每对都是独立开关,见 FuzzyRules):
 *   声母:kw -> k        (开 k/kw 时:打 kan 也能出"群 kwan"的词)
 *   声母:gw -> g        (开 g/gw 时:打 gong 也能出"廣 gwong"的词)
 *   韵腹:aa -> a(aa 系列全部合并:a/aa、ai/aai、au/aau、ak/aak……)
 *   声母:l -> n         (打 lei 也能出"你 nei"的词)
 *   韵腹:eo -> oe(oe/eo 系列互通,一对归一就覆盖 6 种组合:
 *         打 "heo" 也能出"靴(hoe)"、"loei" 也能出"雷(leoi)"、
 *         "zoen" 也能出"津(zeon)"、"loet" 也能出"律(leot)"、
 *         "heong" 也能出"香(hoeng)"、"jeok" 也能出"約(joek)")
 *   鼻音:ng -> m(只限单独成音节的鼻音韵母:
 *         打 "ng" 也能出"唔(m)"、打 "m" 也能出"五(ng)"、
 *         打 "nggoi" 也能出"唔該(mgoi)";韵尾和声母不受影响)
 *============================================================================*/
static std::string Canon(const std::string& key, const FuzzyRules& f)
{
    std::string r;
    r.reserve(key.size());
    for (size_t i = 0; i < key.size(); )
    {
        if (i + 1 < key.size() && key[i + 1] == 'w' &&
            ((f.kw && key[i] == 'k') || (f.gw && key[i] == 'g')))
        {
            r.push_back(key[i]);              // kw -> k(k/kw);gw -> g(g/gw)
            i += 2;
        }
        else if (f.oe && key[i] == 'e' && i + 1 < key.size() && key[i + 1] == 'o')
        {
            // eo -> oe:oe/oei/oen/oet/oeng/oek 与 eo/eoi/eon/eot/eong/eok
            // 全部归一(输入和词库同规则,所以双向都能匹配上)
            r.push_back('o');
            r.push_back('e');
            i += 2;
        }
        else if (f.aa && key[i] == 'a' && i + 1 < key.size() && key[i + 1] == 'a')
        {
            r.push_back('a');                 // aa -> a
            i += 2;
        }
        else if (f.nl && key[i] == 'l')
        {
            // l 并入 n。方向只能是 l -> n:粤拼的韵尾只有 m/n/ng/p/t/k,
            // 若把 n 并进 l 会误伤韵尾(如 daan);而 l 只出现在声母位,安全。
            r.push_back('n');
            ++i;
        }
        else if (f.nas && key[i] == 'n' && i + 1 < key.size() && key[i + 1] == 'g'
                 && IsSyllabicNg(key, i))
        {
            // 单独韵母 ng 并入 m("五" ng -> m;"唔" m 原样即为同形)
            r.push_back('m');
            i += 2;
        }
        else
        {
            r.push_back(key[i]);
            ++i;
        }
    }
    return r;
}

/*==============================================================================
 * FindWord —— 找"拼音键恰好等于 letters"的最佳词条(找不到返回 nullptr)
 * 匹配用和 Lookup 相同的模糊归一规则:开了哪几项模糊,就按哪几项归一比较。
 *============================================================================*/
const DictEntry* Dictionary::FindWord(const std::string& letters,
                                      const FuzzyRules& f) const
{
    // 全规则归一键圈范围(全规则合并得最多,真匹配一定落在范围内)
    const std::string poolKey = Canon(letters, FuzzyRules::AllOn());
    const std::string wantKey = Canon(letters, f);
    const bool fuzzy = f.any();

    auto itLow = std::lower_bound(byCanon_.begin(), byCanon_.end(), poolKey,
        [](const DictEntry* e, const std::string& k) { return e->ckey < k; });

    // 归一键相等的区间里找"当前规则下也相等"且最常用的
    const DictEntry* best = nullptr;
    for (auto it = itLow; it != byCanon_.end(); ++it)
    {
        const DictEntry* e = *it;
        if (e->ckey != poolKey)
            break;

        const std::string tmp = fuzzy ? Canon(e->key, f) : std::string();
        const std::string& active = fuzzy ? tmp : e->key;
        if (active == wantKey && (best == nullptr || e->score > best->score))
            best = e;
    }
    return best;
}

/*==============================================================================
 * FindPrefixWord —— 找"拼音键以 letters 开头"的最常用词条
 * 给"句子最后一个词还没打完"时猜词收尾用(打到 sikfa 就能猜出食飯)。
 *============================================================================*/
const DictEntry* Dictionary::FindPrefixWord(const std::string& letters,
                                            const FuzzyRules& f) const
{
    const std::string poolKey = Canon(letters, FuzzyRules::AllOn());
    const std::string wantKey = Canon(letters, f);
    const bool fuzzy = f.any();
    if (poolKey.empty())
        return nullptr;

    auto itLow = std::lower_bound(byCanon_.begin(), byCanon_.end(), poolKey,
        [](const DictEntry* e, const std::string& k) { return e->ckey < k; });

    const DictEntry* best = nullptr;
    size_t scanned = 0;
    for (auto it = itLow; it != byCanon_.end() && scanned < 1000; ++it, ++scanned)
    {
        const DictEntry* e = *it;
        if (e->ckey.size() < poolKey.size() ||
            e->ckey.compare(0, poolKey.size(), poolKey) != 0)
            break;                             // 前缀范围结束

        const std::string tmp = fuzzy ? Canon(e->key, f) : std::string();
        const std::string& active = fuzzy ? tmp : e->key;
        if (active.size() >= wantKey.size() &&
            active.compare(0, wantKey.size(), wantKey) == 0 &&
            (best == nullptr || e->score > best->score))
            best = e;
    }
    return best;
}

/*==============================================================================
 * UserWordPinyin —— 给用户造词拼出完整拼音
 *
 * 用户造词(如 3 秒内连续上屏"我""哋")在记忆里只有:
 *     拼音键 "ngodei" + 词 "我哋"
 * 没有词典里那种带声调、带音节空格的拼音。这里按"一个字一个音节"把键切开,
 * 每个字从词典的单字条里挑一个和它匹配的读音(能用当前模糊规则对上就算),
 * 再用动态规划找出能刚好用完整个键、总分最高的切法:
 *     "ngodei" -> "ngo"+"dei" -> 我(ngo5) + 哋(dei6) -> "ngo5 dei6"
 *
 * 优先选"输入和词典拼写完全一致"的切法(得分里的 10000000 奖励),
 * 其次看单字常用度;都行不通就返回空串,由调用方退回显示记忆键本身。
 *============================================================================*/
std::wstring Dictionary::UserWordPinyin(const std::wstring& word,
                                        const std::string& key,
                                        const FuzzyRules& f) const
{
    if (word.empty() || key.empty())
        return std::wstring();

    // 词按码点拆成一个个字
    std::vector<uint32_t> chars;
    for (size_t i = 0; i < word.size();)
        chars.push_back(NextCodePoint(word, i));
    const size_t n = chars.size();

    // 每个字都得有单字读音,否则拼不出来
    std::vector<std::vector<const DictEntry*>> readings(n);
    for (size_t i = 0; i < n; ++i)
    {
        auto it = singles_.find(chars[i]);
        if (it == singles_.end() || it->second.empty())
            return std::wstring();
        readings[i] = it->second;
    }

    const long long kBad = -1;
    const size_t m = key.size();
    // dp[i][j]:前 i 个字刚好用完 key 的前 j 个字母时的最高分
    std::vector<std::vector<long long>> dp(n + 1, std::vector<long long>(m + 1, kBad));
    std::vector<std::vector<int>> pickRead(n + 1, std::vector<int>(m + 1, -1));
    std::vector<std::vector<int>> pickLen(n + 1, std::vector<int>(m + 1, -1));
    dp[0][0] = 0;

    for (size_t i = 0; i < n; ++i)
    {
        for (size_t j = 0; j <= m; ++j)
        {
            if (dp[i][j] == kBad)
                continue;
            for (size_t r = 0; r < readings[i].size(); ++r)
            {
                const DictEntry* e = readings[i][r];
                // 这个读音可能对上从 j 开始的多长一段?
                // 模糊音会让长度不一样(kw->k、aa->a),所以逐一比归一键
                for (size_t len = 1; len <= 6 && j + len <= m; ++len)
                {
                    const std::string seg = key.substr(j, len);
                    const bool exact = (seg == e->key);
                    if (!exact && Canon(seg, f) != Canon(e->key, f))
                        continue;
                    const long long score = dp[i][j] + e->score
                                          + (exact ? 10000000 : 0);
                    if (score > dp[i + 1][j + len])
                    {
                        dp[i + 1][j + len] = score;
                        pickRead[i + 1][j + len] = (int)r;
                        pickLen[i + 1][j + len]  = (int)len;
                    }
                }
            }
        }
    }
    if (dp[n][m] == kBad)
        return std::wstring();                 // 切不出来

    // 从结尾往回还原每个字的读音
    std::vector<std::wstring> parts(n);
    size_t i = n, j = m;
    while (i > 0)
    {
        const int r = pickRead[i][j];
        const int len = pickLen[i][j];
        if (r < 0 || len <= 0)
            return std::wstring();
        parts[i - 1] = readings[i - 1][(size_t)r]->pinyin;
        j -= (size_t)len;
        --i;
    }

    std::wstring out;
    for (size_t k = 0; k < parts.size(); ++k)
    {
        if (parts[k].empty())
            return std::wstring();
        if (k > 0)
            out.push_back(L' ');               // 字与字之间用空格隔开读完
        out += parts[k];
    }
    return out;
}

/*==============================================================================
 * BuildSentence —— 长句造句:把整句拼音切成词典里的词,拼出整句
 *
 * 贪心"长词优先"切分;最后一段允许是某个词的前缀(最后一个词没打完
 * 也能先猜出来)。切成 2 段以上才算数 —— 只切出一个词就是普通单词输入,
 * 候选列表本来就够用,不需要句子候选。
 *============================================================================*/
bool Dictionary::BuildSentence(const std::string& norm, const FuzzyRules& f,
                               std::wstring& trad, std::wstring& simp,
                               size_t* typedChars, std::wstring* pinyin) const
{
    std::vector<const DictEntry*> pieces;
    size_t pos = 0;
    size_t chars = 0;                          // 输入一共覆盖了几个字(一个汉字 = 一个音节)

    while (pos < norm.size())
    {
        // 从长到短找"词典里恰好有的词",长词优先
        const DictEntry* hit = nullptr;
        size_t hitLen = 0;
        size_t maxLen = norm.size() - pos;
        if (maxLen > 24)
            maxLen = 24;                       // 一段最长 24 字母(约 6 个音节),限制工作量

        for (size_t len = maxLen; len >= 1; --len)
        {
            hit = FindWord(norm.substr(pos, len), f);
            if (hit != nullptr)
            {
                hitLen = len;
                break;
            }
        }

        if (hit == nullptr)
        {
            // 切不出整词了:只在收尾时允许"前缀猜词"(最后那个词还没打完)
            hit = FindPrefixWord(norm.substr(pos), f);
            if (hit == nullptr)
                return false;                  // 实在切不开,拼不出句子
            pieces.push_back(hit);
            chars += 1;                        // 没打完的那段按一个字算
            break;
        }

        pieces.push_back(hit);
        chars += hit->word.size();             // 整词按它的字数算
        pos += hitLen;
    }

    if (typedChars != nullptr)
        *typedChars = chars;                   // 告诉调用方"打出来几个字"

    if (pieces.size() < 2)
        return false;                          // 单词输入,无需句子候选

    // 各段最佳词按顺序拼起来,繁/简两套都拼好,显示时再挑
    trad.clear();
    simp.clear();
    for (const DictEntry* e : pieces)
    {
        trad += e->word;
        simp += e->wordSimp;
        if (pinyin != nullptr)
        {
            if (!pinyin->empty() && !e->pinyin.empty())
                pinyin->push_back(L' ');     // 词与词之间用空格分开,便于看读音
            pinyin->append(e->pinyin);
        }
    }
    return true;
}

/*==============================================================================
 * Lookup —— 查词
 *
 * 1) 输入字母归一(去分隔符/大小写),再按"模糊拼音"设置归一;
 * 2) 用"全模糊归一键"(ckey)在索引里圈出候选范围 —— 全归一合并得最多,
 *    不管当前开了哪几项模糊,真匹配一定落在这个范围里(只会多、不会漏);
 * 3) 逐条用"当前设置的归一键"复核,分成:
 *      完全匹配 :归一键相等  —— 想要的词,排最前面(按常用度)
 *      前缀匹配 :归一键更长  —— "还没打完"的词,排后面(短的在前)
 * 4) 长句:整句切成词典里的词拼成句子候选,排最前;
 * 5) 记忆:上屏过的常用词提到最前,用户造词也补进来;
 * 6) 字数过滤:候选字数不超过"打出来的字数"(打 neihou 不出"你好似");
 * 7) 最后按设置挑字形(简体/繁体)并去掉重复的显示词。
 *============================================================================*/
void Dictionary::Lookup(const wchar_t* input,
                        std::vector<DictEntry>& out,
                        size_t maxOut,
                        bool withMemory,
                        const FuzzyRules* rules) const
{
    out.clear();
    if (input == nullptr || entries_.empty())
        return;

    // ---- 1) 归一化:字母转小写、丢掉 ' 分隔符 ----
    // 本项目完全不需要声调:原先"忽略声调数字"的处理已整体删掉;
    // 输入法也只会把字母和 ' 送进来(见 TextService 的 ProcessKey),
    // 这里只做最简单的整理:去掉 ' ,大小写归一。
    std::string norm;
    norm.reserve(32);
    for (const wchar_t* p = input; *p != L'\0'; ++p)
    {
        wchar_t c = *p;
        if (c == L'\'')
            continue;                        // 音节分隔符,不参与匹配
        if (c >= L'A' && c <= L'Z')
            c = c - L'A' + L'a';
        if (c >= L'a' && c <= L'z')
            norm.push_back((char)c);
    }
    if (norm.empty())
        return;

    // ---- 2) 模糊拼音归一 ----
    // 规则来源:调用方显式传了就照用(测试用);否则按当前设置现读注册表(产品默认)
    FuzzyRules fz;
    if (rules != nullptr)
        fz = *rules;
    else
    {
        fz.kw  = Settings::FuzzyKW();
        fz.gw  = Settings::FuzzyGW();
        fz.aa  = Settings::FuzzyFinals();
        fz.nl  = Settings::FuzzyNL();
        fz.oe  = Settings::FuzzyOE();
        fz.nas = Settings::FuzzyNasal();
    }
    const bool fuzzy = fz.any();

    const std::string poolKey = Canon(norm, FuzzyRules::AllOn());  // 全规则:圈范围用
    const std::string wantKey = fuzzy ? Canon(norm, fz) : norm;

    // ---- 3) 二分查找归一键范围,逐条收集(带扫描上限) ----
    auto itLow = std::lower_bound(byCanon_.begin(), byCanon_.end(), poolKey,
        [](const DictEntry* e, const std::string& k) { return e->ckey < k; });

    // 扫描上限,防止输入单个字母时把几万个前缀词条都收进来
    const size_t kScanCap = 1000;
    struct Hit { const DictEntry* e; size_t plen; };
    std::vector<Hit> exact, prefix;
    size_t scanned = 0;

    for (auto it = itLow; it != byCanon_.end() && scanned < kScanCap; ++it, ++scanned)
    {
        const DictEntry* e = *it;

        // 归一键是否以 poolKey 开头?
        if (e->ckey.size() < poolKey.size() ||
            e->ckey.compare(0, poolKey.size(), poolKey) != 0)
            break;                                  // 范围结束

        // 用当前设置的归一键复核(没开模糊就是原始键)
        const std::string tmp = fuzzy ? Canon(e->key, fz) : std::string();
        const std::string& active = fuzzy ? tmp : e->key;

        if (active == wantKey)
            exact.push_back({ e, active.size() });  // 完全匹配
        else if (active.size() > wantKey.size() &&
                 active.compare(0, wantKey.size(), wantKey) == 0)
            prefix.push_back({ e, active.size() }); // 前缀匹配
    }

    // ---- 4) 排序:完全匹配按常用度;前缀匹配短的在前、同长按常用度 ----
    std::stable_sort(exact.begin(), exact.end(),
        [](const Hit& a, const Hit& b) { return a.e->score > b.e->score; });
    std::stable_sort(prefix.begin(), prefix.end(),
        [](const Hit& a, const Hit& b)
        {
            if (a.plen != b.plen) return a.plen < b.plen;
            return a.e->score > b.e->score;
        });

    for (const Hit& h : exact)
    {
        out.push_back(*h.e);
        out.back().inLen = norm.size();         // 正好对上整个输入:记下"用掉了全部字母"(见 TextService 的 LearnChoice)
    }
    for (const Hit& h : prefix)
    {
        if (out.size() >= maxOut)
            break;
        out.push_back(*h.e);
    }

    // ---- 4b) 单字候选:输入开头几个音节的单字也列进来 ----
    // 例:打 neihou(你好)时,候选后面补上 你/呢/尼/泥(nei 的单字),
    //     想拆成单字打时不用退格重打;选单字时只上屏这个字,
    //     剩下的字母留在组合串里继续打(见 TextService 的 PartialRest)。
    if (out.size() < maxOut)
    {
        struct Single { const DictEntry* e; size_t len; };  // 单字词条 + 它对应输入开头几个字母
        std::vector<Single> singles;
        const size_t kLeadCap = 6;             // 开头最多按 6 个字母算(约 1~2 个音节)
        const size_t maxLead = norm.size() < kLeadCap ? norm.size() : kLeadCap;

        for (size_t len = 1; len <= maxLead; ++len)
        {
            const std::string head     = norm.substr(0, len);
            const std::string headPool = Canon(head, FuzzyRules::AllOn());
            const std::string headWant = fuzzy ? Canon(head, fz) : head;

            auto lo = std::lower_bound(byCanon_.begin(), byCanon_.end(), headPool,
                [](const DictEntry* e, const std::string& k) { return e->ckey < k; });
            for (auto it = lo; it != byCanon_.end(); ++it)
            {
                const DictEntry* e = *it;
                if (e->ckey != headPool)
                    break;                     // 归一键相等的区间结束

                const std::string tmp = fuzzy ? Canon(e->key, fz) : std::string();
                const std::string& act = fuzzy ? tmp : e->key;
                if (act != headWant)
                    continue;
                if (e->word.size() != 1)       // 只要单字
                    continue;
                // 同一个字可能在几个长度上都对得上(如开了 aa 模糊时,"ma" 和 "maa" 都对得上"妈"):
                // 先记最早对上的长度;之后遇到输入和词典拼写一模一样的长度,就改用它
                const auto same = std::find_if(singles.begin(), singles.end(),
                    [e](const Single& s) { return s.e == e; });
                if (same == singles.end())
                    singles.push_back({ e, len });
                else if (head == e->key)        // 拼写和输入完全一致的长度更准
                    same->len = len;
            }
        }

        // 常用的排前面
        std::stable_sort(singles.begin(), singles.end(),
            [](const Single& a, const Single& b) { return a.e->score > b.e->score; });
        for (const Single& s : singles)
        {
            if (out.size() >= maxOut)
                break;
            out.push_back(*s.e);
            out.back().inLen = s.len;         // 选它时用掉输入开头 len 个字母(见 TextService 的 PartialRest)
        }
    }

    // ---- 5) 长句候选:整句切成词典里的词,各段取最佳候选拼成一句话 ----
    // 例如打 "neihousikfaan" -> 切成 "neihou"+"sikfaan" -> 句子"你好食饭",
    // 排在候选最前,空格一下就整句上屏(见 BuildSentence)
    std::wstring sentTrad, sentSimp, sentPinyin;
    size_t typedChars = 0;                       // 这次输入覆盖了几个字(过滤超长候选用)
    if (BuildSentence(norm, fz, sentTrad, sentSimp, &typedChars, &sentPinyin))
    {
        DictEntry sent;
        sent.word     = std::move(sentTrad);
        sent.wordSimp = std::move(sentSimp);
        sent.pinyin   = std::move(sentPinyin);
        sent.score    = 0;
        sent.order    = 0;
        out.insert(out.begin(), std::move(sent));   // 句子候选排最前
    }

    // ---- 6) 记忆:上屏过的常用词提到最前;词库里没有的"用户造词"也补进来 ----
    // (上屏时由 TextService::LearnChoice 记次数,存储见 Memory.h;
    //  withMemory=false 供测试用:记忆是跨进程实时同步的,测试要排除干扰)
    //
    // 模糊音:记忆的输入键是"当时打的字母"(打 wan 选"还"记的是 wan;更早的版本记的是
    // 词典拼写 waan),精确查找对不上拼写不同的输入。所以开了模糊音时,除了精确命中,
    // 再把"按当前模糊规则算同音"的记忆也取出来(打 waanzansi 也能出打 wanzansi 学过的词),
    // 排在精确命中的后面。没开模糊音时照旧精确查找。
    std::vector<Memory::Record> memWords, memAlike;
    if (withMemory)
    {
        if (fuzzy)
        {
            for (const Memory::Record& r : Memory::All())
            {
                if (r.key == norm)
                    memWords.push_back(r);
                else if (Canon(r.key, fz) == wantKey)
                    memAlike.push_back(r);
            }
            // 同音的记忆可能来自几个拼写不同的键:合起来仍按上屏次数降序
            std::stable_sort(memAlike.begin(), memAlike.end(),
                [](const Memory::Record& a, const Memory::Record& b)
                { return a.count > b.count; });
            memWords.insert(memWords.end(), memAlike.begin(), memAlike.end());
        }
        else
        {
            memWords = Memory::GetRecords(norm);
        }
    }
    if (!memWords.empty())
    {
        std::vector<DictEntry> front;
        for (const auto& mw : memWords)                  // 上屏次数多的在前
        {
            // 候选里已经有这个词:挪到最前(拼音沿用词典里的)
            size_t at = out.size();
            for (size_t i = 0; i < out.size(); ++i)
            {
                if (out[i].word == mw.word || out[i].wordSimp == mw.word)
                {
                    at = i;
                    break;
                }
            }
            if (at < out.size())
            {
                front.push_back(std::move(out[at]));
                out.erase(out.begin() + (std::ptrdiff_t)at);
            }
            else
            {
                // 候选里没有:是"用户造词"(人名/公司名等),补一条。
                // 拼音优先用记忆里存的完整拼音(上屏那个候选的读音,带声调);
                // 旧记录没有拼音,就按单字读音给这个词拼出来(如 "我哋" -> ngo5 dei6);
                // 实在拼不出(带英文/生僻字),再退回显示记忆里的拼音键。
                DictEntry ne;
                ne.word     = mw.word;
                ne.wordSimp = mw.word;
                if (!mw.pinyin.empty())
                    ne.pinyin = mw.pinyin;
                else
                    ne.pinyin = UserWordPinyin(mw.word, mw.key, fz);
                if (ne.pinyin.empty())
                    ne.pinyin = std::wstring(mw.key.begin(), mw.key.end());
                ne.score    = 0;
                ne.order    = 0;
                front.push_back(std::move(ne));
            }
        }
        out.insert(out.begin(), front.begin(), front.end());   // 记忆词排最前
    }

    // ---- 6b) 字数过滤:候选的字数不超过"打出来的字数" ----
    // 例:打 neihou(两个字)时只留两个字以内的候选,不再出现"你好似/你好吗";
    //     单字候选(你/呢/尼/泥)只有 1 个字,不受影响。
    // 打出来的字数没算出来(极少见)就不过滤;全被滤掉时也不过滤,免得候选栏空着。
    if (typedChars > 0)
    {
        std::vector<DictEntry> kept;
        kept.reserve(out.size());
        for (DictEntry& e : out)
            if (e.word.size() <= typedChars)
                kept.push_back(std::move(e));
        if (!kept.empty())
            out.swap(kept);
    }

    // ---- 7) 按设置挑字形(简体/繁体),并去掉重复的显示词 ----
    // (例如"係/系"简体都是"系",只留一个;这里是副本,不影响词库本身)
    const bool trad = Settings::OutputTraditional();
    std::unordered_set<std::wstring> seen;
    std::vector<DictEntry> result;
    result.reserve(out.size());
    for (DictEntry& e : out)
    {
        if (!trad)
            e.word.swap(e.wordSimp);
        if (seen.insert(e.word).second)
            result.push_back(std::move(e));
    }

    if (result.size() > maxOut)
        result.resize(maxOut);
    out.swap(result);
}
