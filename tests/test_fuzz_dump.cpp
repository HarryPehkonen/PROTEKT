// The dump reader's fuzz entry (G23), driven by the suite as `test_fuzz_entry.cpp` drives the
// replay's: the checked-in corpus on every gate run, every truncation of a real dump, and
// generated hostile bytes. The valid corpus entry is a real dump `protekt-game` wrote (P on frame
// 5 of a seed-42 battle), and it must still REPLAY to its own hash -- a corpus whose valid entry
// went stale would stop testing the accepting path.
// RE-RECORDED, G31 (THE PRESS PRICES THE PLAN, `route_detail::press_cost_of`): the corpus entry's
// hash 13866755492772992119 became 3273017289517403859 -- its command log and input are the
// bytes they were, its header hash and `state` block are the replay's on this tree (the enemy
// columns' routes in the first four ticks differ). The old file is restored exactly, and replays
// to its old hash, with the cost compiled out (a temporary toggle, removed).
// RE-RECORDED, G104 (the scavenger's armour doubles, 100 -> 200 hp; hp is hashed): the entry's hash
// 3273017289517403859 became 17057456386355326035, command log and input untouched. The old file
// is restored exactly by setting `kScavengerHp` back to `kTankHp`.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "protekt/app/dump.hpp"

int protekt_fuzz_dump(const std::uint8_t* data, std::size_t size);

namespace {

const std::filesystem::path kCorpus
    = std::filesystem::path(PROTEKT_SOURCE_DIR) / "fuzz" / "corpus" / "dump";

std::string slurp(const std::filesystem::path& path) {
    std::string text;
    EXPECT_TRUE(protekt::app::read_file(path, text)) << path;
    return text;
}

int feed(const std::string& text) {
    const std::vector<std::uint8_t> bytes(text.begin(), text.end());
    return protekt_fuzz_dump(bytes.data(), bytes.size());
}

TEST(FuzzDump, TheValidCorpusEntryParsesReplaysAndTheInvalidOnesAreRefused) {
    std::string error;
    const protekt::app::Dump dump
        = protekt::app::parse_dump(slurp(kCorpus / "valid_seed_world.dump"), &error)
              .value_or(protekt::app::Dump{});
    ASSERT_TRUE(error.empty()) << error;
    const protekt::app::DumpReplay replay = protekt::app::replay_dump(dump);
    ASSERT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, dump.hash) << "the corpus's valid dump no longer replays: regenerate it";
    for (const char* name :
         {"invalid_header.dump", "invalid_count.dump", "invalid_tick.dump", "invalid_seed.dump",
          "invalid_managed_rule.dump", "invalid_managed_state.dump"}) {
        EXPECT_FALSE(protekt::app::parse_dump(slurp(kCorpus / name), &error).has_value()) << name;
        EXPECT_FALSE(error.empty()) << name;
    }
}

/// G176: the same battle with a manager's blocks beside it, put in by hand: the replay needs
/// neither, and every cut of them is refused or read, never run past.
TEST(FuzzDump, TheManagedCorpusEntryParsesReplaysAndItsTruncationsAreSurvived) {
    const std::string valid = slurp(kCorpus / "valid_managed.dump");
    std::string error;
    const protekt::app::Dump dump
        = protekt::app::parse_dump(valid, &error).value_or(protekt::app::Dump{});
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(dump.script_versions.size(), 1U);
    EXPECT_EQ(dump.script_versions.front().state, "1_wait");
    EXPECT_EQ(dump.managed.states.size(), 2U);
    EXPECT_EQ(protekt::app::replay_dump(dump).hash, dump.hash);
    for (std::size_t n = valid.find("begin script-versions"); n <= valid.size(); ++n) {
        ASSERT_EQ(feed(valid.substr(0, n)), 0) << "truncation at " << n;
    }
}

/// G189: the same battle with a mission's objectives, whose clocks are in its hash.
TEST(FuzzDump, TheObjectivesCorpusEntryParsesReplaysAndItsTruncationsAreSurvived) {
    const std::string valid = slurp(kCorpus / "valid_objectives.dump");
    std::string error;
    const protekt::app::Dump dump
        = protekt::app::parse_dump(valid, &error).value_or(protekt::app::Dump{});
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(dump.objectives.size(), 3U);
    const protekt::app::DumpReplay replay = protekt::app::replay_dump(dump);
    EXPECT_EQ(replay.hash, dump.hash) << replay.error;
    EXPECT_EQ(protekt::app::first_difference(dump.state, replay.state), "");
    for (std::size_t n = valid.find("begin objectives"); n <= valid.find("begin state"); ++n) {
        ASSERT_EQ(feed(valid.substr(0, n)), 0) << "truncation at " << n;
    }
}

TEST(FuzzDump, EveryCorpusFileIsSurvived) {
    std::size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(kCorpus)) {
        EXPECT_EQ(feed(slurp(entry.path())), 0) << entry.path().filename().string();
        ++files;
    }
    EXPECT_GE(files, 5U);
}

TEST(FuzzDump, EveryTruncationOfARealDumpIsSurvived) {
    const std::string valid = slurp(kCorpus / "valid_seed_world.dump");
    ASSERT_FALSE(valid.empty());
    for (std::size_t n = 0; n <= valid.size(); n += 7) {
        ASSERT_EQ(feed(valid.substr(0, n)), 0) << "truncation at " << n;
    }
}

TEST(FuzzDump, FlippedBytesInARealDumpAreSurvived) {
    const std::string valid = slurp(kCorpus / "valid_seed_world.dump");
    std::uint64_t state = 0xD0DDULL;
    const auto next = [&state] {
        state += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    };
    for (int i = 0; i < 400; ++i) {
        std::string text = valid;
        for (int flips = 0; flips < 3; ++flips) {
            text.at(next() % text.size()) = static_cast<char>(next() & 0xFFU);
        }
        ASSERT_EQ(feed(text), 0) << "mutation " << i;
    }
}

} // namespace
