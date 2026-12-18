/*==============================================================================
 * DictBuilder.cpp —— 构建期词典编译(文本 -> .bin blob)
 *
 * 这里是从原 Dictionary.cpp 搬过来的"加载期一次"的工作:
 *   1) 解析 Rime 格式的词典文本(每行 "词条 <TAB> 粤拼 <TAB> 百分数")
 *   2) 用 OpenCC 词表和粤语口语修正表把词条转成简体
 *   3) 统计字频 + 常用字表加成,算出每条词条的常用度 score
 *   4) 按 key 排序去重
 *   5) 生成单字读音索引(codepoint -> 该字所有单字词条,按 score 降序)
 *   6) 生成按模糊归一键 ckey 排序的索引表
 *   7) 把字符串去重后放进 arena,记录全部改成 32 位偏移,拼成 DictFormat.h
 *      描述的扁平二进制
 *============================================================================*/

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "DictBuilder.h"
#include "DictFormat.h"
#include "Dictionary.h"
#include "FuzzyCanon.h"
#include "OpenCc.h"
#include "UtfUtil.h"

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
 * 繁体 -> 简体转换
 *
 * 转换用 OpenCC 词表(见 OpenCc.h;词表数据在 opencc\ 文件夹),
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
 * 字符串池(arena)写入器:相同字符串只存一份
 *
 * 同一个拼音键/归一键/读音会被大量词条共用(如 "neihou" 下的所有同音词),
 * 去重后 arena 能小很多。宽字符串两字节对齐。
 *============================================================================*/
namespace {

class ArenaWriter
{
public:
    uint32_t AddW(const std::wstring& s)
    {
        auto it = wide_.find(s);
        if (it != wide_.end())
            return it->second;

        if (buf_.size() & 1)                    // 宽字符要两字节对齐
            buf_.push_back(0);
        const uint32_t off = (uint32_t)buf_.size();
        const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
        buf_.resize(buf_.size() + bytes);
        std::memcpy(buf_.data() + off, s.c_str(), bytes);   // 含结尾的 0
        wide_.emplace(s, off);
        return off;
    }

    uint32_t AddA(const std::string& s)
    {
        auto it = narrow_.find(s);
        if (it != narrow_.end())
            return it->second;

        const uint32_t off = (uint32_t)buf_.size();
        const size_t bytes = s.size() + 1;
        buf_.resize(buf_.size() + bytes);
        std::memcpy(buf_.data() + off, s.c_str(), bytes);   // 含结尾的 0
        narrow_.emplace(s, off);
        return off;
    }

    void Reserve(size_t n, size_t strings)
    {
        buf_.reserve(n);
        wide_.reserve(strings * 2);
        narrow_.reserve(strings);
    }

    const std::vector<uint8_t>& Bytes() const { return buf_; }
    std::vector<uint8_t>& MutableBytes() { return buf_; }

private:
    std::vector<uint8_t> buf_;
    std::unordered_map<std::wstring, uint32_t> wide_;
    std::unordered_map<std::string, uint32_t> narrow_;
};

}  // namespace

/*==============================================================================
 * BuildDictBlob —— 解析文本 -> 打分/排序 -> 序列化成扁平二进制映像
 *============================================================================*/
bool BuildDictBlob(const char* utf8Text, size_t bytes, std::vector<uint8_t>& outBlob)
{
    outBlob.clear();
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
    std::vector<DictEntry> entries;
    entries.reserve(200000);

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
                entries.push_back(std::move(e));
            }
        }

        pos = eol + 1;
    }

    if (entries.empty())
        return false;

    // ---- 3) 统计"词组区"(两个字及以上)每个字出现的次数 ----
    std::unordered_map<uint32_t, int> value;
    value.reserve(30000);

    for (const DictEntry& e : entries)
    {
        if (CodePointCount(e.word) >= 2)           // 单字条目不参与统计
        {
            size_t i = 0;
            while (i < e.word.size())
                ++value[NextCodePoint(e.word, i)];
        }
    }

    // ---- 4) 加上人工常用字表的加成 ----
    const int kListLen = (int)(sizeof(kCommonChars) / sizeof(wchar_t) - 1);
    for (int r = 0; r < kListLen; ++r)
        value[(uint32_t)kCommonChars[r]] += (kListLen - r) * 200;

    // ---- 5) 每条词条的常用度 = 各字常用度的平均值 ----
    for (DictEntry& e : entries)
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

    // ---- 6) 一次排序完成"去重 + 排列":
    //        key 升序;同 key 内常用度降序;同分按词条、按文件顺序稳定。
    //        相同(词条+拼音)的重复条目得分相同、排序后必然相邻,直接去重。----
    std::sort(entries.begin(), entries.end(),
        [](const DictEntry& a, const DictEntry& b)
        {
            if (a.key != b.key)     return a.key < b.key;
            if (a.score != b.score) return a.score > b.score;
            if (a.word != b.word)   return a.word < b.word;
            return a.order < b.order;
        });
    entries.erase(
        std::unique(entries.begin(), entries.end(),
            [](const DictEntry& a, const DictEntry& b)
            {
                return a.key == b.key && a.word == b.word;
            }),
        entries.end());

    const uint32_t N = (uint32_t)entries.size();

    // ---- 7) 单字读音索引:汉字(码位) -> 该字的所有单字词条,组内按 score 降序
    //         (迭代顺序与旧实现一致:entries 顺序入组,再按 score 稳定排序) ----
    std::unordered_map<uint32_t, std::vector<uint32_t>> singlesMap;
    singlesMap.reserve(20000);
    for (uint32_t idx = 0; idx < N; ++idx)
    {
        const DictEntry& e = entries[idx];
        if (CodePointCount(e.word) != 1)
            continue;                              // 只要单字
        size_t i = 0;
        uint32_t cp = NextCodePoint(e.word, i);
        singlesMap[cp].push_back(idx);
    }
    std::vector<uint32_t> cps;
    cps.reserve(singlesMap.size());
    for (const auto& kv : singlesMap)
        cps.push_back(kv.first);
    std::sort(cps.begin(), cps.end());

    std::vector<jyutdict::SingleGroup> groups;
    groups.reserve(cps.size());
    std::vector<uint32_t> singleIdx;
    singleIdx.reserve(N);
    for (uint32_t cp : cps)
    {
        std::vector<uint32_t>& v = singlesMap[cp];
        std::stable_sort(v.begin(), v.end(),
            [&entries](uint32_t a, uint32_t b)
            { return entries[a].score > entries[b].score; });   // 常用读音排前面

        jyutdict::SingleGroup g{};
        g.codepoint = cp;
        g.first = (uint32_t)singleIdx.size();
        g.count = (uint32_t)v.size();
        groups.push_back(g);
        singleIdx.insert(singleIdx.end(), v.begin(), v.end());
    }

    // ---- 8) 建"模糊归一键"索引:按 ckey 升序的记录下标表,同 ckey 按原 order ----
    std::vector<uint32_t> byCanon(N);
    for (uint32_t i = 0; i < N; ++i)
        byCanon[i] = i;
    std::sort(byCanon.begin(), byCanon.end(),
        [&entries](uint32_t a, uint32_t b)
        {
            if (entries[a].ckey != entries[b].ckey)
                return entries[a].ckey < entries[b].ckey;
            return entries[a].order < entries[b].order;
        });

    // ---- 9) 序列化:字符串去重进 arena,记录改成偏移 ----
    ArenaWriter arena;
    arena.Reserve(entries.size() * 16, entries.size());

    std::vector<jyutdict::Record> records(N);
    for (uint32_t i = 0; i < N; ++i)
    {
        const DictEntry& e = entries[i];
        jyutdict::Record& r = records[i];
        r.wordOff   = arena.AddW(e.word);
        r.simpOff   = arena.AddW(e.wordSimp);
        r.pinyinOff = arena.AddW(e.pinyin);
        r.keyOff    = arena.AddA(e.key);
        r.ckeyOff   = arena.AddA(e.ckey);
        r.score     = e.score;
    }
    const std::vector<uint8_t>& arenaBytes = arena.Bytes();

    // ---- 10) 布局:[Header][Record][byCanon][SingleGroup][singleIdx][arena] ----
    const uint64_t offRecords      = sizeof(jyutdict::Header);
    const uint64_t offByCanon      = offRecords + (uint64_t)N * sizeof(jyutdict::Record);
    const uint64_t offSingleGroups = offByCanon + (uint64_t)N * sizeof(uint32_t);
    const uint64_t offSingleIdx    = offSingleGroups + (uint64_t)groups.size() * sizeof(jyutdict::SingleGroup);
    const uint64_t offArena        = offSingleIdx + (uint64_t)singleIdx.size() * sizeof(uint32_t);
    const uint64_t total           = offArena + arenaBytes.size();
    if (total > 0x7FFFFFFFu)
        return false;

    outBlob.assign((size_t)total, 0);

    jyutdict::Header h{};
    std::memcpy(h.magic, jyutdict::kMagic, 8);
    h.version         = jyutdict::kVersion;
    h.numEntries      = N;
    h.offRecords      = (uint32_t)offRecords;
    h.offByCanon      = (uint32_t)offByCanon;
    h.numSingleGroups = (uint32_t)groups.size();
    h.offSingleGroups = (uint32_t)offSingleGroups;
    h.offSingleIdx    = (uint32_t)offSingleIdx;
    h.offArena        = (uint32_t)offArena;
    h.arenaSize       = (uint32_t)arenaBytes.size();
    h.totalSize       = (uint32_t)total;

    uint8_t* p = outBlob.data();
    std::memcpy(p, &h, sizeof(h));
    std::memcpy(p + offRecords, records.data(), (size_t)N * sizeof(jyutdict::Record));
    std::memcpy(p + offByCanon, byCanon.data(), (size_t)N * sizeof(uint32_t));
    if (!groups.empty())
        std::memcpy(p + offSingleGroups, groups.data(), groups.size() * sizeof(jyutdict::SingleGroup));
    if (!singleIdx.empty())
        std::memcpy(p + offSingleIdx, singleIdx.data(), singleIdx.size() * sizeof(uint32_t));
    if (!arenaBytes.empty())
        std::memcpy(p + offArena, arenaBytes.data(), arenaBytes.size());

    return true;
}