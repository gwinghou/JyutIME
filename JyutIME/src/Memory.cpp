/*==============================================================================
 * Memory.cpp —— 记忆功能实现(SQLite 用户词库)
 *
 * 一、数据库位置与降级
 *   默认:%LOCALAPPDATA%\JyutIME\user.db
 *   - 若环境变量 JYUTIME_MEMORY_DB 存在且非空,优先使用它(测试用它隔离用户数据,
 *     此时默认不自动迁移旧注册表,除非定义了 JYUTIME_TEST_MIGRATE);
 *   - LOCALAPPDATA 取不到时退回 %APPDATA%\JyutIME\user.db;
 *   - 目录不存在则尝试创建,创建失败/数据库打不开/建表失败都返回 false,
 *     后续所有查询返回空、写入静默忽略,保证输入法主流程不受影响。
 *
 * 二、表结构(首次打开时 CREATE TABLE IF NOT EXISTS)
 *   words(key TEXT NOT NULL, word TEXT NOT NULL, pinyin TEXT NOT NULL DEFAULT '',
 *         count INTEGER NOT NULL DEFAULT 1, created INTEGER NOT NULL DEFAULT 0,
 *         updated INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(key, word))
 *   - key 是纯小写 ASCII 拼音键;word 和 pinyin 用 UTF-16 绑定(SQLite 内部按 UTF-8 存);
 *   - 主键 (key, word) 保证同键同词只有一行,重复上屏只增加 count;
 *   - idx_words_count ON words(count DESC) 让按次数排序的查询更快(界面展示常用词);
 *   - meta(k TEXT PRIMARY KEY, v TEXT) 存内部标记,目前用 registry_migrated=1
 *     记录"旧注册表 WordMemory 已迁移完成"。
 *
 * 三、为什么不用进程内缓存
 *   输入法 DLL 被每个程序各加载一份,设置程序又在另一个进程里改词库;
 *   每次直接查 SQLite(表很小、有索引,一次查询几十微秒),任何进程增删
 *   立即对其它进程可见,不需要再搞注册表修改时间那套同步。
 *   代价是开模糊音时 Dictionary::Lookup 每键会 Memory::All() 全表读一次,
 *   以及每个宿主进程各持有一个 SQLite 连接和文件锁句柄。
 *
 * 四、并发与事务
 *   每个进程一份静态 g_db 和一个 g_lock(std::mutex):
 *   - g_lock 只保护同一进程内多个输入法线程/设置线程对同一连接的访问(SQLite
 *     虽然可以配 SERIALIZED,但加锁让语句生命周期和事务边界更直观);
 *   - 跨进程靠 SQLite 文件锁,打开时设 busy_timeout=3000ms,遇到其它进程持写锁
 *     最多等 3 秒;仍拿不到就失败返回,不会无限阻塞;
 *   - Add/Import 用 BEGIN IMMEDIATE 一开始就拿写锁,避免"先读后写升级锁"时
 *     出现 SQLITE_BUSY;除 Import 整批提交外,其余写操作都是单条立即提交。
 *
 * 五、PRAGMA 选择(兼容 SQLite 3.8.11.1 与老系统)
 *   journal_mode=TRUNCATE:提交后把回滚日志截成 0 字节而不是删除。默认 DELETE
 *     模式在删日志失败的环境里曾出现"CREATE TABLE 返回成功但库还是 0 字节、
 *     提交静默丢失"的问题;TRUNCATE 同样保证事务原子性,而且老系统都支持。
 *   synchronous=NORMAL:平衡可靠性与写盘延迟(回滚日志模式下崩溃一般不会损坏库,
 *     极端断电可能丢最后少量事务);
 *   temp_store=MEMORY:临时索引/排序放内存,减少临时文件;
 *   没有使用 WAL(3.8.11 支持但会 mult-file 且老系统目录权限/网络盘更复杂)。
 *
 * 六、SQLite 版本说明
 *   third_party/sqlite 是 3.8.11.1 amalgamation —— 支持 Windows XP 的最后一个版本,
 *   静态编进 JyutIME.dll 和 JyutIMEConfig.exe,不依赖外部 sqlite3.dll。
 *   该版本没有 3.24 才引入的 UPSERT(ON CONFLICT DO UPDATE),所以 Add/Import
 *   都采用"事务内先 UPDATE,changes==0 再 INSERT"(Import)或
 *   "INSERT OR IGNORE,changes==0 再 UPDATE"(Add)的写法。
 *
 * 七、旧数据迁移
 *   SQLite 之前,记忆存于 HKCU\Software\JyutIME\WordMemory(REG_MULTI_SZ),
 *   每行格式 "key<TAB>word<TAB>count[<TAB>pinyin]"。
 *   首次成功打开默认库时执行 MigrateLegacyLocked():读旧值 -> 事务写入 words ->
 *   设置 meta 标记 -> 删除注册表旧值。即使删旧值失败也不会重复迁移。
 *
 * 八、错误处理原则
 *   DLL 里不能弹窗也不能抛异常:任何 SQLite 步骤失败都退化为返回空/0/false/no-op,
 *   保证输入法仍能继续打字(只是没有记忆提权)。设置界面通过返回值提示导入条数。
 *============================================================================*/

#include <windows.h>

#include <algorithm>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include "../../third_party/sqlite/sqlite3.h"
#include "Memory.h"

namespace
{
    /*---------------------------------------------------------------------------
     * 进程内全局状态
     *   g_lock —— 保护本进程内所有对 g_db 的访问;函数返回前自动释放。
     *   g_db   —— 懒打开的 SQLite 连接;每个加载了本 DLL 的宿主进程各有一份,
     *             进程退出时由系统回收,不需要显式 sqlite3_close。
     *   注意:锁只解决同进程多线程;跨进程一致性由 SQLite 文件锁 + busy_timeout 保证。
     *-------------------------------------------------------------------------*/
    std::mutex g_lock;
    sqlite3*   g_db = nullptr;

    const wchar_t* kRegKeyPath   = L"Software\\JyutIME";   // 旧版记忆所在注册表路径
    const wchar_t* kRegValueName = L"WordMemory";          // 旧版记忆值名(REG_MULTI_SZ)

    /*---------------------------------------------------------------------------
     * 小工具:锁内执行固定 SQL / 时间 / 绑定与取值
     *-------------------------------------------------------------------------*/
    // 在当前连接上执行一句不需要参数的 SQL;连接不存在或执行失败返回 false。
    // 调用方必须已持有 g_lock。用于 PRAGMA / CREATE TABLE / BEGIN / COMMIT 等。
    bool ExecLocked(const char* sql)
    {
        return g_db != nullptr &&
               sqlite3_exec(g_db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    // 当前 Unix 时间戳(秒),写入 created/updated 字段;秒级精度对词频统计足够。
    sqlite3_int64 NowSeconds()
    {
        return (sqlite3_int64)std::time(nullptr);
    }

    // 绑定 UTF-8/ASCII 文本参数。SQLITE_TRANSIENT 表示让 SQLite 立刻拷贝一份:
    // 这里的 std::string 往往来自调用方临时对象,语句执行期间生命周期不可靠。
    void BindKey(sqlite3_stmt* st, int idx, const std::string& s)
    {
        sqlite3_bind_text(st, idx, s.c_str(), (int)s.size(), SQLITE_TRANSIENT);
    }

    // 绑定 UTF-16 宽字符串(词/拼音),按字节数传入,SQLite 内部转成 UTF-8 落盘;
    // 同样用 SQLITE_TRANSIENT 拷贝,避免语句 step 前原 wstring 被销毁。
    void BindW(sqlite3_stmt* st, int idx, const std::wstring& s)
    {
        sqlite3_bind_text16(st, idx, s.c_str(), (int)(s.size() * sizeof(wchar_t)),
                            SQLITE_TRANSIENT);
    }

    // 从结果列读宽字符串:必须先用 column_text16 拿指针,再用 column_bytes16
    // 拿该文本的字节数(不是列声明长度);NULL 返回空串。
    std::wstring ColW(sqlite3_stmt* st, int col)
    {
        const void* p = sqlite3_column_text16(st, col);
        if (p == nullptr)
            return std::wstring();
        int bytes = sqlite3_column_bytes16(st, col);
        return std::wstring(reinterpret_cast<const wchar_t*>(p),
                            (size_t)bytes / sizeof(wchar_t));
    }

    // 从结果列读 ASCII/UTF-8 字符串,和 ColW 同样的两步取值法。
    std::string ColA(sqlite3_stmt* st, int col)
    {
        const unsigned char* p = sqlite3_column_text(st, col);
        if (p == nullptr)
            return std::string();
        int bytes = sqlite3_column_bytes(st, col);
        return std::string(reinterpret_cast<const char*>(p), (size_t)bytes);
    }

    // RAII 预编译语句包装:析构自动 sqlite3_finalize,避免任何提前 return 泄漏 stmt;
    // Prepare 失败时 s 保持 nullptr,调用方需检查返回值。
    struct Stmt
    {
        sqlite3_stmt* s = nullptr;
        Stmt() = default;
        ~Stmt() { if (s != nullptr) sqlite3_finalize(s); }
        Stmt(const Stmt&) = delete;
        Stmt& operator=(const Stmt&) = delete;

        bool Prepare(const char* sql)
        {
            return sqlite3_prepare_v2(g_db, sql, -1, &s, nullptr) == SQLITE_OK;
        }
    };

    // 读 meta 表里的值(不存在或失败返回空串);调用方需持锁。
    // 目前只用于 registry_migrated 标记,判断旧注册表迁移是否已做过。
    std::string MetaGetLocked(const char* key)
    {
        Stmt st;
        if (!st.Prepare("SELECT v FROM meta WHERE k=?1"))
            return std::string();
        sqlite3_bind_text(st.s, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st.s) != SQLITE_ROW)
            return std::string();
        return ColA(st.s, 0);
    }

    // 写 meta(k,v),已有则覆盖(3.8.11.1 没有 UPSERT,用 INSERT OR REPLACE);
    // 调用方需持锁,失败静默忽略(迁移标记写失败下次会再尝试迁移,但旧值未删也幂等)。
    void MetaSetLocked(const char* key, const char* value)
    {
        Stmt st;
        if (!st.Prepare("INSERT OR REPLACE INTO meta(k,v) VALUES(?1,?2)"))
            return;
        sqlite3_bind_text(st.s, 1, key, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.s, 2, value, -1, SQLITE_TRANSIENT);
        sqlite3_step(st.s);
    }

    /*---------------------------------------------------------------------------
     * 旧版注册表记忆(REG_MULTI_SZ)读取,只在首次迁移时用
     * 注册表位置:HKCU\Software\JyutIME -> WordMemory(REG_MULTI_SZ)
     * 每行:"key <TAB> word <TAB> count [<TAB> pinyin]" (宽字符串,行间 \0 分隔)
     * 解析规则:
     *   - 至少要有前 3 列(tab 分隔),第 4 列完整拼音可省略(旧版本没有);
     *   - key 逐 wchar_t 截为 char,只适合旧版纯 ASCII 字母键;
     *   - count 用 _wtoi 解析,<=0 或 key/word 为空的行直接跳过;
     *   - 读不到注册表项/值/类型不是 REG_MULTI_SZ 时返回空表,不算错误。
     *-------------------------------------------------------------------------*/
    std::vector<Memory::Record> ReadLegacyRegistry()
    {
        std::vector<Memory::Record> rows;
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegKeyPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return rows;

        DWORD type = 0, bytes = 0;
        if (RegQueryValueExW(hKey, kRegValueName, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS
            && type == REG_MULTI_SZ && bytes >= sizeof(wchar_t))
        {
            // 多分配 2 个 wchar_t 作为结尾双 NUL 的保险,防止异常数据越界
            std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 2, L'\0');
            if (RegQueryValueExW(hKey, kRegValueName, nullptr, &type,
                                 (LPBYTE)buf.data(), &bytes) == ERROR_SUCCESS)
            {
                for (const wchar_t* p = buf.data(); *p != L'\0'; )
                {
                    std::wstring line(p);
                    p += line.size() + 1;          // REG_MULTI_SZ 每行以单个 NUL 结尾

                    // 找前三个 Tab 的位置:key | word | count | [pinyin]
                    size_t t1 = line.find(L'\t');
                    size_t t2 = (t1 == std::wstring::npos) ? std::wstring::npos
                                                           : line.find(L'\t', t1 + 1);
                    if (t1 == std::wstring::npos || t2 == std::wstring::npos)
                        continue;
                    size_t t3 = line.find(L'\t', t2 + 1);
                    size_t countEnd = (t3 == std::wstring::npos) ? line.size() : t3;

                    std::string key;
                    key.reserve(t1);
                    for (size_t i = 0; i < t1; ++i)
                        key.push_back((char)line[i]);
                    std::wstring word  = line.substr(t1 + 1, t2 - t1 - 1);
                    int count = _wtoi(line.substr(t2 + 1, countEnd - t2 - 1).c_str());
                    std::wstring pinyin = (t3 == std::wstring::npos)
                                          ? std::wstring() : line.substr(t3 + 1);
                    if (!key.empty() && !word.empty() && count > 0)
                        rows.push_back(Memory::Record{ key, word, count, pinyin });
                }
            }
        }
        RegCloseKey(hKey);
        return rows;
    }

    /*---------------------------------------------------------------------------
     * 旧注册表 -> SQLite 的一次性迁移;调用方需持 g_lock 且 g_db 已建表。
     * 幂等性:开始先查 meta.registry_migrated,是 "1" 就直接返回,以后每次打开
     * 都只多一次单行查询。顺序:读旧值 -> 事务 INSERT OR REPLACE 写入 -> 置标记 ->
     * 删除注册表旧值(失败无所谓,标记已经写了,下次不会再迁移)。
     * 迁移不依赖旧行是否有效;没有旧值也会置标记,避免每次启动都去读注册表。
     *-------------------------------------------------------------------------*/
    void MigrateLegacyLocked()
    {
        if (MetaGetLocked("registry_migrated") == "1")
            return;

        std::vector<Memory::Record> rows = ReadLegacyRegistry();
        if (!rows.empty())
        {
            ExecLocked("BEGIN IMMEDIATE;");
            Stmt ins;
            if (ins.Prepare("INSERT OR REPLACE INTO words(key,word,pinyin,count,created,updated)"
                            " VALUES(?1,?2,?3,?4,?5,?5)"))
            {
                const sqlite3_int64 now = NowSeconds();
                for (const Memory::Record& r : rows)
                {
                    sqlite3_reset(ins.s);          // 复用同一预编译语句,重置到初始状态
                    sqlite3_clear_bindings(ins.s); // 清掉上一轮绑定,避免残留
                    BindKey(ins.s, 1, r.key);
                    BindW(ins.s, 2, r.word);
                    BindW(ins.s, 3, r.pinyin);
                    sqlite3_bind_int(ins.s, 4, r.count);
                    sqlite3_bind_int64(ins.s, 5, now);
                    sqlite3_step(ins.s);
                }
            }
            ExecLocked("COMMIT;");
        }
        MetaSetLocked("registry_migrated", "1");

        // 迁移完成后删掉注册表旧值(失败也没关系,之后不会再迁移)
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegKeyPath, 0, KEY_WRITE, &hKey) == ERROR_SUCCESS)
        {
            RegDeleteValueW(hKey, kRegValueName);
            RegCloseKey(hKey);
        }
    }

    /*---------------------------------------------------------------------------
     * EnsureOpenLocked —— 打开数据库并建表(首次调用时)
     *
     * BuildDbPath:确定 user.db 的完整路径。
     *   1) 先看环境变量 JYUTIME_MEMORY_DB(测试隔离用,设置后 testOverride=true,
     *      默认不触发旧注册表迁移,避免测试污染真实用户数据);
     *   2) 再找 LOCALAPPDATA;没有就退回 APPDATA(比如特殊账户环境);
     *   3) 在 base 下建 JyutIME 子目录(CreateDirectoryW 已存在会失败,忽略,只要后续
     *      能打开数据库就行);都取不到返回 false。
     *-------------------------------------------------------------------------*/
    bool BuildDbPath(std::wstring& path, bool& testOverride)
    {
        wchar_t buf[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"JYUTIME_MEMORY_DB", buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH)
        {
            path.assign(buf, n);
            testOverride = true;
            return true;
        }

        n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return false;

        std::wstring dir(buf, n);
        dir += L"\\JyutIME";
        CreateDirectoryW(dir.c_str(), nullptr);      // 已存在会失败,忽略
        path = dir + L"\\user.db";
        testOverride = false;
        return true;
    }

    /*---------------------------------------------------------------------------
     * EnsureOpenLocked —— 懒打开 SQLite 连接、设置 PRAGMA、建表、首次迁移。
     *
     * 调用方必须已持有 g_lock。成功时 g_db != nullptr;任何一步失败都会关闭连接、
     * 把 g_db 复位为 nullptr 并返回 false,下次再调用会重新尝试打开。
     * 步骤:
     *   1) 解析路径并 sqlite3_open16 打开(UTF-16 API,直接接收 wchar_t 路径);
     *   2) 设 busy_timeout=3000ms:多宿主进程同时写时等待而不是立刻报 SQLITE_BUSY;
     *   3) 临时赋 g_db 让 ExecLocked 可用,设置 PRAGMA 并建 words/meta 表和索引;
     *   4) 建表/PRAGMA 失败则关闭连接回滚 g_db,返回 false;
     *   5) 默认数据库路径下执行一次旧注册表迁移;测试库(环境覆盖)默认跳过,
     *      只有测试编译宏 JYUTIME_TEST_MIGRATE 打开时才迁移到测试库。
     *-------------------------------------------------------------------------*/
    bool EnsureOpenLocked()
    {
        if (g_db != nullptr)
            return true;

        std::wstring path;
        bool testOverride = false;
        if (!BuildDbPath(path, testOverride))
            return false;

        sqlite3* db = nullptr;
        if (sqlite3_open16(path.c_str(), &db) != SQLITE_OK)
        {
            if (db != nullptr)
                sqlite3_close(db);
            return false;
        }
        sqlite3_busy_timeout(db, 3000);              // 多进程同时写时等一会儿
        g_db = db;

        // 回滚日志用 TRUNCATE 模式:提交后把日志文件截成 0 字节而不是删除。
        // (默认的 DELETE 模式在部分环境里删日志失败会导致提交静默丢失;TRUNCATE 同样
        // 保证事务原子性,老旧系统也都支持。)
        // synchronous=NORMAL:减少每次提交的 fsync;temp_store=MEMORY:排序走内存。
        // 建表用 IF NOT EXISTS,老用户已有库升级时不会覆盖数据。
        // idx_words_count:按次数倒序取常用词/导入导出排序时避免全表排序。
        bool ok = ExecLocked("PRAGMA journal_mode=TRUNCATE;")
               && ExecLocked("PRAGMA synchronous=NORMAL;")
               && ExecLocked("PRAGMA temp_store=MEMORY;")
               && ExecLocked(
                    "CREATE TABLE IF NOT EXISTS words("
                    " key TEXT NOT NULL,"
                    " word TEXT NOT NULL,"
                    " pinyin TEXT NOT NULL DEFAULT '',"
                    " count INTEGER NOT NULL DEFAULT 1,"
                    " created INTEGER NOT NULL DEFAULT 0,"
                    " updated INTEGER NOT NULL DEFAULT 0,"
                    " PRIMARY KEY(key, word));"
                    "CREATE INDEX IF NOT EXISTS idx_words_count ON words(count DESC);"
                    "CREATE TABLE IF NOT EXISTS meta(k TEXT PRIMARY KEY, v TEXT);");
        if (!ok)
        {
            sqlite3_close(g_db);
            g_db = nullptr;
            return false;
        }

        #ifdef JYUTIME_TEST_MIGRATE     // 测试用:允许在指定测试库上跑旧注册表迁移
        MigrateLegacyLocked();
#else
        if (!testOverride)
            MigrateLegacyLocked();                   // 旧注册表记忆 -> SQLite(只做一次)
#endif
        return true;
    }
}

/*==============================================================================
 * Memory::Get —— 取记忆词(按次数降序)
 *
 * 返回值:vector<(词, 次数)>,同次数按词升序保证排序稳定;
 * 只查 key 列,不返回 pinyin/时间戳,适合只需要提权排名的调用方。
 * 锁范围包含整个查询和结果拷贝,避免同进程其它线程同时改动 g_db;
 * 查询失败/未初始化返回空表。
 *============================================================================*/
std::vector<std::pair<std::wstring, int>> Memory::Get(const std::string& key)
{
    std::lock_guard<std::mutex> guard(g_lock);
    std::vector<std::pair<std::wstring, int>> result;
    if (!EnsureOpenLocked())
        return result;

    Stmt st;
    if (!st.Prepare("SELECT word, count FROM words WHERE key=?1"
                    " ORDER BY count DESC, word ASC"))
        return result;
    BindKey(st.s, 1, key);
    // sqlite3_step 逐行推进,直到 SQLITE_DONE 或错误(非 ROW 即退出)
    while (sqlite3_step(st.s) == SQLITE_ROW)
        result.emplace_back(ColW(st.s, 0), sqlite3_column_int(st.s, 1));
    return result;
}

/*==============================================================================
 * Memory::GetRecords —— 取记忆记录(含完整拼音,按次数降序)
 *
 * 和 Get 的筛选/排序完全一致,只是多取 key 和 pinyin 两列,返回结构体便于
 * Dictionary::Lookup 构造用户造词候选时保持完整拼音显示;调用方拿到的是拷贝,
 * 函数返回后不依赖 SQLite 内部缓冲。
 *============================================================================*/
std::vector<Memory::Record> Memory::GetRecords(const std::string& key)
{
    std::lock_guard<std::mutex> guard(g_lock);
    std::vector<Record> result;
    if (!EnsureOpenLocked())
        return result;

    Stmt st;
    if (!st.Prepare("SELECT key, word, count, pinyin FROM words WHERE key=?1"
                    " ORDER BY count DESC, word ASC"))
        return result;
    BindKey(st.s, 1, key);
    while (sqlite3_step(st.s) == SQLITE_ROW)
    {
        Record r;
        r.key    = ColA(st.s, 0);
        r.word   = ColW(st.s, 1);
        r.count  = sqlite3_column_int(st.s, 2);
        r.pinyin = ColW(st.s, 3);
        result.push_back(std::move(r));
    }
    return result;
}

/*==============================================================================
 * Memory::All —— 取全部记忆记录(给模糊音匹配 / 设置界面用,见 Memory.h)
 *
 * 查询不带 WHERE,按 key 升序、同 key 次数降序、词升序返回全表拷贝。
 * 两处调用方:
 *   1) Dictionary::Lookup 开模糊音时:需要对每条记录的 key 重新 Canon() 比对;
 *   2) JyutIMEConfig 词典页:需要展示全部记录并支持删除/导出。
 * 注意全表读取的代价随词条数线性增长,不要在精确查词路径无条件调用。
 *============================================================================*/
std::vector<Memory::Record> Memory::All()
{
    std::lock_guard<std::mutex> guard(g_lock);
    std::vector<Record> all;
    if (!EnsureOpenLocked())
        return all;

    Stmt st;
    if (!st.Prepare("SELECT key, word, count, pinyin FROM words"
                    " ORDER BY key ASC, count DESC, word ASC"))
        return all;
    while (sqlite3_step(st.s) == SQLITE_ROW)
    {
        Record r;
        r.key    = ColA(st.s, 0);
        r.word   = ColW(st.s, 1);
        r.count  = sqlite3_column_int(st.s, 2);
        r.pinyin = ColW(st.s, 3);
        all.push_back(std::move(r));
    }
    return all;
}

/*==============================================================================
 * Memory::Add —— 记一次"这个拼音 -> 用户选了这个词"
 *
 * 语义:同 (key, word) 不存在则插入 count=1 的新行;已存在则 count+1,
 * 并在 pinyin 非空时更新完整拼音(空串保留原值,避免旧调用把已有拼音清掉)。
 * 实现受 SQLite 3.8.11.1 不支持 UPSERT 的限制:
 *   1) BEGIN IMMEDIATE 先拿写锁,避免多进程并发时锁升级失败;
 *   2) INSERT OR IGNORE 尝试插入,changes()!=0 表示新行成功,直接结束;
 *   3) changes()==0 说明主键已存在,再 UPDATE count+1 / updated / pinyin;
 *   4) 任一步失败 ROLLBACK,成功 COMMIT。失败静默返回。
 * 注意这是同步提交,每次上屏都会触发一次小的磁盘事务;若多进程争用写锁,
 * 最长等待 sqlite3_busy_timeout 的 3 秒。
 *============================================================================*/
void Memory::Add(const std::string& key, const std::wstring& word,
                 const std::wstring& pinyin)
{
    if (key.empty() || word.empty())
        return;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!EnsureOpenLocked())
        return;
    if (!ExecLocked("BEGIN IMMEDIATE;"))
        return;

    bool ok = false;
    Stmt ins;
    if (ins.Prepare("INSERT OR IGNORE INTO words(key,word,pinyin,count,created,updated)"
                    " VALUES(?1,?2,?3,1,?4,?4)"))
    {
        const sqlite3_int64 now = NowSeconds();
        BindKey(ins.s, 1, key);
        BindW(ins.s, 2, word);
        BindW(ins.s, 3, pinyin);
        sqlite3_bind_int64(ins.s, 4, now);
        if (sqlite3_step(ins.s) == SQLITE_DONE)
        {
            ok = true;
            if (sqlite3_changes(g_db) == 0)
            {
                // 已经学过:次数 +1;传了完整拼音就更新它(空则保留旧值)
                Stmt upd;
                if (upd.Prepare("UPDATE words SET count=count+1,"
                                " pinyin=CASE WHEN ?3<>'' THEN ?3 ELSE pinyin END,"
                                " updated=?4 WHERE key=?1 AND word=?2"))
                {
                    BindKey(upd.s, 1, key);
                    BindW(upd.s, 2, word);
                    BindW(upd.s, 3, pinyin);
                    sqlite3_bind_int64(upd.s, 4, now);
                    ok = (sqlite3_step(upd.s) == SQLITE_DONE);
                }
                else
                {
                    ok = false;
                }
            }
        }
    }

    ExecLocked(ok ? "COMMIT;" : "ROLLBACK;");
}

/*==============================================================================
 * Memory::Remove —— 删除一条记忆(词典管理页"删除选中"用)
 *
 * 按主键 (key, word) 精确删除一行;changes()>0 才返回 true,
 * 这样设置界面重复删/记录不存在时能拿到准确结果。不开显式事务,
 * 单条 DELETE 自身是原子的;参数为空或数据库不可用返回 false。
 *============================================================================*/
bool Memory::Remove(const std::string& key, const std::wstring& word)
{
    if (key.empty() || word.empty())
        return false;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!EnsureOpenLocked())
        return false;

    Stmt st;
    if (!st.Prepare("DELETE FROM words WHERE key=?1 AND word=?2"))
        return false;
    BindKey(st.s, 1, key);
    BindW(st.s, 2, word);
    if (sqlite3_step(st.s) != SQLITE_DONE)
        return false;
    return sqlite3_changes(g_db) > 0;
}

/*==============================================================================
 * Memory::Import —— 批量导入(次数覆盖已有记录;同一事务)
 *
 * 行为:
 *   - 跳过 key/word 为空或 count<=0 的非法记录;
 *   - 同 (key,word) 已存在:UPDATE count 为文件里的值(覆盖,不累加),
 *     pinyin 非空覆盖、空保留旧值,updated 刷新;
 *   - 不存在:INSERT 新行,created/updated 都是当前时间;
 *   - 3.8.11.1 没有 UPSERT,所以逐条 UPDATE,changes()==0 时 INSERT;
 *   - 整批放在一个 BEGIN IMMEDIATE 事务里,一次 COMMIT,避免逐条落盘太慢,
 *     同时让其它宿主进程不会看到导入一半的状态。
 * 返回值:成功写入(更新或插入)的条数;若 COMMIT 失败返回 0(事务回滚)。
 * 注意:单条语句 prepare 失败或非 DONE 的会被跳过,但不会中止整批。
 *============================================================================*/
size_t Memory::Import(const std::vector<Record>& records)
{
    if (records.empty())
        return 0;

    std::lock_guard<std::mutex> guard(g_lock);
    if (!EnsureOpenLocked())
        return 0;
    if (!ExecLocked("BEGIN IMMEDIATE;"))
        return 0;

    const sqlite3_int64 now = NowSeconds();
    size_t okCount = 0;

    Stmt upd, ins;
    if (upd.Prepare("UPDATE words SET count=?3,"
                    " pinyin=CASE WHEN ?4<>'' THEN ?4 ELSE pinyin END,"
                    " updated=?5 WHERE key=?1 AND word=?2")
        && ins.Prepare("INSERT INTO words(key,word,pinyin,count,created,updated)"
                       " VALUES(?1,?2,?4,?3,?5,?5)"))
    {
        for (const Record& r : records)
        {
            if (r.key.empty() || r.word.empty() || r.count <= 0)
                continue;

            // 复用预编译语句前必须 reset 并清空上一轮绑定,否则参数会残留/错位
            sqlite3_reset(upd.s);
            sqlite3_clear_bindings(upd.s);
            BindKey(upd.s, 1, r.key);
            BindW(upd.s, 2, r.word);
            sqlite3_bind_int(upd.s, 3, r.count);
            BindW(upd.s, 4, r.pinyin);
            sqlite3_bind_int64(upd.s, 5, now);
            if (sqlite3_step(upd.s) != SQLITE_DONE)
                continue;

            if (sqlite3_changes(g_db) == 0)
            {
                sqlite3_reset(ins.s);
                sqlite3_clear_bindings(ins.s);
                BindKey(ins.s, 1, r.key);
                BindW(ins.s, 2, r.word);
                sqlite3_bind_int(ins.s, 3, r.count);
                BindW(ins.s, 4, r.pinyin);
                sqlite3_bind_int64(ins.s, 5, now);
                if (sqlite3_step(ins.s) != SQLITE_DONE)
                    continue;
            }
            ++okCount;
        }
    }

    const bool committed = ExecLocked("COMMIT;");
    return committed ? okCount : 0;
}

/*==============================================================================
 * Memory::Count —— 全部记忆条数
 *
 * 走 SELECT COUNT(*),给设置界面显示"共 N 条"以及测试断言用;
 * 数据库不可用/查询失败返回 0。结果用 sqlite3_int64 取回后转 size_t。
 *============================================================================*/
size_t Memory::Count()
{
    std::lock_guard<std::mutex> guard(g_lock);
    if (!EnsureOpenLocked())
        return 0;

    Stmt st;
    if (!st.Prepare("SELECT COUNT(*) FROM words"))
        return 0;
    if (sqlite3_step(st.s) != SQLITE_ROW)
        return 0;
    sqlite3_int64 n = sqlite3_column_int64(st.s, 0);
    return n > 0 ? (size_t)n : 0;
}

/*==============================================================================
 * Memory::Clear —— 清空全部记忆
 *
 * 只做 DELETE FROM words,不 DROP TABLE:表结构/索引保留,后续 Add 立即能继续用,
 * 也避免频繁建表带来的锁和 schema 变化。不可恢复,调用前 UI 必须确认。
 * 数据库不可用或 SQL 失败时静默忽略。
 *============================================================================*/
void Memory::Clear()
{
    std::lock_guard<std::mutex> guard(g_lock);
    if (!EnsureOpenLocked())
        return;
    ExecLocked("DELETE FROM words;");
}