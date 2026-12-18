/*==============================================================================
 * Settings.cpp —— 设置的注册表读写实现
 *
 * 一、为什么不能每次按键都直接读注册表
 *   输入法每次按键都会查询模糊拼音、上屏简繁、全角、候选窗外观等设置;
 *   旧实现每个 getter 都 RegOpenKeyExW + RegQueryValueExW + RegCloseKeyW,
 *   一次按键累计十几次注册表打开查询,是输入热路径上的固定开销。
 *
 * 二、缓存 + 注册表变更通知方案
 *   每个进程首次访问设置时把 HKCU\Software\JyutIME 下的 12 个值一次性读进
 *   内存快照 g_values;之后 getter 只读内存快照(加互斥锁,开销远小于
 *   注册表 API),不再每次打开注册表。
 *
 *   设置可能由另一个进程(如 JyutIMEConfig.exe)修改,缓存如何立即失效?
 *   - 打开注册表键时带 KEY_NOTIFY,并创建手动重置事件 g_event;
 *   - 调用 RegNotifyChangeKeyValue(g_key, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
 *     g_event, TRUE) 异步监听该键的值变化;
 *   - 每次 getter 在锁内先 WaitForSingleObject(g_event, 0):
 *       未触发 -> 直接用缓存(热路径几乎零开销);
 *       已触发 -> 先 ResetEvent 并重新 RegNotifyChangeKeyValue 挂好下一次监听,
 *                 再重新读取 12 个值更新快照(先挂监听后读值,避免读值期间发生
 *                 的修改被漏掉);
 *   - 本进程 Set* 写入成功后也立即重新挂监听并重读快照,所以读写都立即生效,
 *     不用等下一次通知。
 *
 *   边界处理:
 *   - 注册表键还不存在(全新用户还没保存过任何设置):快照保持默认值,每
 *     1 秒最多重试打开一次(不是每次按键都试);一旦其它进程创建了键并写入,
 *     最多 1 秒后就能读到,之后靠变更通知立即刷新。正常已注册环境下无需重试。
 *   - RegNotifyChangeKeyValue 挂不上或事件创建失败:退化为每 1 秒重新读一次
 *     快照(仍远优于每次按键读十几次注册表),下次重试会重新尝试挂通知。
 *   - 任何读取失败/类型不对/数值越界都回落到默认值,保证输入法始终可用。
 *   - 句柄保留到进程结束(进程退出由系统回收),不需要清理线程或回调。
 *
 * 三、并发
 *   同一进程内可能同时有多个输入法线程和设置线程访问设置,统一用 g_lock 保护
 *   快照和句柄操作;跨进程的一致性由上面的注册表变更通知保证。
 *============================================================================*/

#include <windows.h>

#include <mutex>

#include "Settings.h"

namespace
{
/*---------------------------------------------------------------------------
 * 注册表位置与取值范围
 *-------------------------------------------------------------------------*/
const wchar_t* kKeyPath = L"Software\\JyutIME";      // HKCU 下的键
const wchar_t* kValueName = L"CandidatesPerPage";     // 每页候选个数
const wchar_t* kValueTrad = L"TraditionalOutput";     // 上屏繁体(0/1)
const wchar_t* kValueFont = L"FontSize";              // 候选窗字体大小
const wchar_t* kValueVertical = L"CandidateVertical";  // 候选窗排列(1=竖排)
const wchar_t* kValueFullWidth = L"FullWidth";         // 全角(1)/半角(0)
const wchar_t* kValueShowPinyin = L"ShowPinyin";       // 候选词显示完整拼音(1=显示)
const wchar_t* kValueFzKW = L"FuzzyKW";                // 模糊声母 k/kw
const wchar_t* kValueFzGW = L"FuzzyGW";                // 模糊声母 g/gw
const wchar_t* kValueFzAA = L"FuzzyAA";                // 模糊韵腹 a/aa 系列
const wchar_t* kValueFzNL = L"FuzzyNL";                // 模糊声母 n/l
const wchar_t* kValueFzOE = L"FuzzyOE";                // 模糊韵腹 oe/eo 系列
const wchar_t* kValueFzNas = L"FuzzyNasal";            // 模糊鼻音韵母 m/ng

const int kDefaultCount = 9;   // 没设置过时的默认值
const int kMinCount     = 1;
const int kMaxCount     = 9;   // 数字键只有 1-9,最多一页 9 个

const int kDefaultFont = 20;   // 默认字体大小(像素)
const int kMinFont     = 12;
const int kMaxFont     = 64;

// 没有注册表通知可用时的兜底重读间隔(毫秒);正常有通知时走不到这个分支
const DWORD kFallbackRetryMs = 1000;

/*---------------------------------------------------------------------------
 * 进程内设置快照与监听状态
 *   g_loaded  —— 是否已经做过第一次加载(首次 getter 时懒加载)
 *   g_key     —— HKCU\Software\JyutIME 的只读监听句柄(KEY_READ|KEY_NOTIFY),
 *                保持打开才能持续接收变更通知;键不存在时为 nullptr
 *   g_event   —— 手动重置事件,系统在注册表值变化时置为有信号
 *   g_armed   —— RegNotifyChangeKeyValue 是否已成功挂上
 *   g_lastTryTick —— 上次尝试打开键/挂通知的 GetTickCount(),用于兜底节流
 *-------------------------------------------------------------------------*/
struct Values
{
    int  candidatesPerPage = kDefaultCount;
    bool outputTraditional = false;
    int  fontSize = kDefaultFont;
    bool candidateVertical = false;
    bool showPinyin = false;
    bool fullWidth = false;
    bool fuzzyKW = false;
    bool fuzzyGW = false;
    bool fuzzyFinals = false;
    bool fuzzyNL = false;
    bool fuzzyOE = false;
    bool fuzzyNasal = false;
};

std::mutex g_lock;
Values     g_values;
bool       g_loaded = false;
HKEY       g_key = nullptr;
HANDLE     g_event = nullptr;
bool       g_armed = false;
DWORD      g_lastTryTick = 0;

/*---------------------------------------------------------------------------
 * 从已打开的键读一个 DWORD 设置;读不到或类型不对返回 defValue。
 * 只在首次加载/收到变更通知/本地写入后调用,不在每次按键的热路径上调用。
 *-------------------------------------------------------------------------*/
DWORD ReadDwordFrom(HKEY key, const wchar_t* valueName, DWORD defValue)
{
    if (key == nullptr)
        return defValue;

    DWORD value = 0, size = sizeof(value), type = 0;
    LONG r = RegQueryValueExW(key, valueName, nullptr, &type, (BYTE*)&value, &size);
    if (r != ERROR_SUCCESS || type != REG_DWORD)
        return defValue;
    return value;
}

// 读一个整数设置并做范围校验;越界当没设置处理,返回默认值
int ReadIntRange(HKEY key, const wchar_t* valueName, int defValue, int minValue, int maxValue)
{
    DWORD value = ReadDwordFrom(key, valueName, (DWORD)defValue);
    if (value < (DWORD)minValue || value > (DWORD)maxValue)
        return defValue;
    return (int)value;
}

// 把 g_values 恢复为所有默认值(注册表键不存在/打开失败时使用)
void LoadDefaultsLocked()
{
    g_values = Values();
}

/*---------------------------------------------------------------------------
 * LoadValuesLocked —— 从 g_key 重新读取全部 12 个设置到快照
 * 调用方必须已持有 g_lock。读值失败/越界分别按各自默认值处理。
 *-------------------------------------------------------------------------*/
void LoadValuesLocked()
{
    Values v;
    if (g_key != nullptr)
    {
        v.candidatesPerPage = ReadIntRange(g_key, kValueName, kDefaultCount, kMinCount, kMaxCount);
        v.outputTraditional = ReadDwordFrom(g_key, kValueTrad, 0) != 0;
        v.fontSize          = ReadIntRange(g_key, kValueFont, kDefaultFont, kMinFont, kMaxFont);
        v.candidateVertical = ReadDwordFrom(g_key, kValueVertical, 0) != 0;
        v.showPinyin        = ReadDwordFrom(g_key, kValueShowPinyin, 0) != 0;
        v.fullWidth         = ReadDwordFrom(g_key, kValueFullWidth, 0) != 0;
        v.fuzzyKW           = ReadDwordFrom(g_key, kValueFzKW, 0) != 0;
        v.fuzzyGW           = ReadDwordFrom(g_key, kValueFzGW, 0) != 0;
        v.fuzzyFinals       = ReadDwordFrom(g_key, kValueFzAA, 0) != 0;
        v.fuzzyNL           = ReadDwordFrom(g_key, kValueFzNL, 0) != 0;
        v.fuzzyOE           = ReadDwordFrom(g_key, kValueFzOE, 0) != 0;
        v.fuzzyNasal        = ReadDwordFrom(g_key, kValueFzNas, 0) != 0;
    }
    g_values = v;
    g_loaded = true;
}

/*---------------------------------------------------------------------------
 * TryOpenKeyLocked —— 尝试打开监听用的注册表键(已打开直接返回 true)
 * 打开权限需要 KEY_READ(读值) | KEY_NOTIFY(接收变更通知)。
 * 仅当键还不存在(全新环境尚未保存过设置)或打开失败时才会失败。
 *-------------------------------------------------------------------------*/
bool TryOpenKeyLocked()
{
    if (g_key != nullptr)
        return true;

    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeyPath, 0,
                      KEY_READ | KEY_NOTIFY, &hKey) != ERROR_SUCCESS)
        return false;
    g_key = hKey;
    return true;
}

/*---------------------------------------------------------------------------
 * TryArmLocked —— (重新)挂上注册表值变更监听
 *
 * 步骤:确保事件对象存在 -> ResetEvent 清掉旧信号 -> 异步调用
 * RegNotifyChangeKeyValue(不等待子键,只监听本键值变化 REG_NOTIFY_CHANGE_LAST_SET)。
 * 返回 true 表示 g_armed=true,之后该键任何值被修改/新增,系统都会把 g_event
 * 置为有信号。失败时 g_armed=false,由 EnsureFreshLocked 的兜底定时重试处理。
 *-------------------------------------------------------------------------*/
bool TryArmLocked()
{
    if (g_key == nullptr)
        return false;

    if (g_event == nullptr)
    {
        g_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (g_event == nullptr)
        {
            g_armed = false;
            return false;
        }
    }

    ResetEvent(g_event);
    LONG r = RegNotifyChangeKeyValue(g_key, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
                                     g_event, TRUE);
    g_armed = (r == ERROR_SUCCESS);
    return g_armed;
}

/*---------------------------------------------------------------------------
 * EnsureFreshLocked —— 保证 g_values 反映最新设置;所有 getter 的入口
 *
 * 调用方必须已持有 g_lock。正常热路径:
 *   g_loaded=true、g_key 已打开、通知已挂上、事件未触发
 *   -> 只做一次 WaitForSingleObject(0),直接返回,不读注册表。
 * 收到其它进程的修改时:
 *   事件有信号 -> 先重新挂监听再 LoadValuesLocked() 重读(防止读值时的新修改漏掉)。
 * 键不存在或通知挂不上时:
 *   按 g_lastTryTick 每 1 秒最多重试一次,避免退化成每次按键都访问注册表。
 *-------------------------------------------------------------------------*/
void EnsureFreshLocked()
{
    if (!g_loaded)
    {
        // 第一次使用:尝试打开键并读一次全量设置;键不存在则用默认值
        if (TryOpenKeyLocked())
        {
            TryArmLocked();
            LoadValuesLocked();
        }
        else
        {
            LoadDefaultsLocked();
            g_lastTryTick = GetTickCount();
        }
        g_loaded = true;
        return;
    }

    if (g_key == nullptr)
    {
        // 之前键不存在:节流重试打开,成功后再挂监听并读值
        const DWORD now = GetTickCount();
        if ((DWORD)(now - g_lastTryTick) >= kFallbackRetryMs)
        {
            g_lastTryTick = now;
            if (TryOpenKeyLocked())
            {
                TryArmLocked();
                LoadValuesLocked();
            }
        }
        return;
    }

    if (!g_armed)
    {
        // 通知没挂上:兜底定时重读(仍远好于每次按键读注册表)
        const DWORD now = GetTickCount();
        if ((DWORD)(now - g_lastTryTick) >= kFallbackRetryMs)
        {
            g_lastTryTick = now;
            TryArmLocked();
            LoadValuesLocked();
        }
        return;
    }

    // 正常路径:检查注册表变更事件是否被系统置位
    if (WaitForSingleObject(g_event, 0) == WAIT_OBJECT_0)
    {
        // 顺序很重要:先重新挂监听再读值。
        // 这样从此刻到读值完成之间若又发生修改,会再次触发事件;下一次 getter
        // 能看到信号并再次刷新,不会因为"先读值后挂监听"漏掉中间修改。
        if (!TryArmLocked())
        {
            // 重新挂失败:本轮仍先加载最新值,之后走兜底定时重试
            g_lastTryTick = GetTickCount();
        }
        LoadValuesLocked();
    }
}

/*---------------------------------------------------------------------------
 * RefreshAfterLocalWriteLocked —— 本进程刚写完注册表后立即刷新快照
 * 因为写入是在本进程完成的,不依赖异步通知,直接重新挂监听并重读全表;
 * 如果监听键之前不存在(设置程序首次创建了键),这里顺便打开它。
 * 调用方必须已持有 g_lock。
 *-------------------------------------------------------------------------*/
void RefreshAfterLocalWriteLocked()
{
    if (g_key == nullptr)
    {
        if (!TryOpenKeyLocked())
        {
            // 刚写入的键按理能打开;万一失败,之后走定时重试,不阻塞写入返回
            g_lastTryTick = GetTickCount();
            g_loaded = true;
            return;
        }
    }
    TryArmLocked();
    LoadValuesLocked();
}

// 写一个 DWORD 设置;成功后立即刷新本进程缓存,写失败返回 false。
// 注册表写本身仍在设置界面保存时发生(低频),不在打字热路径上。
bool WriteDword(const wchar_t* valueName, DWORD value)
{
    std::lock_guard<std::mutex> lock(g_lock);

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
        return false;

    LONG r = RegSetValueExW(hKey, valueName, 0, REG_DWORD,
                            (const BYTE*)&value, sizeof(value));
    RegCloseKey(hKey);
    if (r != ERROR_SUCCESS)
        return false;

    RefreshAfterLocalWriteLocked();
    return true;
}

// 每个 getter 共用:锁内检查缓存是否需要刷新,返回快照拷贝(字段少,拷贝很轻)
Values CurrentValues()
{
    std::lock_guard<std::mutex> lock(g_lock);
    EnsureFreshLocked();
    return g_values;
}

}  // namespace

/*==============================================================================
 * Getter:只读当前内存快照;若其它进程改过注册表,由 EnsureFreshLocked
 * 通过事件感知并刷新(见文件头说明)。各个值的范围已在加载时校验。
 *============================================================================*/
int Settings::CandidatesPerPage()
{
    return CurrentValues().candidatesPerPage;
}

/*==============================================================================
 * SetCandidatesPerPage —— 保存每页候选个数
 * 先收拢到合法范围 1~9 再写注册表,写入成功后缓存立即更新。
 *============================================================================*/
bool Settings::SetCandidatesPerPage(int count)
{
    // 收拢到 1~9
    if (count < kMinCount) count = kMinCount;
    if (count > kMaxCount) count = kMaxCount;
    return WriteDword(kValueName, (DWORD)count);
}

/*==============================================================================
 * OutputTraditional —— 上屏用繁体吗(默认简体)
 *============================================================================*/
bool Settings::OutputTraditional()
{
    return CurrentValues().outputTraditional;
}

/*==============================================================================
 * SetOutputTraditional —— 保存"上屏字体"设置
 *============================================================================*/
bool Settings::SetOutputTraditional(bool traditional)
{
    return WriteDword(kValueTrad, traditional ? 1 : 0);
}

/*==============================================================================
 * FontSize —— 候选窗字体大小(像素,12~64)
 *============================================================================*/
int Settings::FontSize()
{
    return CurrentValues().fontSize;
}

bool Settings::SetFontSize(int size)
{
    if (size < kMinFont) size = kMinFont;
    if (size > kMaxFont) size = kMaxFont;
    return WriteDword(kValueFont, (DWORD)size);
}

bool Settings::CandidateVertical()
{
    return CurrentValues().candidateVertical;
}

bool Settings::SetCandidateVertical(bool vertical)
{
    return WriteDword(kValueVertical, vertical ? 1 : 0);
}

bool Settings::ShowPinyin()
{
    return CurrentValues().showPinyin;
}

bool Settings::SetShowPinyin(bool enable)
{
    return WriteDword(kValueShowPinyin, enable ? 1 : 0);
}

bool Settings::FullWidth()
{
    return CurrentValues().fullWidth;
}

bool Settings::SetFullWidth(bool fullWidth)
{
    return WriteDword(kValueFullWidth, fullWidth ? 1 : 0);
}

/*==============================================================================
 * 模糊拼音开关(k/kw、g/gw;a/aa 系列、n/l、oe/eo、m/ng)
 *============================================================================*/
bool Settings::FuzzyKW()
{
    return CurrentValues().fuzzyKW;
}

bool Settings::SetFuzzyKW(bool enable)
{
    return WriteDword(kValueFzKW, enable ? 1 : 0);
}

bool Settings::FuzzyGW()
{
    return CurrentValues().fuzzyGW;
}

bool Settings::SetFuzzyGW(bool enable)
{
    return WriteDword(kValueFzGW, enable ? 1 : 0);
}

bool Settings::FuzzyFinals()
{
    return CurrentValues().fuzzyFinals;
}

bool Settings::SetFuzzyFinals(bool enable)
{
    return WriteDword(kValueFzAA, enable ? 1 : 0);
}

bool Settings::FuzzyNL()
{
    return CurrentValues().fuzzyNL;
}

bool Settings::SetFuzzyNL(bool enable)
{
    return WriteDword(kValueFzNL, enable ? 1 : 0);
}

bool Settings::FuzzyOE()
{
    return CurrentValues().fuzzyOE;
}

bool Settings::SetFuzzyOE(bool enable)
{
    return WriteDword(kValueFzOE, enable ? 1 : 0);
}

bool Settings::FuzzyNasal()
{
    return CurrentValues().fuzzyNasal;
}

bool Settings::SetFuzzyNasal(bool enable)
{
    return WriteDword(kValueFzNas, enable ? 1 : 0);
}