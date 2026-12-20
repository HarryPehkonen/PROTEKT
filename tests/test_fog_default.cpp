// G116: FOG IS ON BY DEFAULT. The knowledge model (`sight.hpp`) runs unless a battle turns it off:
// the scenario's `[fog] enabled = false` or `--no-fog`. `--fog` still forces it on. The editor has
// no battle and no knowledge, whatever the default. The mode a battle played under is written in
// its dump (`fog 1` / `fog 0`), so a replay knows.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/dump.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/map_edit.hpp"
#include "protekt/app/map_editor.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using protekt::app::Dump;

const std::string kGroups = "[[group]]\nkind = \"tank\"\ncount = 1\ndx = 0\ndy = 0\n";

fs::path fresh_dir() {
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir
        = fs::temp_directory_path()
          / ("protekt-g116-" + std::to_string(stamp) + "-" + std::to_string(++counter));
    fs::create_directories(dir);
    return dir;
}

/// Plays a few frames headless with `extra` flags (and `scenario_text` as `--scenario`, when not
/// empty), presses P, and returns the dump it wrote.
struct Played {
    int code{};
    std::string err;
    std::string dump_text;
};

Played play(const std::string& scenario_text, std::vector<std::string> extra) {
    const fs::path dir = fresh_dir();
    std::vector<std::string> words{"--headless", "--no-sound", "--frames",  "5",     "--width",
                                   "32",         "--height",   "24",        "--key", "3",
                                   "p",          "--dump-dir", dir.string()};
    if (!scenario_text.empty()) {
        const fs::path file = dir / "battle.toml";
        std::ofstream(file) << scenario_text;
        words.emplace_back("--scenario");
        words.push_back(file.string());
    }
    for (std::string& word : extra) {
        words.push_back(std::move(word));
    }
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Played result;
    result.code = protekt::app::run_game_cli(args, out, err);
    result.err = err.str();
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() == ".txt"
            || entry.path().filename().string().starts_with("dump")) {
            std::ifstream in(entry.path(), std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            if (text.str().starts_with(std::string(protekt::app::kDumpHeader))) {
                result.dump_text = text.str();
            }
        }
    }
    return result;
}

/// The `fog` header line of a dump: "1", "0", or "-" when it has none.
std::string fog_line(const std::string& dump) {
    const std::size_t at = dump.find("\nfog ");
    if (at == std::string::npos) {
        return "-";
    }
    return dump.substr(at + 5, dump.find('\n', at + 1) - at - 5);
}

// ------------------------------------------------------------------------------ the scenario

TEST(FogDefault, NoTableMeansTheKnowledgeModelIsOn) {
    EXPECT_TRUE(protekt::sim::default_data().sight);
    EXPECT_TRUE(protekt::app::load_scenario_data(kGroups).data.sight);
    EXPECT_TRUE(protekt::sim::skirmish(1).sight);
}

TEST(FogDefault, ATableThatSaysFalseTurnsItOffForThatBattle) {
    const auto parsed = protekt::app::load_scenario_data(kGroups + "[fog]\nenabled = false\n");
    ASSERT_TRUE(parsed.ok) << parsed.error;
    EXPECT_FALSE(parsed.data.sight);
    EXPECT_FALSE(protekt::sim::skirmish(1, parsed.data).sight);
    EXPECT_TRUE(protekt::app::load_scenario_data(kGroups + "[fog]\nenabled = true\n").data.sight);
}

// ------------------------------------------------------------------------------- the two flags

TEST(FogDefault, NoFlagNoTableTheBattleIsPlayedFogged) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Played p = play("", {});
    ASSERT_EQ(p.code, 0) << p.err;
    EXPECT_EQ(fog_line(p.dump_text), "1") << p.dump_text.substr(0, 300);
}

TEST(FogDefault, NoFogTurnsItOffFromTheCommandLine) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Played p = play("", {"--no-fog"});
    ASSERT_EQ(p.code, 0) << p.err;
    EXPECT_EQ(fog_line(p.dump_text), "0");
    // ... and it beats a scenario that asked for the model.
    const Played q = play(kGroups + "[fog]\nenabled = true\n", {"--no-fog"});
    ASSERT_EQ(q.code, 0) << q.err;
    EXPECT_EQ(fog_line(q.dump_text), "0");
}

TEST(FogDefault, FogStillForcesItOnOverAScenarioThatSaidFalse) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Played p = play(kGroups + "[fog]\nenabled = false\n", {"--fog"});
    ASSERT_EQ(p.code, 0) << p.err;
    EXPECT_EQ(fog_line(p.dump_text), "1");
}

TEST(FogDefault, TheScenarioFalseAloneTurnsTheBattleOff) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Played p = play(kGroups + "[fog]\nenabled = false\n", {});
    ASSERT_EQ(p.code, 0) << p.err;
    EXPECT_EQ(fog_line(p.dump_text), "0");
}

TEST(FogDefault, BothFlagsAtOnceIsRefusedByName) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Played p = play("", {"--fog", "--no-fog"});
    EXPECT_EQ(p.code, 2);
    EXPECT_NE(p.err.find("--fog"), std::string::npos) << p.err;
    EXPECT_NE(p.err.find("--no-fog"), std::string::npos) << p.err;
}

// ------------------------------------------------------------------------- the dump says which

TEST(FogDefault, ADumpReadsBackTheModeItPlayedUnder) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    for (const bool off : {false, true}) {
        const Played p
            = play("", off ? std::vector<std::string>{"--no-fog"} : std::vector<std::string>{});
        ASSERT_EQ(p.code, 0) << p.err;
        std::string error;
        const std::optional<Dump> parsed = protekt::app::parse_dump(p.dump_text, &error);
        if (!parsed.has_value()) {
            ADD_FAILURE() << error;
            return;
        }
        const Dump& dump = *parsed;
        ASSERT_TRUE(dump.fog.has_value());
        EXPECT_EQ(dump.fog.value_or(!off), !off);
        const protekt::app::DumpReplay replay = protekt::app::replay_dump(dump);
        ASSERT_TRUE(replay.ok) << replay.error;
        EXPECT_EQ(replay.hash, dump.hash);
    }
}

// ----------------------------------------------------------------------------------- the editor

TEST(FogDefault, TheEditorHasNoKnowledgeModelWhateverTheDefaultIs) {
    const fs::path map = fs::path(PROTEKT_SOURCE_DIR) / "assets" / "maps" / "proving_ground.map";
    std::string text;
    ASSERT_TRUE(protekt::app::read_file(map, text));
    const fs::path dir = fresh_dir();
    const fs::path copy = dir / "ed.map";
    std::ofstream(copy) << text;
    protekt::app::MapEditor editor{protekt::app::parse_map(text), copy, 0};
    EXPECT_FALSE(editor.world().sight_enabled());
}

} // namespace
