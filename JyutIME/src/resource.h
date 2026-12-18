/*==============================================================================
 * resource.h —— 资源 ID
 *============================================================================*/

#pragma once

// OpenCC 繁->简词表 ID。JyutIME.rc 已不再把词表 RCDATA 嵌进 DLL(运行期
// 只用 .bin 里打包好的简体字段);保留 ID 定义是因为 OpenCc.cpp 的
// EnsureLoaded 资源加载代码和测试/工具仍然引用这两个符号。
#define IDR_OC_PHRASES  102   // opencc\TSPhrases.txt
#define IDR_OC_CHARS    103   // opencc\TSCharacters.txt

// 输入法图标(资源里第一个图标 = 系统显示用的图标)
#define IDI_JYUTIME     104   // res\JyutIME.ico
