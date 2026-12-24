// G146: THE CAP SAYS SO IN PLAY. A build the unit cap (G132) refuses tells the PLAYER, on the line
// he reads while playing, with the number and the way out; a build that was accepted and then
// stopped at the cap says it once per crossing. The enemy's goes to the situation report only.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/game/cap_notice.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::game {
namespace {

using sim::Side;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr const char* kSaid
    = "side at its unit cap (100): nothing more can be built until a unit is recycled or lost";

struct Spot {
    int x{};
    int y{};
};

/// The north-west tile of a 40 x 24 block of open ground.
Spot open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int i = 0; i < 40 * 24 && clear; ++i) {
                clear = sim::tile_passable(kSeed, bx + (i % 40), by + (i / 40));
            }
            if (clear) {
                return Spot{bx, by};
            }
        }
    }
    return Spot{-1, -1};
}

struct Rig {
    sim::Sim sim;
    SceneOptions options;
    sim::UnitId driven;
    sim::UnitId maker;
    Interaction player;
    RowState row{};
};

/// Selects the rig's maker by the keys he has: `2` for the factory, its function key for a
/// constructor.
void select_maker(Rig& rig) {
    const auto send = [&rig](std::int32_t scancode) {
        input::InputFrame frame{};
        frame.keys.push_back(input::KeyEvent{scancode, true, false});
        rig.player.handle(frame, rig.sim, rig.options);
    };
    rig.row.update(rig.sim, Side::Player, 0);
    rig.options.row = &rig.row;
    send(input::kKeyTab);
    send(input::kKey1 + 1);
    for (int slot = 0; slot < 10; ++slot) {
        const auto held = rig.player.selection().units();
        if (held.size() == 1 && held.front() == rig.maker) {
            return;
        }
        send(input::kKeyF1 + slot);
    }
    FAIL() << "the maker cannot be selected";
}

/// A driven tank, a `maker` and scavengers up to `player` units that COUNT for him (G147: a
/// factory does not, a constructor does), `enemy` scavengers for the other side, and `ore` in his
/// bank.
Rig make_rig(UnitKind maker, int player, int enemy = 0, std::uint16_t ore = 400) {
    const Spot block = open_block();
    EXPECT_GE(block.x, 0);
    sim::Scenario scenario{kSeed, {}};
    scenario.spawns.push_back({UnitKind::Tank, Side::Player, block.x + 1, block.y + 22});
    scenario.spawns.push_back({maker, Side::Player, block.x + 4, block.y + 4});
    const int own = player - (maker == UnitKind::Factory ? 1 : 2);
    for (int i = 0; i < own + enemy; ++i) {
        scenario.spawns.push_back({UnitKind::Scavenger, i < own ? Side::Player : Side::Enemy,
                                   block.x + 14 + ((i % 25)), block.y + 1 + ((i / 25) * 2)});
    }
    scenario.store_capacity = 400;
    scenario.start_ore = ore;
    sim::Sim sim = sim::Sim::create(scenario);
    const sim::UnitId driven = sim.units().at(0).id;
    const sim::UnitId made_by = sim.units().at(1).id;
    Rig rig{std::move(sim), SceneOptions{}, driven, made_by, Interaction{driven}};
    rig.options.seed = kSeed;
    rig.options.extent = Extent{1280, 720};
    return rig;
}

input::InputFrame key(std::int32_t scancode, bool shift = false, bool pressed = true) {
    input::InputFrame frame{};
    input::KeyEvent event{scancode, pressed, false};
    event.shift = shift;
    frame.keys.push_back(event);
    return frame;
}

/// One frame as the app runs it: the key, the orders, one step. Returns the line he reads.
std::string press(Rig& rig, const input::InputFrame& frame) {
    rig.player.handle(frame, rig.sim, rig.options);
    std::string said{rig.player.message()};
    for (const sim::Order& order : rig.player.take_orders()) {
        rig.sim.enqueue(order);
    }
    rig.sim.step();
    return said;
}

std::size_t times(const std::string& text, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + 1)) {
        ++n;
    }
    return n;
}

// -------------------------------------------------------------------- the press that is refused

TEST(CapNotice, ABuildPressedAtTheCapSaysSoOncePerPressWithTheNumber) {
    for (const std::uint16_t ore : {std::uint16_t{400}, std::uint16_t{0}}) {
        SCOPED_TRACE(ore); // a short bank is not why: more scrap would not help
        Rig rig = make_rig(UnitKind::Factory, 100, 0, ore);
        select_maker(rig);
        ASSERT_EQ(sim::side_unit_count(rig.sim.units(), Side::Player), 100);
        EXPECT_EQ(press(rig, key(input::kKey1)), kSaid);
        EXPECT_EQ(rig.sim.find(rig.maker)->queue.count, 0U) << "still refused, as G132 made it";
        EXPECT_EQ(rig.sim.ore(Side::Player), ore);
        EXPECT_EQ(press(rig, input::InputFrame{}), "") << "said on the press, not every frame";
        EXPECT_EQ(press(rig, key(input::kKey1)), kSaid) << "a second attempt is answered too";
    }
}

TEST(CapNotice, ABuildUnderTheCapSaysNothing) {
    Rig rig = make_rig(UnitKind::Factory, 99, 100); // the ENEMY is full, he is not
    select_maker(rig);
    ASSERT_EQ(sim::side_unit_count(rig.sim.units(), Side::Enemy), 100);
    EXPECT_EQ(press(rig, key(input::kKey1)), "");
    EXPECT_EQ(rig.sim.find(rig.maker)->queue.count, 1U);
}

TEST(CapNotice, ABusyProducerAtTheCapNamesTheCapAndNotTheBatch) {
    // His own battle: the queue is waiting on the cap, and he presses build again.
    Rig rig = make_rig(UnitKind::Factory, 99);
    select_maker(rig);
    press(rig, key(input::kKey1, true));
    press(rig, key(input::kKey1, true));
    press(rig, key(input::kKeyLShift, false, false));
    ASSERT_EQ(rig.sim.find(rig.maker)->queue.count, 2U);
    for (int i = 0;
         i < 3000 && !sim::at_unit_cap(sim::side_unit_count(rig.sim.units(), Side::Player)); ++i) {
        rig.sim.step();
    }
    ASSERT_EQ(rig.sim.find(rig.maker)->queue.count, 1U);
    select_maker(rig);
    EXPECT_EQ(press(rig, key(input::kKey1)), kSaid);
}

TEST(CapNotice, AShiftedBatchLetGoAtTheCapSaysSo) {
    // Pressed under the cap, let go after the side filled up: the sim drops it, so say why.
    Rig rig = make_rig(UnitKind::Factory, 99);
    select_maker(rig);
    EXPECT_EQ(press(rig, key(input::kKey1, true)), "");
    const Rig full = make_rig(UnitKind::Factory, 100); // the same ids, one unit more
    ASSERT_EQ(full.maker, rig.maker);
    rig.player.handle(key(input::kKeyLShift, false, false), full.sim, rig.options);
    EXPECT_EQ(std::string{rig.player.message()}, kSaid);
}

TEST(CapNotice, ABuildingAtTheCapIsRefusedInTheSameWords) {
    Rig full = make_rig(UnitKind::Constructor, 100);
    select_maker(full);
    press(full, key(input::kKey1 + 2)); // the CONSTRUCT panel
    EXPECT_EQ(press(full, key(input::kKey1)), kSaid);
    EXPECT_FALSE(full.player.placing().has_value());
    Rig room = make_rig(UnitKind::Constructor, 99);
    select_maker(room);
    press(room, key(input::kKey1 + 2));
    EXPECT_NE(press(room, key(input::kKey1)), kSaid);
    ASSERT_TRUE(room.player.placing().has_value());
    // Armed under the cap, placed at it: SPACE is answered with the cap, never with "Building."
    const Spot block = open_block();
    room.options.camera
        = Camera{(static_cast<float>(block.x) + 6.0F) * kMetresPerTile, 60.0F,
                 (static_cast<float>(block.y) + 14.0F) * kMetresPerTile, 0.0F, -1.2F};
    room.options.aim = Aim{640.0F, 360.0F};
    room.player.handle(key(input::kKeySpace), full.sim, room.options);
    EXPECT_EQ(std::string{room.player.message()}, kSaid);
    EXPECT_TRUE(room.player.take_orders().empty());
}

// ---------------------------------------------------------- the build that was accepted, and stops

TEST(CapNotice, AQueueThatStopsAtTheCapSaysSoOncePerCrossing) {
    Rig rig = make_rig(UnitKind::Factory, 99);
    for (int i = 0; i < 3; ++i) {
        rig.sim.enqueue(sim::Order{rig.maker, sim::orders::Build{UnitKind::Scavenger, 1}});
    }
    UnitCapNotice notice;
    int said = 0;
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            rig.sim.step();
            const bool told = notice.update(rig.sim);
            EXPECT_TRUE(!told || side_full(rig.sim, Side::Player)) << "said under the cap";
            said += told ? 1 : 0;
        }
    };
    run(1500);
    ASSERT_EQ(rig.sim.find(rig.maker)->queue.count, 2U) << "one made, two waiting";
    EXPECT_EQ(said, 1) << "once, not once a tick";
}

TEST(CapNotice, ItReArmsWhenTheSideIsBelowTheCapAgain) {
    Rig full = make_rig(UnitKind::Factory, 99);
    for (int i = 0; i < 2; ++i) {
        full.sim.enqueue(sim::Order{full.maker, sim::orders::Build{UnitKind::Scavenger, 1}});
    }
    for (int i = 0; i < 1500; ++i) {
        full.sim.step();
    }
    const Rig room = make_rig(UnitKind::Factory, 99);
    UnitCapNotice notice;
    EXPECT_FALSE(notice.update(room.sim));
    EXPECT_TRUE(notice.update(full.sim));
    EXPECT_FALSE(notice.update(full.sim));
    EXPECT_FALSE(notice.update(room.sim));
    EXPECT_TRUE(notice.update(full.sim)) << "a second crossing is said again";
}

TEST(CapNotice, AFullSideWithNothingQueuedAndAFullEnemyAreSilent) {
    const Rig idle = make_rig(UnitKind::Factory, 100);
    UnitCapNotice notice;
    EXPECT_FALSE(notice.update(idle.sim)) << "nothing was asked for, so nothing was refused";
    const Rig theirs = make_rig(UnitKind::Factory, 50, 100);
    EXPECT_FALSE(notice.update(theirs.sim));
}

// ------------------------------------------------------------------------- the enemy's own attempt

/// A factory (which does not count) and `units` scavengers (which do).
sim::Observation enemy_view(int units) {
    sim::Observation seen;
    for (int i = 0; i <= units; ++i) {
        sim::UnitView v;
        v.id = sim::UnitId{static_cast<std::uint32_t>(i + 1)};
        v.kind = i == 0 ? UnitKind::Factory : UnitKind::Scavenger;
        v.side = Side::Enemy;
        v.x = 10 + (i % 20);
        v.y = 10 + (i / 20);
        v.hp = 100;
        seen.own.push_back(v);
    }
    seen.capacity = 80;
    return seen;
}

TEST(CapNotice, TheEnemysAttemptGoesToTheReportAndTheTraceLineIsUnchanged) {
    std::ostringstream trace;
    ai::ScriptedCommander commander;
    commander.set_trace(&trace);
    sim::Script script;
    script.economy.build = {UnitKind::Tank};
    commander.set_script(script, enemy_view(99));
    std::vector<sim::Order> orders;
    const sim::Observation full = enemy_view(100);
    commander.think(full, orders);
    EXPECT_TRUE(orders.empty());
    EXPECT_EQ(times(trace.str(), "economy build  side at its unit cap (100); not building\n"), 1U)
        << trace.str();
    EXPECT_EQ(
        times(app::situation_report(full, commander, 128, 128), std::string("\n# ") + kSaid + "\n"),
        1U);
    EXPECT_EQ(times(app::situation_report(enemy_view(99), commander, 128, 128), kSaid), 0U);
    // The player's line: a battle where only the enemy is full says nothing to him.
    Rig rig = make_rig(UnitKind::Factory, 50, 100);
    EXPECT_EQ(press(rig, input::InputFrame{}), "");
}

// ---------------------------------------------------------------------- the whole game, headless

/// Plays a side of `units` -- a tank, scouts, scavengers, and a deployed recycler that does not
/// count -- through the real loop, brings
/// the recycler up (`1`), presses its first build row, and returns what the game said.
std::string play(int units) {
    const std::filesystem::path path = std::filesystem::temp_directory_path()
                                       / ("protekt-g146-" + std::to_string(units) + ".toml");
    {
        std::ofstream file(path);
        file << "[human]\nbank = 40\n\n";
        const auto group = [&file](const char* kind, int n, int dx, int dy) {
            file << "[[group]]\nkind = \"" << kind << "\"\ncount = " << n << "\ndx = " << dx
                 << "\ndy = " << dy << "\n\n";
        };
        group("tank", 1, 8, 2);
        group("deployed_recycler", 1, 0, 0);
        group("scout", 60, 12, 6);
        group("scavenger", units - 61, 12, -8);
    }
    std::ostringstream out;
    std::ostringstream err;
    const std::string file = path.string();
    const std::vector<std::string_view> args{
        "--headless", "--seed", "42",      "--scenario", file, "--frames", "5", "--width", "64",
        "--height",   "48",     "--digit", "2",          "1",  "--digit",  "3", "1"};
    EXPECT_EQ(app::run_game_cli(args, out, err), 0) << err.str();
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    return out.str();
}

TEST(CapNotice, TheRunningGameSaysItAtTheCapAndNotUnderIt) {
#if defined(__SANITIZE_THREAD__)
    GTEST_SKIP() << "the Vulkan driver (lavapipe) races inside itself";
#endif
    const std::string at_cap = play(100);
    EXPECT_EQ(times(at_cap, kSaid), 1U) << at_cap;
    const std::string under = play(99);
    EXPECT_EQ(times(under, kSaid), 0U) << under;
}

} // namespace
} // namespace protekt::game
