/*==============================================================================
 * OpenCc.h —— 用 OpenCC 词表做繁体 -> 简体转换
 *
 * 数据来自 opencc\ 文件夹里的 OpenCC 官方词表(明文格式):
 *   TSPhrases.txt     词组级转换(如 藉口 -> 借口、慰藉 -> 慰藉)
 *   TSCharacters.txt  单字转换(如 後 -> 后、鍾 -> 钟)
 * 每行格式 "词条 <TAB> 简体(多个用空格分隔)",取第一个值;
 * '#' 开头是注释。
 *
 * 转换用"最长匹配":从左到右,能匹配到的最长词条优先,
 * 和 OpenCC 引擎的 mmseg 策略一致,转换结果与 OpenCC 相同。
 *============================================================================*/

#pragma once

#include <windows.h>

#include <string>
#include <unordered_map>

class OpenCc
{
public:
    // 全局单例(懒加载)
    static OpenCc& Instance();

    // 确保词表已加载。说明:JyutIME.rc 已移除 OpenCC RCDATA(运行期不用),
// 所以 DLL 里调用 EnsureLoaded 会返回 false;打包工具/测试程序应先调用
// LoadFromText 从 opencc\ 文本文件灌好词表,再调用词典构建接口。
    bool EnsureLoaded();

    // 直接从内存里的词典文本加载(测试用)。先加载词组表,后加载单字表。
    bool LoadFromText(const char* phrases, size_t phrasesBytes,
                      const char* chars, size_t charsBytes);

    // 把一个繁体词转成简体(没有词表数据时原样返回)
    std::wstring Convert(const std::wstring& trad) const;

    bool loaded() const { return loaded_; }

private:
    OpenCc() = default;

    // 解析一份词典文本("词 <TAB> 值(空格分隔)"),只取第一个值
    void ParseDict(const char* text, size_t bytes);

    std::unordered_map<std::wstring, std::wstring> map_;  // 词 -> 简体
    size_t maxLen_ = 1;        // 最长词条长度(最长匹配时用)
    bool   loaded_ = false;
};
