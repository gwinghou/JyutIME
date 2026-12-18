/*==============================================================================
 * DictBuilder.h —— 构建期词典编译(文本 -> .bin blob)
 *
 * 把 Rime 格式的 UTF-8 词典文本解析、繁->简转换、常用度打分、去重排序、
 * 单字读音索引、模糊归一键索引全部在构建期算好,序列化成扁平二进制映像
 * (格式见 DictFormat.h)。
 *
 * 运行期不再调用这里的解析逻辑;只有两个地方用:
 *   - tools/dictpack.exe : 生成 JyutIME\jyutping.dict.bin
 *   - Dictionary::LoadFromText(测试用): 生成内存映像,走和 .bin 相同的查询路径
 *============================================================================*/

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// 把 UTF-8 词典文本编译成二进制词典映像。成功返回 true 并填充 outBlob。
// 繁->简转换用 OpenCc(调用方需先 LoadFromText 灌好词表;这里也会尝试 EnsureLoaded)。
bool BuildDictBlob(const char* utf8Text, size_t bytes, std::vector<uint8_t>& outBlob);