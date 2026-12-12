/*==============================================================================
 * Memory.h —— 记忆:用户常用词自动调频 + 用户造词
 *
 * 数据存注册表 HKCU\Software\JyutIME\WordMemory(REG_MULTI_SZ),每行一条:
 *     拼音键 <TAB> 词 <TAB> 上屏次数        例:nei <TAB> 呢 <TAB> 3
 *
 * 用法:
 *   Memory::Add(key, word) —— 每次上屏记录一次(TextService 调);
 *   Memory::Get(key)       —— 查词时取记忆词,提到候选最前(Dictionary 调);
 *   Memory::Clear()        —— 清空全部记忆(测试用)。
 *============================================================================*/

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace Memory
{
    // 取某个输入键记忆的词,按"上屏次数"降序;没有记忆则返回空表
    std::vector<std::pair<std::wstring, int>> Get(const std::string& key);

    // 记录:用户用这个输入键上屏了这个词(次数 +1,立即存盘)
    void Add(const std::string& key, const std::wstring& word);

    // 清空全部记忆
    void Clear();
}
