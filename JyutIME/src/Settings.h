/*==============================================================================
 * Settings.h —— JyutIME 设置(输入法 DLL 与设置程序共用)
 *
 * 设置保存在注册表 HKCU\Software\JyutIME(当前用户,不需要管理员权限)。
 * 每个进程首次读取时把注册表值缓存到内存快照,并注册
 * RegNotifyChangeKeyValue 监听该键的变化:其它进程(设置程序/状态栏菜单)
 * 修改注册表后,下一次读取会自动感知并刷新缓存,所以改完立即生效,
 * 不用重启任何程序,同时输入法打字热路径上不再反复打开注册表。
 * 具体缓存/监听/兜底逻辑见 Settings.cpp 文件头。
 *============================================================================*/

#pragma once

namespace Settings
{
    // 每页显示多少个候选词(1~9,默认 9)。
    // 数字键 1-9 用来选当页候选,所以最多 9 个。
    int  CandidatesPerPage();

    // 保存"每页候选个数"(超出 1~9 会自动收拢)。
    bool SetCandidatesPerPage(int count);

    // 上屏用简体还是繁体(默认简体)。
    //   false = 简体(默认);true = 繁体(词典原样,不做繁->简转换)
    bool OutputTraditional();

    // 保存"上屏字体"设置。
    bool SetOutputTraditional(bool traditional);

    // 候选窗字体大小(像素,12~64,默认 20)。
    int  FontSize();

    // 保存候选窗字体大小。
    bool SetFontSize(int size);

    // 候选窗排列:false = 横排(默认),true = 竖排(候选词竖着排列)
    bool CandidateVertical();

    // 保存候选窗排列。
    bool SetCandidateVertical(bool vertical);

    // 候选词后面是否显示完整拼音(声母、韵母、声调数字,如 "你好 nei5 hou2")。
    // false = 不显示(默认);true = 显示(在"外观"页设置)
    bool ShowPinyin();

    // 保存"候选词显示完整拼音"设置。
    bool SetShowPinyin(bool enable);

    // 全角/半角:false = 半角(默认),true = 全角(字母/数字/空格上屏为全角)
    bool FullWidth();

    // 保存全角/半角设置。
    bool SetFullWidth(bool fullWidth);

    // 模糊拼音 1:声母 k 与 kw 不分
    // (打 "kan" 也能出"群(kwan)"的词)。默认关闭。
    bool FuzzyKW();

    // 保存模糊声母 k/kw 设置。
    bool SetFuzzyKW(bool enable);

    // 模糊拼音 2:声母 g 与 gw 不分
    // (打 "gong" 也能出"廣(gwong)"的词)。默认关闭。
    bool FuzzyGW();

    // 保存模糊声母 g/gw 设置。
    bool SetFuzzyGW(bool enable);

    // 模糊拼音 3:韵腹 a 与 aa 不分(aa 系列全部合并:
    // a/aa、ai/aai、au/aau、am/aam、an/aan、ang/aang、ap/aap、at/aat、ak/aak)
    // (打 "dan" 也能出"單(daan)"的词)。默认关闭。
    bool FuzzyFinals();

    // 保存模糊韵腹设置。
    bool SetFuzzyFinals(bool enable);

    // 模糊拼音 4:声母 n 与 l 不分
    // (打 "lei" 也能出"你(nei)"的词)。默认关闭。
    bool FuzzyNL();

    // 保存模糊声母 n/l 设置。
    bool SetFuzzyNL(bool enable);

    // 模糊拼音 5:韵腹 oe 与 eo 系列不分
    // (oe/oei/oen/oet/oeng/oek 与 eo 系互通:
    //  打 "heo" 也能出"靴(hoe)"、"loei" 也能出"雷(leoi)"、"jeok" 也能出"約(joek)")。
    bool FuzzyOE();

    // 保存模糊韵腹 oe/eo 设置。
    bool SetFuzzyOE(bool enable);

    // 模糊拼音 6:鼻音单独韵母 m 与 ng 不分
    // (打 "ng" 也能出"唔(m)"的词、打 "m" 也能出"五(ng)"的词;
    //  只合并"单独成音节"的鼻音,不影响韵尾(如 saam/hoeng 里的 m/ng))。
    bool FuzzyNasal();

    // 保存模糊鼻音韵母设置。
    bool SetFuzzyNasal(bool enable);
}
