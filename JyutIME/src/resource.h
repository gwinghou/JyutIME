/*==============================================================================
 * resource.h —— 资源 ID
 *============================================================================*/

#pragma once

// 内嵌词典(RCDATA 资源)
#define IDR_DICT        101   // 粤拼词典 jyutping.dict.yaml

// 内嵌 OpenCC 繁->简词表(来自 opencc\ 文件夹)
#define IDR_OC_PHRASES  102   // opencc\TSPhrases.txt
#define IDR_OC_CHARS    103   // opencc\TSCharacters.txt

// 输入法图标(资源里第一个图标 = 系统显示用的图标)
#define IDI_JYUTIME     104   // res\JyutIME.ico
