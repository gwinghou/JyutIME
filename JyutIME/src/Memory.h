/*==============================================================================
 * Memory.h —— 记忆:用户常用词自动调频 + 用户造词
 *
 * 数据存注册表 HKCU\Software\JyutIME\WordMemory(REG_MULTI_SZ),每行一条:
 *     拼音键 <TAB> 词 <TAB> 上屏次数 [<TAB> 完整拼音]  例:nei <TAB> 呢 <TAB> 3 <TAB> nei5
 *   第四列(完整拼音,带声调)是后加的:旧记录没有这一列,读入后拼音为空,
 *   显示时由 Dictionary 按单字读音补出来(见 Dictionary::UserWordPinyin)。
 *
 * 用法:
 *   Memory::Add(key, word, pinyin) —— 每次上屏记录一次(TextService 调);
 *   Memory::Get(key)       —— 查词时取记忆词,提到候选最前(Dictionary 调);
 *   Memory::GetRecords(key)—— 同上,但带完整拼音(用户造词显示拼音用);
 *   Memory::Clear()        —— 清空全部记忆(测试用)。
 *============================================================================*/

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace Memory
{
    // 一条记忆记录:用户用输入键 key 上屏过 word,共 count 次
    struct Record
    {
        std::string  key;
        std::wstring word;
        int          count;
        std::wstring pinyin;    // 上屏时那个候选的完整拼音(带声调),如 L"nei5 hou2";旧记录为空
    };

    // 取某个输入键记忆的词,按"上屏次数"降序;没有记忆则返回空表
    std::vector<std::pair<std::wstring, int>> Get(const std::string& key);

    // 同上,但每条记录带完整拼音(用户造词显示拼音用)
    std::vector<Record> GetRecords(const std::string& key);

    // 取全部记忆记录的一份拷贝。给"模糊音"用:记忆的输入键和这次的输入可能拼写不同
    // (以前记的是词典拼写 waanzansi,这次打的是 wanzansi),精确查找会漏,
    // 所以把全部记录交给调用方,由它按当前的模糊规则挑出"算同音"的(见 Dictionary::Lookup)
    std::vector<Record> All();

    // 记录:用户用这个输入键上屏了这个词(次数 +1,立即存盘)。
    // pinyin 是这个候选的完整拼音(带声调);不传或传空就沿用旧记录里的拼音。
    void Add(const std::string& key, const std::wstring& word,
             const std::wstring& pinyin = std::wstring());

    // 清空全部记忆
    void Clear();
}
