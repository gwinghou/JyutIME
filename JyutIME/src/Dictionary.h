/*==============================================================================
 * Dictionary.h —— 粤拼词典:映射预编译词典、查词、候选排序
 *
 * 词典源文件:
 *   jyutping.dict.yaml  —— Rime 格式,每行三列(制表符分隔):
 *       词条 <TAB> 粤拼 <TAB> 百分数
 *   例如:  你好 <TAB> nei hou <TAB>
 *   注意:  第三列的百分数没有意义(用户确认忽略),本程序不读取。
 *   粤拼音节之间用空格分隔;本程序把空格去掉后作为匹配键,
 *   例如 "nei hou" -> "neihou"。用户输入时打 "neihou"、"nei hou"、
 *   "nei'hou" 都能匹配到(空格和 ' 在匹配前会被去掉)。
 *
 * 运行期格式(构建期由 tools/dictpack 编译,见 DictFormat.h / DictBuilder.h):
 *   jyutping.dict.bin  —— 无指针的扁平二进制,紧挨着 JyutIME.dll 存放;
 *   第一次查词时用 CreateFileMapping / MapViewOfFile 只读映射进来,
 *   直接按偏移读记录和字符串,不解析、不建堆,所有进程共享同一份只读页。
 *   字典里的"常用度/去重/排序/模糊归一键/单字读音索引"都在打包时算好。
 *
 * 映射文件生命周期与共享:
 *   - Dictionary 是进程内懒加载单例(Instance()),每个宿主进程各有一份,但
 *     .bin 文件只有一份,系统文件映射会把同内容的只读物理页共享到各进程;
 *   - 加载用 FILE_SHARE_READ | FILE_SHARE_DELETE 打开,词典重打包替换不会被
 *     已经加载的进程锁住;已映射进程继续用旧映像直到重启/重载;
 *   - 映射句柄(file_/mapping_/view_)保留到 Reset() 或进程结束;加载失败时
 *     会清理已打开的句柄并保持 loaded_=false,下次 EnsureLoaded 可重试;
 *   - 除测试用的 LoadFromText(使用 memBlob_ 内存映像)外,产品路径全部走
 *     LoadFromFile -> LoadFromBinary 同一套只读偏移访问,无文本解析开销。
 *
 * 候选排序策略(重要):
 *   词库按"拼音字母序 + 词条"排列时,直接用文件顺序会让生僻字排在常用字
 *   前面。所以打包时用"字在词组词条里出现的次数 + 人工常用字表加成"估计
 *   常用度(得分 score),候选按常用度降序排,常用字就能排在前面。
 *
 * 简体/繁体:
 *   词典源文件是繁体(香港粤语词库)。打包时用 OpenCC 词表把每个词条转出
 *   简体(wordSimp)一并存进 .bin;上屏用哪种由设置里的"上屏字体"决定
 *   (Settings::OutputTraditional)。
 *============================================================================*/

#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

// 词典里的一个词条(查询结果:字段是拷贝出来的,调用方持有它很安全)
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
 * 合并规则实现在 FuzzyCanon.h 的 Canon(输入和词库同规则归一,双向互通)。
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

namespace jyutdict { struct Header; struct Record; struct SingleGroup; }

class Dictionary
{
public:
    // 全局单例(懒加载)。返回进程内唯一实例,首次查词时 EnsureLoaded 建立映射。
    static Dictionary& Instance();

    // 确保词典已加载(线程安全)。产品路径:从 DLL 同目录读 jyutping.dict.bin
    // 并只读映射进来(几乎瞬时,不占私有内存)。首次调用失败会返回 false,
    // 之后再次调用会重新尝试 LoadBuiltinFile;加载失败不会抛异常。
    // 快速路径先读 loaded_,慢速路径用函数内静态互斥锁串行化。
    bool EnsureLoaded();

    // 从指定路径的 .bin 只读映射词典(测试/工具用)。成功后 loaded() 为 true。
    // 会先 Reset() 解除旧映射;文件打开/MapView/格式校验任一步失败都会关闭
    // 已打开的句柄并保持未加载状态,返回 false。
    bool LoadFromFile(const wchar_t* path);

    // 直接从 UTF-8 词典文本构建(测试用):内部用 BuildDictBlob 编译成内存
    // 映像,再走和 .bin 相同的查询路径(偏移访问)。成功后由 memBlob_ 持有
    // 映像直到 Reset 或下次加载,不持有文件映射句柄。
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
    size_t size() const;
    bool   loaded() const { return loaded_; }

private:
    Dictionary() = default;
    Dictionary(const Dictionary&) = delete;
    Dictionary& operator=(const Dictionary&) = delete;

    static constexpr uint32_t kNoEntry = 0xFFFFFFFFu;

    void Reset();                                            // 解除旧的映射/映像
    bool LoadFromBinary(const uint8_t* data, size_t size);   // 校验并接管一块映像
    bool LoadBuiltinFile();                                  // 按 DLL 所在目录找 .bin

    // ---- 映射区访问辅助(运行期所有查询都走这里) ----
    const jyutdict::Record& Rec(uint32_t idx) const;
    const wchar_t* WStr(uint32_t off) const;   // arena 里的 UTF-16 字符串
    const char*    AStr(uint32_t off) const;   // arena 里的 ASCII 字符串
    DictEntry MakeEntry(uint32_t idx, size_t inLen = 0) const;  // 拷贝成独立词条
    const uint32_t* CanonBegin() const;        // byCanon 数组首
    const uint32_t* CanonEnd() const;          // byCanon 数组尾
    // 按汉字码点二分单字读音索引;返回数组首指针(失败为 nullptr),count 为个数
    const uint32_t* FindSingles(uint32_t codepoint, uint32_t& count) const;

    /*---------------------------------------------------------------------------
     * 长句造句(提高长句输入能力):
     *   把整句拼音切成词典里的词,各段取最佳候选拼成一句话。
     *   例如 "neihousikfaan" -> 切成 "neihou" + "sikfaan" -> "你好食饭"。
     *-------------------------------------------------------------------------*/
    bool BuildSentence(const std::string& norm, const FuzzyRules& f,
                       std::wstring& trad, std::wstring& simp,
                       size_t* typedChars = nullptr,
                       std::wstring* pinyin = nullptr) const;   // typedChars:输入覆盖了几个字;pinyin:整句完整粤拼

    // 找"拼音键恰好等于 letters"的最佳词条(考虑模糊设置);返回记录下标,找不到返回 kNoEntry。
    uint32_t FindWord(const std::string& letters,
                      const FuzzyRules& f) const;

    // 找"拼音键以 letters 开头"最常用的词条(句子最后一段还没打完时猜词用);
    // 返回记录下标,找不到返回 kNoEntry。
    uint32_t FindPrefixWord(const std::string& letters,
                            const FuzzyRules& f) const;

    // 给用户造词(记忆里学下来的词)按"单字读音"拼出完整拼音:
    //   例:词"我哋"、记忆键"ngodei" -> "ngo5 dei6"。
    //   把 key 切成和字数一样多的音节,每个字从词典单字条里挑读音
    //   (按当前模糊规则比对);有完全一致的切法就优先它。
    //   切不出来(生僻字/带英文等)返回空串,调用方再退回显示记忆键。
    std::wstring UserWordPinyin(const std::wstring& word,
                                const std::string& key,
                                const FuzzyRules& f) const;

    // 映射区状态(.bin 文件映射 或 LoadFromText 的内存映像)
    const jyutdict::Header* hdr_ = nullptr;   // 指向 base_ 开头
    const uint8_t*          base_ = nullptr;  // 整块映像起点(Header 在偏移 0)
    size_t                  size_ = 0;        // 映像字节数
    HANDLE                  file_ = INVALID_HANDLE_VALUE;  // .bin 文件句柄
    HANDLE                  mapping_ = nullptr;            // 文件映射句柄
    void*                   view_ = nullptr;               // MapViewOfFile 的地址
    std::vector<uint8_t>    memBlob_;         // LoadFromText 用的内存映像
    bool                    loaded_ = false;
};