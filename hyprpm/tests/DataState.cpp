#include "../src/core/DataState.hpp"
#include "../src/core/PluginManager.hpp"
#include "../src/helpers/Sys.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unistd.h>

bool writeStateForTest(const std::string& str, const std::string& to);

struct STempDir {
    std::filesystem::path path;

    STempDir() {
        std::string pattern = (std::filesystem::temp_directory_path() / "hyprpm-datastate-XXXXXX").string();
        if (!mkdtemp(pattern.data()))
            return;

        path = pattern;
    }

    ~STempDir() {
        if (path.empty())
            return;

        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    STempDir(const STempDir&)            = delete;
    STempDir& operator=(const STempDir&) = delete;
};

struct SPublishEnv : ::testing::Environment {
    std::filesystem::path root;
    std::filesystem::path failFile;
    std::filesystem::path sudoLog;

    void                  SetUp() override {
        std::string pattern = (std::filesystem::temp_directory_path() / "hyprpm-publish-XXXXXX").string();
        if (!mkdtemp(pattern.data()))
            return;

        root = pattern;
        std::filesystem::create_directories(root / "bin");
        std::filesystem::create_directories(root / "run");
        failFile = root / "fail";
        sudoLog  = root / "sudo.log";

        std::ofstream sudo(root / "bin" / "sudo");
        sudo << "#!/bin/sh\n"
                "export PATH=\"${HYPRPM_TEST_REAL_PATH:-/usr/bin:/bin}\"\n"
                "echo \"$@\" >> \"$HYPRPM_TEST_SUDO_LOG\"\n"
                "mode=$(cat \"$HYPRPM_TEST_FAIL_FILE\" 2>/dev/null || true)\n"
                "if [ \"$1\" = install ]; then\n"
                "  if [ \"$mode\" = install ]; then exit 1; fi\n"
                "  shift\n"
                "  while [ $# -gt 0 ]; do\n"
                "    case \"$1\" in\n"
                "      -o|-g) shift 2 ;;\n"
                "      -m*) shift ;;\n"
                "      *) break ;;\n"
                "    esac\n"
                "  done\n"
                "  cp -f -- \"$1\" \"$2\"\n"
                "  exit $?\n"
                "fi\n"
                "if [ \"$1\" = mv ]; then\n"
                "  if [ \"$mode\" = mv ]; then exit 1; fi\n"
                "  shift\n"
                "  while [ $# -gt 0 ]; do\n"
                "    case \"$1\" in\n"
                "      --) shift; break ;;\n"
                "      -*) shift ;;\n"
                "      *) break ;;\n"
                "    esac\n"
                "  done\n"
                "  mv -f -- \"$1\" \"$2\"\n"
                "  exit $?\n"
                "fi\n"
                "exit 0\n";
        sudo.close();
        std::filesystem::permissions(root / "bin" / "sudo", std::filesystem::perms::owner_all | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec);

        const char* oldPath  = std::getenv("PATH");
        const auto  realPath = std::string{oldPath && *oldPath ? oldPath : "/usr/bin:/bin"};
        setenv("HYPRPM_TEST_REAL_PATH", realPath.c_str(), 1);
        setenv("PATH", ((root / "bin").string() + ":" + realPath).c_str(), 1);
        setenv("XDG_RUNTIME_DIR", (root / "run").c_str(), 1);
        setenv("HYPRPM_TEST_FAIL_FILE", failFile.c_str(), 1);
        setenv("HYPRPM_TEST_SUDO_LOG", sudoLog.c_str(), 1);
    }

    void TearDown() override {
        if (root.empty())
            return;
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    void failWith(const std::string& mode) const {
        std::ofstream(failFile, std::ios::trunc) << mode;
    }
};

static SPublishEnv* publishEnv() {
    static SPublishEnv* env = static_cast<SPublishEnv*>(::testing::AddGlobalTestEnvironment(new SPublishEnv));
    return env;
}

[[maybe_unused]] static const int registered = (publishEnv(), 0);

static std::string                readFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

TEST(DataState, isSafeRepoName) {
    EXPECT_TRUE(DataState::isSafeRepoName("hyprbars"));
    EXPECT_TRUE(DataState::isSafeRepoName("plugin-1"));
    EXPECT_TRUE(DataState::isSafeRepoName("a.b"));

    EXPECT_FALSE(DataState::isSafeRepoName(""));
    EXPECT_FALSE(DataState::isSafeRepoName("."));
    EXPECT_FALSE(DataState::isSafeRepoName(".."));
    EXPECT_FALSE(DataState::isSafeRepoName("foo/bar"));
    EXPECT_FALSE(DataState::isSafeRepoName("/etc/passwd"));
    EXPECT_FALSE(DataState::isSafeRepoName("foo\\bar"));
    EXPECT_FALSE(DataState::isSafeRepoName("a$(b)"));
    EXPECT_FALSE(DataState::isSafeRepoName("a`b"));
    EXPECT_FALSE(DataState::isSafeRepoName("a$b"));
    EXPECT_FALSE(DataState::isSafeRepoName("a'b"));
    EXPECT_FALSE(DataState::isSafeRepoName("a\"b"));
}

TEST(DataState, containedInDirectory) {
    STempDir base;
    ASSERT_FALSE(base.path.empty());

    const auto root    = base.path / "hyprpm";
    const auto sibling = base.path / "hyprpm-evil";
    const auto outside = base.path / "outside";

    std::filesystem::create_directories(root / "child");
    std::filesystem::create_directories(sibling / "repo");
    std::filesystem::create_directories(outside);
    std::filesystem::create_symlink(outside, root / "escape");

    EXPECT_TRUE(DataState::containedInDirectory(root, root / "child"));
    EXPECT_FALSE(DataState::containedInDirectory(root, root));
    EXPECT_FALSE(DataState::containedInDirectory(root, sibling / "repo"));
    EXPECT_FALSE(DataState::containedInDirectory(root, root / ".." / "hyprpm-evil" / "repo"));
    EXPECT_FALSE(DataState::containedInDirectory(root, root / "escape"));
    EXPECT_FALSE(DataState::containedInDirectory(root, root / "escape" / "secret"));
    EXPECT_FALSE(DataState::containedInDirectory(base.path / "missing-root", root / "child"));
}

TEST(DataState, moveFilePublishesAndRejectsDirectories) {
    STempDir base;
    ASSERT_FALSE(base.path.empty());
    const auto src  = base.path / "new";
    const auto dest = base.path / "state.toml";
    std::ofstream(src) << "new";
    std::ofstream(dest) << "old";

    ASSERT_TRUE(NSys::root::moveFile(src.string(), dest.string()));
    EXPECT_EQ(readFile(dest), "new");

    std::filesystem::remove(dest);
    std::filesystem::create_directory(dest);
    std::ofstream(dest / "keep") << "marker";
    std::ofstream(src) << "newer";
    EXPECT_FALSE(NSys::root::moveFile(src.string(), dest.string()));
    EXPECT_EQ(readFile(dest / "keep"), "marker");

    std::filesystem::remove_all(dest);
    const auto elsewhere = base.path / "elsewhere";
    std::filesystem::create_directory(elsewhere);
    std::filesystem::create_symlink(elsewhere, dest);
    EXPECT_FALSE(NSys::root::moveFile(src.string(), dest.string()));
    EXPECT_TRUE(std::filesystem::is_symlink(dest));
    EXPECT_TRUE(std::filesystem::is_empty(elsewhere));
}

TEST(DataState, writeStatePreservesPreviousFileOnFailure) {
    ASSERT_FALSE(publishEnv()->root.empty());
    publishEnv()->failWith("");

    STempDir base;
    ASSERT_FALSE(base.path.empty());
    const auto dest = base.path / "state.toml";
    const auto old  = std::string{"hash = \"abi-old\"\nsystem_headers = true\n"};
    const auto next = std::string{"hash = \"abi-new\"\nsystem_headers = false\n"};
    std::ofstream(dest) << old;

    publishEnv()->failWith("install");
    EXPECT_FALSE(writeStateForTest(next, dest.string()));
    EXPECT_EQ(readFile(dest), old);

    publishEnv()->failWith("mv");
    EXPECT_FALSE(writeStateForTest(next, dest.string()));
    EXPECT_EQ(readFile(dest), old);

    publishEnv()->failWith("");
    EXPECT_TRUE(writeStateForTest(next, dest.string()));
    EXPECT_EQ(readFile(dest), next);
}

TEST(DataState, readGlobalStateDoesNotCreateStore) {
    ASSERT_FALSE(publishEnv()->root.empty());
    const auto before = readFile(publishEnv()->sudoLog);

    g_pPluginManager               = std::make_unique<CPluginManager>();
    g_pPluginManager->m_szUsername = "hyprpm-missing-cache";
    const auto state               = DataState::readGlobalState();

    EXPECT_FALSE(state.useSystemHeaders);
    EXPECT_TRUE(state.headersAbiCompiled.empty());
    EXPECT_FALSE(std::filesystem::exists("/var/cache/hyprpm/hyprpm-missing-cache"));
    EXPECT_EQ(readFile(publishEnv()->sudoLog), before);
}
