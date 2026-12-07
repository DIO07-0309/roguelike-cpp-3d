// P2: ModManager 目录扫描契约 (Windows FindFirstFile / POSIX filesystem 同一套断言)
// 回归: POSIX 分支曾是 stub, 非 Windows 平台无法加载 mod.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "core/mod_manager.h"

namespace fs = std::filesystem;

namespace {

// 临时 mods 目录: 1 个有效 mod + 1 个无清单目录 + 1 个坏 JSON.
struct ModDirGuard {
    fs::path root;
    ModDirGuard() {
        root = fs::temp_directory_path() / "roguelike_mod_test";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "good_mod");
        fs::create_directories(root / "no_manifest");
        fs::create_directories(root / "bad_json");
        std::ofstream(root / "good_mod" / "mod.json")
            << R"({"id":"good_mod","name":"Good","version":"1.0"})";
        std::ofstream(root / "bad_json" / "mod.json") << "{ not json";
    }
    ~ModDirGuard() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

}  // namespace

TEST(ModManager, ScansOnlyValidModDirs) {
    ModDirGuard guard;
    ModManager mm;
    mm.scan(guard.root.string());
    ASSERT_EQ(mm.total_count(), 1) << "无清单/坏 JSON 目录必须被跳过";
    EXPECT_EQ(mm.all()[0].id, "good_mod");
    EXPECT_EQ(mm.all()[0].name, "Good");
    EXPECT_TRUE(mm.all()[0].valid);
}

TEST(ModManager, MissingDirectoryIsNoOp) {
    ModManager mm;
    mm.scan((fs::temp_directory_path() / "__no_such_mods_dir__").string());
    EXPECT_EQ(mm.total_count(), 0);
}
