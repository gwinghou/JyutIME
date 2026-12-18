/*==============================================================================
 * Dictionary.cpp —— 粤拼词典的映射与查词实现
 *
 * 词典在构建期由 tools/dictpack 编译成扁平二进制 jyutping.dict.bin
 * (格式见 DictFormat.h),与 JyutIME.dll 放在同一目录;
 * 第一次查词时用 CreateFileMapping / MapViewOfFile 只读映射进来,之后直接
 * 按偏移读记录和字符串 —— 不解析文本、不在堆上建表,多进程共享只读页。
 *
 * 映射与生命周期要点:
 *   - LoadFromFile 先 Reset() 释放旧映像,再打开文件、CreateFileMapping、
 *     MapViewOfFile,最后 LoadFromBinary 校验并接管指针;任何一步失败都会
 *     清理已经申请的句柄/视图,不会留下半加载状态;
 *   - .bin 以 FILE_SHARE_READ | FILE_SHARE_DELETE 打开,重新打包覆盖文件时
 *     不会被正在使用旧词典的进程阻止;
 *   - 单例的映射句柄留着直到进程结束或下次 Reset;LoadFromText(测试)则把
 *     BuildDictBlob 生成的内存映像放在 memBlob_,复用同一套 LoadFromBinary
 *     与偏移访问代码,所以测试覆盖的查词路径与产品一致;
 *   - 只读映射的文本页由系统按访问需要从文件缓存载入,多进程共享同一份
 *     物理页;查词过程只读 base_ 指向的视图,不修改也不额外做深拷贝(除了
 *     返回给调用方的 DictEntry 是字符串拷贝)。
 *
 * 两个关键细节:
 *   1) 增补平面汉字(如 𠸏 𠰠)在 UTF-16 里是"代理对",占 2 个 wchar_t。
 *      统计字数/字频时必须按"码点"计算(见 UtfUtil.h),否则这些生僻字会被
 *      误当成"两个字的词组",统计结果完全错乱。
 *   2) 常用度 = 词组区字频 + 人工常用字表加成,在打包时算好写进 .bin
 *      (见 DictBuilder.cpp);只用字频的话"區"(書面詞多,1320 次)会压过
 *      "佢"(口语字,125 次),所以再加一张粤语口语常用字表把常用字顶上去。
 *
 * 测试程序可调用 LoadFromText(内部用 BuildDictBlob 生成内存映像),
 * 走与 .bin 完全相同的查询路径。
 *============================================================================*/

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_set>

#include "DictBuilder.h"
#include "DictFormat.h"
#include "Dictionary.h"
#include "FuzzyCanon.h"
#include "Globals.h"
#include "Memory.h"
#include "Settings.h"
#include "UtfUtil.h"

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
 *
 * 产品路径:只读映射 DLL 同目录的 jyutping.dict.bin。映射本身不发实际读盘,
 * 真正用到的页由系统在首次访问时从文件缓存带进来,多个进程共享。
 *============================================================================*/
bool Dictionary::EnsureLoaded()
{
    if (loaded_)                 // 快速路径:已加载
        return true;

    static std::mutex s_mutex;   // 慢速路径加锁,防止两个线程同时映射
    std::lock_guard<std::mutex> lock(s_mutex);
    if (loaded_)
        return true;

    loaded_ = LoadBuiltinFile();
    return loaded_;
}

/*==============================================================================
 * LoadBuiltinFile —— 找 DLL(或当前 exe)同目录下的 jyutping.dict.bin 并映射
 *============================================================================*/
bool Dictionary::LoadBuiltinFile()
{
    HMODULE mod = (g_hInst != nullptr) ? g_hInst : GetModuleHandleW(nullptr);
    wchar_t path[1024];
    DWORD n = GetModuleFileNameW(mod, path, (DWORD)_countof(path));
    if (n == 0 || n >= _countof(path))
        return false;

    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash == nullptr)
        return false;

    static const wchar_t kName[] = L"jyutping.dict.bin";
    const size_t dirLen = (size_t)(slash - path) + 1;   // 含结尾的 '\'
    if (dirLen + _countof(kName) > _countof(path))
        return false;
    wmemcpy(slash + 1, kName, _countof(kName));

    return LoadFromFile(path);
}

/*==============================================================================
 * Reset —— 解除旧的映射 / 内存映像
 *============================================================================*/
void Dictionary::Reset()
{
    if (view_ != nullptr)
    {
        UnmapViewOfFile(view_);
        view_ = nullptr;
    }
    if (mapping_ != nullptr)
    {
        CloseHandle(mapping_);
        mapping_ = nullptr;
    }
    if (file_ != INVALID_HANDLE_VALUE)
    {
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
    memBlob_.clear();
    hdr_ = nullptr;
    base_ = nullptr;
    size_ = 0;
    loaded_ = false;
}

/*==============================================================================
 * LoadFromBinary —— 校验一块二进制词典映像,通过后接管
 *
 * 输入 data/size 可以是 MapViewOfFile 得到的只读视图,也可以是 LoadFromText
 * 编译出的内存 blob;本函数不拷贝数据,只把 hdr_/base_/size_ 指向它。
 * 校验项(任何一项不过就返回 false,不改动已加载状态——调用方此前已 Reset):
 *   1) 头长度足够,魔数 JYUTDB01 和版本号 kVersion 匹配;
 *   2) Header.totalSize 必须等于实际文件/nb 字节数(防止截断或尾随垃圾);
 *   3) numEntries 非 0,Record 数组和 byCanon 数组必须完整落在 size 内;
 *   4) SingleGroup 数组必须完整落在 size 内(允许 0 组,测试数据可能没有单字);
 *   5) offSingleIdx 必须 4 字节对齐且在 offArena 之前;
 *   6) arena 必须完整落在 size 内,且起始偏移 2 字节对齐(UTF-16 字符串要求)。
 * 注意:这里只校验段级范围,不逐条校验 Record 内每个字符串偏移是否在 arena
 * 范围内、是否以 NUL 结尾;词典文件来自本机打包工具的可信输出,损坏文件
 * 的防御性逐条检查尚未实现。
 *============================================================================*/
bool Dictionary::LoadFromBinary(const uint8_t* data, size_t size)
{
    if (data == nullptr || size < sizeof(jyutdict::Header))
        return false;

    const jyutdict::Header* h = reinterpret_cast<const jyutdict::Header*>(data);
    if (std::memcmp(h->magic, jyutdict::kMagic, 8) != 0)
        return false;                      // 不是本程序的词库文件
    if (h->version != jyutdict::kVersion)
        return false;                      // 格式版本不匹配(需用新 dictpack 重打包)
    if ((size_t)h->totalSize != size)
        return false;                      // 文件被截断或尾部有多余数据

    const uint64_t N = h->numEntries;
    if (N == 0)
        return false;                      // 空词典没有意义,按加载失败处理

    // fits:判断 [off, off+len) 是否完整落在 [0,size] 内,用减法避免 off+len 溢出
    auto fits = [size](uint64_t off, uint64_t len)
    {
        return off <= size && len <= size - off;
    };
    if (!fits(h->offRecords, N * sizeof(jyutdict::Record)))
        return false;
    if (!fits(h->offByCanon, N * sizeof(uint32_t)))
        return false;
    if (!fits(h->offSingleGroups,
              (uint64_t)h->numSingleGroups * sizeof(jyutdict::SingleGroup)))
        return false;
    if (h->offSingleIdx > h->offArena || (h->offSingleIdx & 3) != 0)
        return false;                      // singleIdx 必须在 arena 前且 4 字节对齐
    if (!fits(h->offArena, h->arenaSize))
        return false;
    if ((h->offArena & 1) != 0)
        return false;                      // UTF-16 字符串需要两字节对齐

    hdr_ = h;
    base_ = data;
    size_ = size;
    return true;
}

/*==============================================================================
 * LoadFromFile —— 只读映射 .bin 文件
 *
 * 步骤与失败清理:
 *   1) Reset() 解除旧映射(重复加载安全);
 *   2) CreateFileW 只读打开,共享模式给 READ|DELETE,允许覆盖/删除正在使用的
 *      .bin;
 *   3) GetFileSizeEx 检查 0 < 大小 <= 2GB-1(32 位偏移及 MapView 范围限制);
 *   4) CreateFileMappingW(PAGE_READONLY) 建映射对象;
 *   5) MapViewOfFile(FILE_MAP_READ) 映射整个文件;
 *   6) LoadFromBinary 校验格式;失败则逆序 Unmap/Close 句柄,成功才把
 *      file_/mapping_/view_ 保存为成员并置 loaded_=true。
 * 映射句柄保留到进程结束(或下次 Reset);映射本身不发实际读盘,真正用到的
 * 页由系统在首次访问时从文件缓存带进来,多个进程共享同一份只读物理页。
 *============================================================================*/
bool Dictionary::LoadFromFile(const wchar_t* path)
{
    Reset();
    if (path == nullptr || *path == L'\0')
        return false;

    HANDLE hFile = CreateFileW(path, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER fsize{};
    if (!GetFileSizeEx(hFile, &fsize) || fsize.QuadPart <= 0 ||
        fsize.QuadPart > 0x7FFFFFFF)
    {
        CloseHandle(hFile);
        return false;
    }

    HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (hMap == nullptr)
    {
        CloseHandle(hFile);
        return false;
    }

    void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr)
    {
        CloseHandle(hMap);
        CloseHandle(hFile);
        return false;
    }

    if (!LoadFromBinary((const uint8_t*)view, (size_t)fsize.QuadPart))
    {
        UnmapViewOfFile(view);
        CloseHandle(hMap);
        CloseHandle(hFile);
        return false;
    }

    file_ = hFile;
    mapping_ = hMap;
    view_ = view;
    loaded_ = true;
    return true;
}

/*==============================================================================
 * LoadFromText —— 解析 UTF-8 格式的词典文本(测试 / 工具用)
 *
 * 内部把文本编译成和 .bin 相同的二进制映像(内存里),再走 LoadFromBinary,
 * 所以测试覆盖的查询路径与产品完全一致。
 *============================================================================*/
bool Dictionary::LoadFromText(const char* utf8Text, size_t bytes)
{
    if (utf8Text == nullptr || bytes == 0)
        return false;

    std::vector<uint8_t> blob;
    if (!BuildDictBlob(utf8Text, bytes, blob))
        return false;

    Reset();
    memBlob_.swap(blob);
    if (!LoadFromBinary(memBlob_.data(), memBlob_.size()))
    {
        memBlob_.clear();
        return false;
    }
    loaded_ = true;
    return true;
}

/*==============================================================================
 * 映射区访问辅助
 *============================================================================*/
const jyutdict::Record& Dictionary::Rec(uint32_t idx) const
{
    return reinterpret_cast<const jyutdict::Record*>(base_ + hdr_->offRecords)[idx];
}

const wchar_t* Dictionary::WStr(uint32_t off) const
{
    return reinterpret_cast<const wchar_t*>(base_ + hdr_->offArena + off);
}

const char* Dictionary::AStr(uint32_t off) const
{
    return reinterpret_cast<const char*>(base_ + hdr_->offArena + off);
}

const uint32_t* Dictionary::CanonBegin() const
{
    return reinterpret_cast<const uint32_t*>(base_ + hdr_->offByCanon);
}

const uint32_t* Dictionary::CanonEnd() const
{
    return CanonBegin() + hdr_->numEntries;
}

DictEntry Dictionary::MakeEntry(uint32_t idx, size_t inLen) const
{
    const jyutdict::Record& r = Rec(idx);
    DictEntry e;
    e.word.assign(WStr(r.wordOff));
    e.wordSimp.assign(WStr(r.simpOff));
    e.pinyin.assign(WStr(r.pinyinOff));
    e.key.assign(AStr(r.keyOff));
    e.ckey.assign(AStr(r.ckeyOff));
    e.score = r.score;
    e.order = 0;
    e.inLen = inLen;
    return e;
}

const uint32_t* Dictionary::FindSingles(uint32_t codepoint, uint32_t& count) const
{
    count = 0;
    const jyutdict::SingleGroup* g =
        reinterpret_cast<const jyutdict::SingleGroup*>(base_ + hdr_->offSingleGroups);
    size_t lo = 0, hi = hdr_->numSingleGroups;
    while (lo < hi)
    {
        const size_t mid = (lo + hi) / 2;
        if (g[mid].codepoint < codepoint)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo >= hdr_->numSingleGroups || g[lo].codepoint != codepoint)
        return nullptr;
    count = g[lo].count;
    return reinterpret_cast<const uint32_t*>(base_ + hdr_->offSingleIdx) + g[lo].first;
}

size_t Dictionary::size() const
{
    return (hdr_ != nullptr) ? (size_t)hdr_->numEntries : 0;
}

/*==============================================================================
 * FindWord —— 找"拼音键恰好等于 letters"的最佳词条(找不到返回 kNoEntry)
 * 匹配用和 Lookup 相同的模糊归一规则:开了哪几项模糊,就按哪几项归一比较。
 *============================================================================*/
uint32_t Dictionary::FindWord(const std::string& letters,
                              const FuzzyRules& f) const
{
    // 全规则归一键圈范围(全规则合并得最多,真匹配一定落在范围内)
    const std::string poolKey = Canon(letters, FuzzyRules::AllOn());
    const std::string wantKey = Canon(letters, f);
    const bool fuzzy = f.any();
    const char* poolC = poolKey.c_str();

    auto itLow = std::lower_bound(CanonBegin(), CanonEnd(), poolKey,
        [this](uint32_t idx, const std::string& k)
        { return std::strcmp(AStr(Rec(idx).ckeyOff), k.c_str()) < 0; });

    // 归一键相等的区间里找"当前规则下也相等"且最常用的
    uint32_t best = kNoEntry;
    for (const uint32_t* it = itLow; it != CanonEnd(); ++it)
    {
        const uint32_t idx = *it;
        const jyutdict::Record& r = Rec(idx);
        if (std::strcmp(AStr(r.ckeyOff), poolC) != 0)
            break;

        std::string tmp;
        const char* active = AStr(r.keyOff);
        if (fuzzy)
        {
            tmp = Canon(std::string(active), f);
            active = tmp.c_str();
        }
        if (wantKey.compare(active) == 0 &&
            (best == kNoEntry || r.score > Rec(best).score))
            best = idx;
    }
    return best;
}

/*==============================================================================
 * FindPrefixWord —— 找"拼音键以 letters 开头"的最常用词条
 * 给"句子最后一个词还没打完"时猜词收尾用(打到 sikfa 就能猜出食飯)。
 *============================================================================*/
uint32_t Dictionary::FindPrefixWord(const std::string& letters,
                                    const FuzzyRules& f) const
{
    const std::string poolKey = Canon(letters, FuzzyRules::AllOn());
    const std::string wantKey = Canon(letters, f);
    const bool fuzzy = f.any();
    if (poolKey.empty())
        return kNoEntry;
    const char* poolC = poolKey.c_str();
    const size_t poolLen = poolKey.size();

    auto itLow = std::lower_bound(CanonBegin(), CanonEnd(), poolKey,
        [this](uint32_t idx, const std::string& k)
        { return std::strcmp(AStr(Rec(idx).ckeyOff), k.c_str()) < 0; });

    uint32_t best = kNoEntry;
    size_t scanned = 0;
    for (const uint32_t* it = itLow; it != CanonEnd() && scanned < 1000; ++it, ++scanned)
    {
        const uint32_t idx = *it;
        const jyutdict::Record& r = Rec(idx);
        const char* ckey = AStr(r.ckeyOff);
        if (std::strncmp(ckey, poolC, poolLen) != 0 || std::strlen(ckey) < poolLen)
            break;                             // 前缀范围结束

        std::string tmp;
        const char* active = AStr(r.keyOff);
        if (fuzzy)
        {
            tmp = Canon(std::string(active), f);
            active = tmp.c_str();
        }
        const size_t alen = std::strlen(active);
        if (alen >= wantKey.size() &&
            std::memcmp(active, wantKey.data(), wantKey.size()) == 0 &&
            (best == kNoEntry || r.score > Rec(best).score))
            best = idx;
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
    if (word.empty() || key.empty() || hdr_ == nullptr)
        return std::wstring();

    // 词按码点拆成一个个字
    std::vector<uint32_t> chars;
    for (size_t i = 0; i < word.size();)
        chars.push_back(NextCodePoint(word, i));
    const size_t n = chars.size();

    // 每个字都得有单字读音,否则拼不出来
    std::vector<std::vector<uint32_t>> readings(n);
    for (size_t i = 0; i < n; ++i)
    {
        uint32_t cnt = 0;
        const uint32_t* list = FindSingles(chars[i], cnt);
        if (list == nullptr || cnt == 0)
            return std::wstring();
        readings[i].assign(list, list + cnt);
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
                const jyutdict::Record& re = Rec(readings[i][r]);
                const char* ekey = AStr(re.keyOff);
                // 这个读音可能对上从 j 开始的多长一段?
                // 模糊音会让长度不一样(kw->k、aa->a),所以逐一比归一键
                for (size_t len = 1; len <= 6 && j + len <= m; ++len)
                {
                    const std::string seg = key.substr(j, len);
                    const bool exact = (seg.compare(ekey) == 0);
                    if (!exact && Canon(seg, f) != Canon(std::string(ekey), f))
                        continue;
                    const long long score = dp[i][j] + re.score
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
        parts[i - 1] = WStr(Rec(readings[i - 1][(size_t)r]).pinyinOff);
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
    std::vector<uint32_t> pieces;
    size_t pos = 0;
    size_t chars = 0;                          // 输入一共覆盖了几个字(一个汉字 = 一个音节)

    while (pos < norm.size())
    {
        // 从长到短找"词典里恰好有的词",长词优先
        uint32_t hit = kNoEntry;
        size_t hitLen = 0;
        size_t maxLen = norm.size() - pos;
        if (maxLen > 24)
            maxLen = 24;                       // 一段最长 24 字母(约 6 个音节),限制工作量

        for (size_t len = maxLen; len >= 1; --len)
        {
            hit = FindWord(norm.substr(pos, len), f);
            if (hit != kNoEntry)
            {
                hitLen = len;
                break;
            }
        }

        if (hit == kNoEntry)
        {
            // 切不出整词了:只在收尾时允许"前缀猜词"(最后那个词还没打完)
            hit = FindPrefixWord(norm.substr(pos), f);
            if (hit == kNoEntry)
                return false;                  // 实在切不开,拼不出句子
            pieces.push_back(hit);
            chars += 1;                        // 没打完的那段按一个字算
            break;
        }

        pieces.push_back(hit);
        chars += CodePointCount(WStr(Rec(hit).wordOff));  // 整词按码点算字数(扩展 B 区字如 "𠮶" 算 1 个字)
        pos += hitLen;
    }

    if (typedChars != nullptr)
        *typedChars = chars;                   // 告诉调用方"打出来几个字"

    if (pieces.size() < 2)
        return false;                          // 单词输入,无需句子候选

    // 各段最佳词按顺序拼起来,繁/简两套都拼好,显示时再挑
    trad.clear();
    simp.clear();
    for (uint32_t idx : pieces)
    {
        const jyutdict::Record& r = Rec(idx);
        trad += WStr(r.wordOff);
        simp += WStr(r.simpOff);
        if (pinyin != nullptr)
        {
            const wchar_t* py = WStr(r.pinyinOff);
            if (!pinyin->empty() && *py != L'\0')
                pinyin->push_back(L' ');       // 词与词之间用空格分开,便于看读音
            pinyin->append(py);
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
    if (input == nullptr || hdr_ == nullptr || hdr_->numEntries == 0)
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
    const char* poolC = poolKey.c_str();
    const size_t poolLen = poolKey.size();

    // ---- 3) 二分查找归一键范围,逐条收集(带扫描上限) ----
    auto itLow = std::lower_bound(CanonBegin(), CanonEnd(), poolKey,
        [this](uint32_t idx, const std::string& k)
        { return std::strcmp(AStr(Rec(idx).ckeyOff), k.c_str()) < 0; });

    // 扫描上限,防止输入单个字母时把几万个前缀词条都收进来
    const size_t kScanCap = 1000;
    struct Hit { uint32_t idx; size_t plen; };
    std::vector<Hit> exact, prefix;
    size_t scanned = 0;

    for (const uint32_t* it = itLow; it != CanonEnd() && scanned < kScanCap; ++it, ++scanned)
    {
        const uint32_t idx = *it;
        const jyutdict::Record& r = Rec(idx);
        const char* ckey = AStr(r.ckeyOff);

        // 归一键是否以 poolKey 开头?
        if (std::strncmp(ckey, poolC, poolLen) != 0 || std::strlen(ckey) < poolLen)
            break;                                  // 范围结束

        // 用当前设置的归一键复核(没开模糊就是原始键)
        std::string tmp;
        const char* active = AStr(r.keyOff);
        if (fuzzy)
        {
            tmp = Canon(std::string(active), fz);
            active = tmp.c_str();
        }
        const size_t alen = std::strlen(active);

        if (alen == wantKey.size() &&
            std::memcmp(active, wantKey.data(), alen) == 0)
            exact.push_back({ idx, alen });         // 完全匹配
        else if (alen > wantKey.size() &&
                 std::memcmp(active, wantKey.data(), wantKey.size()) == 0)
            prefix.push_back({ idx, alen });        // 前缀匹配
    }

    // ---- 4) 排序:完全匹配按常用度;前缀匹配短的在前、同长按常用度 ----
    std::stable_sort(exact.begin(), exact.end(),
        [this](const Hit& a, const Hit& b) { return Rec(a.idx).score > Rec(b.idx).score; });
    std::stable_sort(prefix.begin(), prefix.end(),
        [this](const Hit& a, const Hit& b)
        {
            if (a.plen != b.plen) return a.plen < b.plen;
            return Rec(a.idx).score > Rec(b.idx).score;
        });

    for (const Hit& h : exact)
    {
        out.push_back(MakeEntry(h.idx, norm.size()));   // 正好对上整个输入:inLen 记下"用掉了全部字母"
    }
    for (const Hit& h : prefix)
    {
        if (out.size() >= maxOut)
            break;
        out.push_back(MakeEntry(h.idx));
    }

    // ---- 4b) 单字候选:输入开头几个音节的单字也列进来 ----
    // 例:打 neihou(你好)时,候选后面补上 你/呢/尼/泥(nei 的单字),
    //     想拆成单字打时不用退格重打;选单字时只上屏这个字,
    //     剩下的字母留在组合串里继续打(见 TextService 的 PartialRest)。
    if (out.size() < maxOut)
    {
        struct Single { uint32_t idx; size_t len; };  // 单字词条 + 它对应输入开头几个字母
        std::vector<Single> singles;
        const size_t kLeadCap = 6;             // 开头最多按 6 个字母算(约 1~2 个音节)
        const size_t maxLead = norm.size() < kLeadCap ? norm.size() : kLeadCap;

        for (size_t len = 1; len <= maxLead; ++len)
        {
            const std::string head     = norm.substr(0, len);
            const std::string headPool = Canon(head, FuzzyRules::AllOn());
            const std::string headWant = fuzzy ? Canon(head, fz) : head;

            auto lo = std::lower_bound(CanonBegin(), CanonEnd(), headPool,
                [this](uint32_t idx, const std::string& k)
                { return std::strcmp(AStr(Rec(idx).ckeyOff), k.c_str()) < 0; });
            for (const uint32_t* it = lo; it != CanonEnd(); ++it)
            {
                const uint32_t idx = *it;
                const jyutdict::Record& r = Rec(idx);
                if (std::strcmp(AStr(r.ckeyOff), headPool.c_str()) != 0)
                    break;                     // 归一键相等的区间结束

                std::string tmp;
                const char* act = AStr(r.keyOff);
                if (fuzzy)
                {
                    tmp = Canon(std::string(act), fz);
                    act = tmp.c_str();
                }
                if (std::strcmp(act, headWant.c_str()) != 0)
                    continue;
                // 只要单字。必须按码点判断:扩展 B 区粤字(𠮶/𨋢/𠸏)在 UTF-16 里
                // 是代理对、占 2 个 wchar_t,用 size() 会被误判成"两个字"而漏掉。
                if (CodePointCount(WStr(r.wordOff)) != 1)
                    continue;
                // 同一个字可能在几个长度上都对得上(如开了 aa 模糊时,"ma" 和 "maa" 都对得上"妈"):
                // 先记最早对上的长度;之后遇到输入和词典拼写一模一样的长度,就改用它
                const auto same = std::find_if(singles.begin(), singles.end(),
                    [idx](const Single& s) { return s.idx == idx; });
                if (same == singles.end())
                    singles.push_back({ idx, len });
                else if (std::strcmp(AStr(r.keyOff), head.c_str()) == 0)   // 拼写和输入完全一致的长度更准
                    same->len = len;
            }
        }

        // 常用的排前面
        std::stable_sort(singles.begin(), singles.end(),
            [this](const Single& a, const Single& b)
            { return Rec(a.idx).score > Rec(b.idx).score; });
        for (const Single& s : singles)
        {
            if (out.size() >= maxOut)
                break;
            out.push_back(MakeEntry(s.idx, s.len));   // 选它时用掉输入开头 len 个字母(见 TextService 的 PartialRest)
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
        // 字数按码点比较:typedChars 来自 BuildSentence,也是码点数,两边口径一致;
        // 含扩展 B 区字的候选(如 "𠮶日")才不会被误放行或误过滤。
        for (DictEntry& e : out)
            if (CodePointCount(e.word) <= typedChars)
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