/*==============================================================================
 * FuzzyCanon.h —— 模糊拼音归一化(词典打包和运行期查询共用)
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

#pragma once

#include <string>

#include "Dictionary.h"   // FuzzyRules

// 判断 key[i..] 的 "ng" 是不是"单独成音节的鼻音韵母"(如"五"ng)
// 判据:前面是音节边界(开头或辅音)、后面也是(结尾或辅音)。
//   - ng 在韵尾时(hoeng/saang)前面是元音 -> 不是,不能合并;
//   - ng 是声母时(我 ngo / 雅 ngaa)后面是元音 -> 不是,不能合并。
inline bool IsSyllabicNg(const std::string& key, size_t i)
{
    auto isVowel = [](char c) {
        return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
    };
    const bool prevOk = (i == 0) || !isVowel(key[i - 1]);
    const bool nextOk = (i + 2 >= key.size()) || !isVowel(key[i + 2]);
    return prevOk && nextOk;
}

inline std::string Canon(const std::string& key, const FuzzyRules& f)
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