/*==============================================================================
 * Dictionary.h —— 粤拼词典:加载词库、查词、候选排序
 *
 * 词典文件(随 DLL 内嵌):
 *   jyutping.dict.yaml  —— Rime 格式,每行三列(制表符分隔):
 *       词条 <TAB> 粤拼 <TAB> 百分数
 *   例如:  你好 <TAB> nei hou <TAB>
 *   注意:  第三列的百分数没有意义(用户确认忽略),本程序不读取。
 *   粤拼音节之间用空格分隔;本程序把空格去掉后作为匹配键,
 *   例如 "nei hou" -> "neihou"。用户输入时打 "neihou"、"nei hou"、
 *   "nei'hou" 都能匹配到(空格和 ' 在匹配前会被去掉)。
 *
 * 候选排序策略(重要):
 *   词典本身是按"拼音字母序 + Unicode 码位"排列的,直接用文件顺序会让
 *   生僻字排在常用字前面(例如打 nei,第一页全是 㛅 㛋 㞾 这类生僻字,
 *   你 字要翻很多页)。所以本程序用一个简单有效的办法估计常用度:
 *       统计每个字在"词组词条"里出现的次数 —— 常用字(如 你、好、嘅)
 *       往往出现在大量词组里,生僻字几乎不出现。
 *   候选按"常用度"降序排,常用字就能排在前面。
 *
 * 简体/繁体:
 *   词典本身是繁体(香港粤语词库)。每个词条同时存繁体(word)和简体
 *   (wordSimp,用 OpenCC 词表转换,见 OpenCc.h),上屏用哪种由
 *   设置里的"上屏字体"决定(Settings::OutputTraditional)。
 *============================================================================*/

#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// 词典里的一个词条
struct DictEntry
{
    std::wstring word;      // 词条文本(繁体,词典原样),如 L"你好"
    std::wstring wordSimp;  // 同一个词的简体,如 L"你好"(繁->简用 OpenCC 词表)
    std::wstring pinyin;    // 完整粤拼(带声调,音节用空格分开),如 L"nei5 hou2";用于候选窗显示
    std::string  key;       // 粤拼连写(仅小写字母,无声调),如 "neihou"
    std::string  ckey;      // 模糊归一键(kw/gw、aa 系列全合并),如 "neihou"
    int          score;     // 常用度得分,越大越靠前
    int          order;     // 在词典文件里的原始顺序(得分相同时用来稳定排序)
    size_t       inLen = 0; // 这个候选对应输入开头多少个字母(查词时填,见 Lookup 的第 3 段和 4b 段):正好对上整个输入的候选 = 输入长度;单字候选 = 它用掉的那几个字母;码比输入长的候选(如打 nei 出的"你好")和没有码的候选为 0
};

/*---------------------------------------------------------------------------
 * FuzzyRules —— 模糊拼音开关:成对的读音是否"不分"(合并后匹配)。
 * 合并规则实现在 Dictionary.cpp 的 Canon(输入和词库同规则归一,双向互通)。
 *-------------------------------------------------------------------------*/
struct FuzzyRules
{
    bool kw  = false;   // 声母 k/kw 不分
    bool gw  = false;   // 声母 g/gw 不分
    bool aa  = false;   // 韵腹 a/aa 系列不分
    bool nl  = false;   // 声母 n/l 不分
    bool oe  = false;   // 韵腹 oe/eo 系列不分
    bool nas = false;   // 鼻音单独韵母 m/ng 不分

    bool any() const { return kw || gw || aa || nl || oe || nas; }

    // 全部打开:给"模糊归一键"用(圈定候选池,见 Lookup)
    static FuzzyRules AllOn()
    {
        FuzzyRules f;
        f.kw = f.gw = f.aa = f.nl = f.oe = f.nas = true;
        return f;
    }
};

class Dictionary
{
public:
    // 全局单例(懒加载)
    static Dictionary& Instance();

    // 确保词典已加载。首次调用会解析整个词典(约 200ms),之后直接返回。
    // 线程安全。
    bool EnsureLoaded();

    // 直接从内存里的 UTF-8 词典文本加载(测试用)。
    bool LoadFromText(const char* utf8Text, size_t bytes);

    // 查词:
    //   input       —— 用户键入的原始字母串,可含 ' 分隔符
    //   out         —— 返回候选;先"完全匹配"的词条,后"前缀匹配"的词条
    //   maxOut      —— 最多返回多少个候选
    //   withMemory  —— 是否应用"记忆"提权(测试可关掉,避免受实时学习干扰)
    //   rules       —— 模糊拼音规则;传 nullptr 则按当前设置现读(产品默认),
    //                  测试可显式传一套,既不读注册表也不改用户设置
    void Lookup(const wchar_t* input,
                std::vector<DictEntry>& out,
                size_t maxOut = 200,
                bool withMemory = true,
                const FuzzyRules* rules = nullptr) const;

    // 已加载的词条数
    size_t size() const { return entries_.size(); }
    bool   loaded() const { return loaded_; }

private:
    Dictionary() = default;
    Dictionary(const Dictionary&) = delete;
    Dictionary& operator=(const Dictionary&) = delete;

    bool LoadFromResource();     // 从 DLL 的 RCDATA 资源读取词典
    void Build();                // 算常用度、去重、排序

    /*---------------------------------------------------------------------------
     * 长句造句(提高长句输入能力):
     *   把整句拼音切成词典里的词,各段取最佳候选拼成一句话。
     *   例如 "neihousikfaan" -> 切成 "neihou" + "sikfaan" -> "你好食饭"。
     *-------------------------------------------------------------------------*/
    bool BuildSentence(const std::string& norm, const FuzzyRules& f,
                       std::wstring& trad, std::wstring& simp,
                       size_t* typedChars = nullptr,
                       std::wstring* pinyin = nullptr) const;   // typedChars:输入覆盖了几个字;pinyin:整句完整粤拼

    // 找"拼音键恰好等于 letters"的词条(考虑模糊设置);找不到返回 nullptr。
    // 多个命中时返回常用度最高的一个。
    const DictEntry* FindWord(const std::string& letters,
                              const FuzzyRules& f) const;

    // 找"拼音键以 letters 开头"的词条(句子最后一段还没打完时猜词用);
    // 找不到返回 nullptr。
    const DictEntry* FindPrefixWord(const std::string& letters,
                                    const FuzzyRules& f) const;

    // 给用户造词(记忆里学下来的词)按"单字读音"拼出完整拼音:
    //   例:词"我哋"、记忆键"ngodei" -> "ngo5 dei6"。
    //   把 key 切成和字数一样多的音节,每个字从词典单字条里挑读音
    //   (按当前模糊规则比对);有完全一致的切法就优先它。
    //   切不出来(生僻字/带英文等)返回空串,调用方再退回显示记忆键。
    std::wstring UserWordPinyin(const std::wstring& word,
                                const std::string& key,
                                const FuzzyRules& f) const;

    std::vector<DictEntry> entries_;              // 全部词条,按 key 升序排列
    std::vector<const DictEntry*> byCanon_;       // 按 ckey 升序的索引(模糊匹配用)
    // 单字读音索引:汉字(码位) -> 它的所有单字词条(按常用度降序),
    // 用户造词拼拼音时用(见 UserWordPinyin)
    std::unordered_map<uint32_t, std::vector<const DictEntry*>> singles_;
    bool   loaded_ = false;
};
