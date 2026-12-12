/*==============================================================================
 * Globals.cpp —— 全局变量的定义 + 本项目 GUID 的"真正定义"
 *
 * 注意 include 顺序:
 *   先 include msctf.h(它只是 extern 声明 SDK 自带的 IID),
 *   再 include initguid.h(让后面的 DEFINE_GUID 生成真正的定义),
 *   最后 include Guids.h(里面是本项目自己的 GUID)。
 * 这样本目标文件只定义"我们自己的 GUID",不会和 uuid.lib 冲突。
 *============================================================================*/

#include <windows.h>
#include <msctf.h>

#include <initguid.h>
#include "Guids.h"

// ---- 全局变量 ----
HINSTANCE g_hInst      = nullptr;
LONG      g_dllRefCount = 0;
