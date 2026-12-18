/*==============================================================================
 * Memory.h —— 记忆:用户常用词自动调频 + 用户造词 + 词典管理
 *
 * 一、存储位置
 *   默认使用 SQLite 单文件数据库:
 *       %LOCALAPPDATA%\JyutIME\user.db
 *   (若 LOCALAPPDATA 取不到则退回 %APPDATA%\JyutIME\user.db;
 *    测试时可设置环境变量 JYUTIME_MEMORY_DB 指向临时库,见 Memory.cpp)
 *   以前版本把记忆存在注册表 HKCU\Software\JyutIME\WordMemory 里(REG_MULTI_SZ);
 *   升级后首次打开数据库会自动把旧值导入 SQLite 并写 meta 标记,之后不再重复。
 *
 * 二、数据模型(words 表,主键 (key, word))
 *   key    —— 输入时敲下的粤拼字母键(纯小写 ASCII,不含声调和分隔符),如 "neihou";
 *   word   —— 用户上屏的词(UTF-16,原样保存);
 *   pinyin —— 上屏时那个候选的完整粤拼(带声调、音节间空格),用于候选窗显示;
 *              旧数据没有这一列时为空串,查词层会按单字读音临时拼出来;
 *   count  —— 这个 (key, word) 组合被用户上屏选中的次数,次数大的排前面;
 *   created/updated —— 首次/最近一次写入的 Unix 时间戳(秒),用于排查和后续维护。
 *
 * 三、为什么用 SQLite 而不是注册表
 *   1) 注册表 REG_MULTI_SZ 每次修改都要整块读写,词条多时越来越慢,也不方便单条删除;
 *   2) SQLite 支持按主键索引查询、事务批量导入导出,设置界面可以分页/筛选;
 *   3) 输入法 DLL 会被记事本、浏览器、微信等每个宿主进程各加载一份,设置程序又在
 *      另一个进程里运行;SQLite 文件锁能保证多进程读写一致,任何地方增删词条都
 *      立即对其它进程可见,不需要维护"缓存失效"逻辑。
 *
 * 四、并发与错误处理约定
 *   - 每个进程内有一个 SQLite 连接和一个互斥锁(见 Memory.cpp 的 g_lock/g_db),
 *     只保护本进程线程;跨进程靠 SQLite 自身文件锁 + busy_timeout(3 秒)同步。
 *   - 数据库打不开、被占用或磁盘不可写时,所有接口静默降级:查询返回空表、
 *     修改直接忽略、Count 返回 0,绝不抛异常或弹窗影响打字。
 *   - Add 是同步写盘,调用方(上屏学习)通常处于输入法 UI 线程;数据量很小,
 *     但大量连续上屏或其它进程长时间占用写锁时可能等待 file lock,需要注意。
 *
 * 五、主要调用关系
 *   TextService::LearnChoice  -> Memory::Add(...)          每次上屏记一次
 *   Dictionary::Lookup         -> Memory::GetRecords(key)  精确记忆提权
 *                              -> Memory::All()           开模糊音时按 Canon 比对全部记忆
 *   JyutIMEConfig 词典管理页    -> Memory::All/Remove/Import/Clear/Count
 *
 * 六、接口一览
 *   Memory::Add(key, word, pinyin) —— 每次上屏记录一次(次数 +1 或插入新词);
 *   Memory::Get(key)               —— 按输入键取 (词, 次数),按次数降序;
 *   Memory::GetRecords(key)        —— 同上,但带完整拼音;
 *   Memory::All()                  —— 全部记录快照(模糊音匹配 / 设置界面);
 *   Memory::Remove(key, word)      —— 删除一条(设置界面"删除选中"用);
 *   Memory::Import(records)        —— 批量导入,已有 (key,word) 的次数被文件覆盖;
 *   Memory::Count()                —— 当前总条数;
 *   Memory::Clear()                —— 清空 words 表全部记录(表结构保留)。
 *============================================================================*/

#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace Memory
{
    // 一条记忆记录,对应 words 表的一行(查询结果由调用方独立持有,不引用数据库内存)
    struct Record
    {
        std::string  key;       // 输入键:纯小写 ASCII 字母,如 "neihou"
        std::wstring word;      // 上屏的词,UTF-16 原样保存
        int          count;     // 上屏次数,>=1
        std::wstring pinyin;    // 上屏时的完整粤拼(带声调),如 L"nei5 hou2";
                                // 旧版迁移记录或空值可能为空串,显示时由上层兜底
    };

    // 取某个输入键记忆的词,按"上屏次数降序、词升序"排列;没有记忆返回空表。
    // key 为空或数据库不可用时也返回空表,不抛异常。
    std::vector<std::pair<std::wstring, int>> Get(const std::string& key);

    // 与 Get 相同的筛选/排序规则,但保留完整记录(含 key 和 pinyin),
    // 主要给用户造词显示完整拼音用(见 Dictionary::Lookup 第 6 段)。
    std::vector<Record> GetRecords(const std::string& key);

    // 取全部记忆记录的一份拷贝,排序为 key 升序、同 key 内 count 降序、word 升序。
    // 给"模糊音"用:记忆的输入键和这次的输入可能拼写不同(以前记的是词典拼写
    // waanzansi,这次打的是 wanzansi),精确查找会漏,所以把全部记录交给调用方,
    // 由它按当前模糊规则挑出"算同音"的(见 Dictionary::Lookup 第 6 段)。
    // 注意:开模糊音时该函数每次按键都会全表读取,词库很大时会成为性能热点。
    std::vector<Record> All();

    // 记录:用户用这个输入键上屏了这个词(次数 +1,立即存盘)。
    // - (key, word) 不存在:插入新行,count=1,created=updated=当前时间;
    // - 已存在:count+1,updated 更新;pinyin 非空时覆盖旧拼音,传空/不传则保留旧值。
    // key 或 word 为空时直接忽略。同步执行 SQLite 事务,失败静默返回。
    void Add(const std::string& key, const std::wstring& word,
             const std::wstring& pinyin = std::wstring());

    // 删除一条记忆(key + word 都精确匹配,区分大小写);确实删掉了返回 true,
    // 不存在、参数为空或数据库不可用返回 false。
    bool Remove(const std::string& key, const std::wstring& word);

    // 批量导入:逐个写入 records,每个 (key, word) 的 count 以记录里的 count 为准
    // (覆盖,不是累加);pinyin 非空覆盖、为空保留旧值;key/word 为空或 count<=0 的
    // 记录跳过。整批放在同一个事务里提交,返回成功写入的条数;事务提交失败返回 0。
    // 由设置界面同步调用,大量数据时应控制文件大小避免长时间占用 UI 线程。
    size_t Import(const std::vector<Record>& records);

    // 全部记忆条数;数据库不可用或有错误时返回 0。
    size_t Count();

    // 清空全部记忆(DELETE FROM words,保留表结构和自增无关的索引);
    // 不可恢复,设置界面的"清空全部"会先弹确认框。数据库不可用时静默忽略。
    void Clear();
}