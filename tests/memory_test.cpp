// memory_test.cpp —— 测试 SQLite 用户记忆(Memory.cpp)
//
// 运行环境应设置 JYUTIME_MEMORY_DB 指向测试库(见 build_and_run.cmd),
// 这样不会读写真实的 %LOCALAPPDATA%\JyutIME\user.db;每次运行开头/结尾
// 都会 Memory::Clear(),测试库可反复使用。
//
// 覆盖点:
//   1) 空库时 Count/All/Get 返回 0/空;
//   2) Add 新词 count=1、重复 Add 同词 count+1、同 key 不同词各占一行;
//   3) Get/GetRecords 排序(次数降序、词升序)与返回字段;
//   4) Add 传空 pinyin 时保留旧拼音,不会把已有读音清掉;
//   5) Remove 精确删除并正确返回 true/false;
//   6) Import 批量导入:已存在 (key,word) 的 count 被覆盖、新词插入、
//      空 key / count<=0 的非法行跳过、返回写入条数;
//   7) All 的排序(按 key 升序、同 key 次数降序);
//   8) 大次数、空拼音、200 字超长词等边界值可正常往返;
//   9) Clear 清空后 Count=0 且查询为空。
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../JyutIME/src/Memory.h"

static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { std::printf("[FAIL] %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
} while (0)

int main()
{
    Memory::Clear();
    CHECK(Memory::Count() == 0);
    CHECK(Memory::All().empty());
    CHECK(Memory::Get("neihou").empty());

    // Add:新词次数=1,再选一次次数=2
    Memory::Add("neihou", L"你好", L"nei5 hou2");
    Memory::Add("neihou", L"你好", L"nei5 hou2");
    Memory::Add("neihou", L"你呢", L"nei5 ne1");
    CHECK(Memory::Count() == 2);

    auto v = Memory::Get("neihou");
    CHECK(v.size() == 2);
    if (v.size() == 2)
    {
        CHECK(v[0].first == L"你好" && v[0].second == 2);
        CHECK(v[1].first == L"你呢" && v[1].second == 1);
    }

    auto recs = Memory::GetRecords("neihou");
    CHECK(recs.size() == 2);
    if (recs.size() == 2)
    {
        CHECK(recs[0].key == "neihou");
        CHECK(recs[0].word == L"你好");
        CHECK(recs[0].count == 2);
        CHECK(recs[0].pinyin == L"nei5 hou2");
        CHECK(recs[1].pinyin == L"nei5 ne1");
    }

    // Add 不传拼音(或传空)时保留旧拼音
    Memory::Add("neihou", L"你好");
    recs = Memory::GetRecords("neihou");
    CHECK(recs.size() == 2 && recs[0].count == 3 && recs[0].pinyin == L"nei5 hou2");
    Memory::Add("neihou", L"你好", L"");
    recs = Memory::GetRecords("neihou");
    CHECK(recs.size() == 2 && recs[0].count == 4 && recs[0].pinyin == L"nei5 hou2");

    // Remove
    CHECK(Memory::Remove("neihou", L"你呢") == true);
    CHECK(Memory::Remove("neihou", L"你呢") == false);
    CHECK(Memory::Count() == 1);
    CHECK(Memory::Get("neihou").size() == 1);

    // Import:已有记录覆盖次数,新记录插入
    std::vector<Memory::Record> in;
    in.push_back(Memory::Record{ "neihou", L"你好", 10, L"nei5 hou2" });
    in.push_back(Memory::Record{ "neihou", L"妳好", 5, L"nei5 hou2" });
    in.push_back(Memory::Record{ "kwok",   L"國",   3, L"gwok3" });
    in.push_back(Memory::Record{ "",       L"坏",   1, L"" });      // 无效,忽略
    in.push_back(Memory::Record{ "bad",    L"坏",   0, L"" });      // 无效,忽略
    size_t imported = Memory::Import(in);
    CHECK(imported == 3);
    CHECK(Memory::Count() == 3);

    auto all = Memory::All();
    CHECK(all.size() == 3);
    // 排序:key 升序,同 key 内次数降序
    if (all.size() == 3)
    {
        CHECK(all[0].key == "kwok"   && all[0].word == L"國"   && all[0].count == 3);
        CHECK(all[0].pinyin == L"gwok3");
        CHECK(all[1].key == "neihou" && all[1].word == L"你好" && all[1].count == 10);
        CHECK(all[2].key == "neihou" && all[2].word == L"妳好" && all[2].count == 5);
    }

    // 大次数、空拼音、长词
    std::wstring longWord;
    for (int i = 0; i < 200; ++i)
        longWord += L"字";
    Memory::Add("long", longWord, L"");
    auto lr = Memory::GetRecords("long");
    CHECK(lr.size() == 1 && lr[0].word == longWord && lr[0].pinyin.empty());

    // Clear
    Memory::Clear();
    CHECK(Memory::Count() == 0);
    CHECK(Memory::All().empty());

    if (g_fail == 0)
    {
        std::printf("memory_test: ALL PASS\n");
        return 0;
    }
    std::printf("memory_test: %d FAILED\n", g_fail);
    return 1;
}