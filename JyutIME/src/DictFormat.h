/*==============================================================================
 * DictFormat.h —— 预编译词典(jyutping.dict.bin)的二进制布局
 *
 * 词库在构建期由 tools/dictpack 用 DictBuilder 编译成这个格式;运行期用
 * CreateFileMapping / MapViewOfFile 只读映射整个文件,直接按偏移读字符串,
 * 不解析文本、不在堆上建表,所有进程共享同一份只读物理页。
 *
 * 设计约束:
 *   - 所有"指针"都是相对 arena 开头的 32 位偏移,文件可以映射到任意地址,
 *     因此结构体里不允许存真实指针;结构体大小由下面 static_assert 固定;
 *   - 文件按小端(Windows x86/x64 本机字节序)写入,仅用于本机同架构构建/读取;
 *   - 文件总大小 < 2GB(LoadFromFile 有上限检查),32 位偏移不会溢出;
 *   - 所有段按顺序连续存放,总字节数应等于 Header.totalSize,加载时校验
 *     魔数、版本、总大小以及各段范围是否落在文件内(见 Dictionary::LoadFromBinary)。
 *
 * 文件布局(按顺序,无指针、无对齐填充以外的隐含结构):
 *   [Header 48B][Record × N][byCanon: uint32 × N][SingleGroup × G]
 *   [singleIdx: uint32 × S][arena: 字符串池]
 *   总计 = 头 + N*24 + N*4 + G*12 + S*4 + arenaSize
 *
 * 索引说明:
 *   - byCanon:按记录 ckey(模糊归一键)升序排列的记录下标数组;运行时用
 *     lower_bound 找到归一键范围,再按当前模糊设置复核具体记录;
 *   - SingleGroup:按汉字 Unicode 码点升序分组,每组指向 singleIdx 中该字的
 *     全部单字词条(按 score 降序),用于用户造词时反查单字读音拼完整拼音;
 *   - singleIdx 数组起始偏移记录在 Header.offSingleIdx,长度由
 *     (offArena - offSingleIdx) / 4 推得(加载时要求 4 字节对齐且在 arena 前)。
 *
 * 字符串池(arena):
 *   - word / simp / pinyin : UTF-16 (wchar_t) 字符串,以 0 结尾,两字节对齐
 *   - key / ckey           : ASCII 字符串,以 0 结尾
 *   相同的字符串只存一份(打包时去重),记录里的偏移直接指向同一处。
 *   所有偏移必须 < arenaSize,字符串以 NUL 结尾(打包器保证)。
 *============================================================================*/

#pragma once

#include <cstdint>

namespace jyutdict {

constexpr char     kMagic[8] = { 'J', 'Y', 'U', 'T', 'D', 'B', '0', '1' };
constexpr uint32_t kVersion  = 1;

// 一条词条(24 字节):5 个偏移指向 arena 内的 0 结尾字符串
//   word / simp / pinyin : UTF-16 (wchar_t)
//   key  / ckey          : ASCII
struct Record {
    uint32_t wordOff;      // 词条原文(繁体)
    uint32_t simpOff;      // 简体形(与 word 相同时指向同一处)
    uint32_t pinyinOff;    // 完整粤拼,带声调、音节间空格,如 nei5 hou2
    uint32_t keyOff;       // 粤拼连写(小写字母),如 neihou
    uint32_t ckeyOff;      // 模糊归一键(全规则),如 neihou
    int32_t  score;        // 常用度得分
};

// 单字读音索引的一组(同一个汉字码点的全部单字词条)
struct SingleGroup {
    uint32_t codepoint;    // 汉字码点
    uint32_t first;        // 该组在 singleIdx 数组里的起始下标
    uint32_t count;        // 该组有几个单字词条(读音)
};

struct Header {
    char     magic[8];        // kMagic
    uint32_t version;         // kVersion
    uint32_t numEntries;      // 词条数 N
    uint32_t offRecords;      // Record[N]
    uint32_t offByCanon;      // uint32[N]:记录下标,按 ckey 升序(同 ckey 按原 order)
    uint32_t numSingleGroups; // 组数 G
    uint32_t offSingleGroups; // SingleGroup[G],按 codepoint 升序
    uint32_t offSingleIdx;    // uint32[S]:记录下标,每组内按 score 降序
    uint32_t offArena;        // arena 起点(也是记录里偏移的基准)
    uint32_t arenaSize;
    uint32_t totalSize;       // 整个文件的字节数(校验用)
};

static_assert(sizeof(Record) == 24, "Record 必须是 24 字节");
static_assert(sizeof(SingleGroup) == 12, "SingleGroup 必须是 12 字节");
static_assert(sizeof(Header) == 48, "Header 必须是 48 字节");

}  // namespace jyutdict