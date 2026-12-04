// The version test pins the shape, not the number: duplicating "0.1.0" here would be a
// second place to forget when bumping (CMakeLists.txt is the single source).
#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#include "protekt/version.hpp"

namespace {

bool is_semver(std::string_view text) {
    int dots = 0;
    bool digit_since_dot = false;
    for (const char c : text) {
        if (c == '.') {
            if (!digit_since_dot) {
                return false;
            }
            ++dots;
            digit_since_dot = false;
        } else if (c >= '0' && c <= '9') {
            digit_since_dot = true;
        } else {
            return false;
        }
    }
    return dots == 2 && digit_since_dot;
}

TEST(Version, IsGeneratedAndSemver) {
    EXPECT_FALSE(protekt::version().empty());
    EXPECT_TRUE(is_semver(protekt::version())) << "got: " << protekt::version();
}

// ---- G40: the stamp. The version NUMBER above is a configure-time fact; the commit is not, so it
// is read on every build, and these tests are what say so. They compare relations (the stamp
// against `git rev-parse HEAD`, the stamp before a commit against after), never a literal hash.

namespace fs = std::filesystem;

std::string shell(const std::string& command) {
    std::string out;
    std::FILE* pipe = ::popen((command + " 2>/dev/null").c_str(), "r");
    if (pipe == nullptr) {
        return out;
    }
    std::array<char, 256> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        out += buffer.data();
    }
    ::pclose(pipe);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
        out.pop_back();
    }
    return out;
}

TEST(Stamp, NamesTheCommitTheTreeIsAt) {
    const std::string head = shell("git -C '" PROTEKT_SOURCE_DIR "' rev-parse HEAD");
    if (head.size() != 40) {
        GTEST_SKIP() << "not a git checkout";
    }
    EXPECT_EQ(std::string(protekt::commit_full()), head);
    EXPECT_EQ(std::string(protekt::commit()), head.substr(0, 7));
    EXPECT_GE(protekt::modified_files(), 0);
    // And the line `--version` prints carries it, after the number.
    EXPECT_EQ(protekt::version_line(),
              "PROTEKT " + std::string(protekt::version()) + " -- " + protekt::build_stamp());
    EXPECT_NE(protekt::version_line().find(std::string(protekt::commit())), std::string::npos);
}

TEST(Stamp, WordingIsChosenNotOffered) {
    EXPECT_EQ(protekt::format_stamp("a1b2c3d", 0), "a1b2c3d, clean");
    EXPECT_EQ(protekt::format_stamp("a1b2c3d", 1), "a1b2c3d, 1 file modified");
    EXPECT_EQ(protekt::format_stamp("a1b2c3d", 3), "a1b2c3d, 3 files modified");
    EXPECT_EQ(protekt::format_stamp("unknown", 0), "unknown commit");
    EXPECT_EQ(protekt::format_stamp("a1b2c3d", -1), "a1b2c3d");
}

TEST(Stamp, TheScreenFormUsesOnlyWhatTheHudFontCanDraw) {
    // The HUD font has capitals, digits, space and '-'. A comma or lower-case letter would draw
    // as a gap, and a stamp with holes in it is not one anybody can read back.
    const std::string text = protekt::screen_stamp();
    ASSERT_FALSE(text.empty());
    for (const char c : text) {
        EXPECT_TRUE((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-')
            << "'" << c << "' in " << text;
    }
}

/// A scratch repo, driven through the real script: the stamp must move when the commit moves with
/// NO reconfigure in between (the script is what a build reruns), count modified tracked files,
/// and ignore untracked ones.
TEST(Stamp, TheScriptFollowsTheCommitAndCountsOnlyTrackedEdits) {
    if (shell("git --version").empty()) {
        GTEST_SKIP() << "no git";
    }
    const fs::path dir = fs::path(::testing::TempDir()) / "protekt-stamp-script";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string repo = (dir / "repo").string();
    const std::string out = (dir / "gen" / "build_stamp.hpp").string();
    const auto git = [&](const std::string& args) {
        return shell("git -C '" + repo + "' -c user.name=t -c user.email=t@t " + args);
    };
    const auto stamp = [&]() {
        EXPECT_EQ(std::system(("cmake -DSOURCE_DIR='" + repo + "' -DOUT='" + out
                               + "' -P '" PROTEKT_STAMP_SCRIPT "' >/dev/null 2>&1")
                                  .c_str()),
                  0);
        std::ifstream in(out);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    fs::create_directories(repo);
    git("init -q");
    std::ofstream(repo + "/a.txt") << "one\n";
    std::ofstream(repo + "/b.txt") << "one\n";
    git("add a.txt b.txt");
    git("commit -q -m first");
    const std::string first_head = git("rev-parse HEAD");
    const std::string first = stamp();
    EXPECT_NE(first.find("COMMIT_FULL = \"" + first_head + "\""), std::string::npos) << first;
    EXPECT_NE(first.find("MODIFIED_FILES = 0;"), std::string::npos) << first;

    // Untracked files never count: the working tree always has some.
    std::ofstream(repo + "/untracked.txt") << "x\n";
    EXPECT_EQ(stamp(), first);

    // A tracked edit does, one per file.
    std::ofstream(repo + "/a.txt") << "two\n";
    EXPECT_NE(stamp().find("MODIFIED_FILES = 1;"), std::string::npos);
    std::ofstream(repo + "/b.txt") << "two\n";
    EXPECT_NE(stamp().find("MODIFIED_FILES = 2;"), std::string::npos);

    // A commit moves it, and no configure happened in between.
    git("commit -q -a -m second");
    const std::string second_head = git("rev-parse HEAD");
    ASSERT_NE(second_head, first_head);
    const std::string second = stamp();
    EXPECT_NE(second.find("COMMIT_FULL = \"" + second_head + "\""), std::string::npos) << second;
    EXPECT_NE(second.find("MODIFIED_FILES = 0;"), std::string::npos) << second;
    EXPECT_NE(second, first);

    // And it is not a git checkout at all: the stamp says so rather than guessing.
    const std::string bare = (dir / "tarball").string();
    fs::create_directories(bare);
    // The temp dir can sit INSIDE the live checkout (the sharded ctest run points TMPDIR at
    // build/test-tmp/), and git would walk up out of `tarball` into it. The ceiling stops the walk.
    EXPECT_EQ(
        std::system(("GIT_CEILING_DIRECTORIES='" + dir.string() + "' cmake -DSOURCE_DIR='" + bare
                     + "' -DOUT='" + out + "' -P '" PROTEKT_STAMP_SCRIPT "' >/dev/null 2>&1")
                        .c_str()),
        0);
    std::ifstream in(out);
    std::ostringstream text;
    text << in.rdbuf();
    EXPECT_NE(text.str().find("MODIFIED_FILES = -1;"), std::string::npos) << text.str();
    fs::remove_all(dir);
}

} // namespace
