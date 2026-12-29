// G187: A TURRET HAS NO STANCE -- IT STANDS AND SHOOTS (Harri: "if I leave the recycler to build a
// batch of turrets, and our base is attacked, the turrets start to seek out enemy vehicles";
// "turrets don't have a "stance" in the menu, but default to "stand" when built").
//
// The sim tests stand on LEVEL GROUND and the prey is a SCAVENGER (unarmed), so nothing rolls and
// every shot is the unit's under test. The trace is read from the game's own `--script-trace`.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/game.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::sim {
namespace {

constexpr std::uint64_t kSeed = 42;
constexpr int kRow = 128;
constexpr int kSighted = 30; ///< tiles: on a turret's and a tank's radar, past both guns

[[nodiscard]] Spawn at(UnitKind kind, Side side, int x, Posture posture, int y = kRow) {
    Spawn spawn{kind, side, x, y};
    spawn.posture = posture;
    return spawn;
}

[[nodiscard]] Sim build(std::vector<Spawn> spawns) {
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = std::move(spawns);
    return Sim::create(scenario);
}

[[nodiscard]] const Unit& unit_at(const Sim& sim, std::size_t index) {
    return sim.units().at(index);
}

[[nodiscard]] int tiles_east(const Unit& unit, Fixed from) {
    return (unit.x.raw - from.raw) / Fixed::kOne;
}

[[nodiscard]] bool fired(const Sim& sim, UnitId who) {
    return std::any_of(sim.shots().begin(), sim.shots().end(),
                       [who](const Sim::Shot& shot) { return shot.shooter == who; });
}

// ---- 1. HIS REPORT -----------------------------------------------------------------------------

TEST(TurretStands, ASpawnedOneStaysPutOnASeekSideWhileTheTankBesideItHunts) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Turret, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Tank, Side::Player, 60, Posture::Seek, kRow + 6),
                     at(UnitKind::Scavenger, Side::Enemy, 60 + kSighted, Posture::Stand)});
    EXPECT_EQ(unit_at(sim, 0).posture, Posture::Stand);
    EXPECT_EQ(unit_at(sim, 1).posture, Posture::Seek);
    const Fixed x0 = unit_at(sim, 0).x;
    const Fixed y0 = unit_at(sim, 0).y;
    int hunted = 0; // `seek` comes home again: how far it went, not where it ended
    for (int t = 0; t < 600; ++t) {
        sim.step();
        hunted = std::max(hunted, tiles_east(unit_at(sim, 1), x0));
        ASSERT_EQ(unit_at(sim, 0).x.raw, x0.raw) << "the turret drove off, tick " << t;
        ASSERT_EQ(unit_at(sim, 0).y.raw, y0.raw) << "the turret drove off, tick " << t;
    }
    EXPECT_GT(hunted, 5) << "the tank is on `seek`: it hunts";
}

TEST(TurretStands, ABatchOffTheRecyclerStaysInTheYardWhenAnEnemyIsSeen) {
    const world::ScopedGround level(testing::level_ground());
    Scenario scenario{};
    scenario.seed = kSeed;
    scenario.spawns = {Spawn{UnitKind::DeployedRecycler, Side::Player, 60, kRow}};
    scenario.postures = {Posture::Seek, std::nullopt};
    scenario.start_ore = 9000;
    scenario.store_capacity = 9000;
    // In sight of the yard from the start, and nobody's gun reaches it.
    scenario.spawns.push_back(at(UnitKind::Scavenger, Side::Enemy, 60 + 36, Posture::Stand));
    Sim sim = Sim::create(scenario);
    for (int i = 0; i < 3; ++i) {
        sim.enqueue(Order{unit_at(sim, 0).id, orders::Build{UnitKind::Turret, 7}});
    }
    int furthest = 0; // watched all the way: `seek` goes home when it is done
    for (int t = 0; t < 6000; ++t) {
        sim.step();
        for (const Unit& unit : sim.units()) {
            if (unit.kind == UnitKind::Turret) {
                furthest = std::max(furthest, std::abs(tiles_east(unit, unit_at(sim, 0).x)));
            }
        }
    }
    EXPECT_LT(furthest, 8) << "one left the yard";
    int turrets = 0;
    for (const Unit& unit : sim.units()) {
        if (unit.kind != UnitKind::Turret) {
            continue;
        }
        ++turrets;
        EXPECT_EQ(unit.posture, Posture::Stand);
    }
    EXPECT_EQ(turrets, 3) << "the rig: the batch must be built";
}

TEST(TurretStands, ItStillFiresAtWhatComesIntoItsReach) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Turret, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Scavenger, Side::Enemy, 60 + kSighted, Posture::Stand)});
    const UnitId turret = unit_at(sim, 0).id;
    const Fixed x0 = unit_at(sim, 0).x;
    for (int t = 0; t < 120; ++t) {
        sim.step();
        ASSERT_FALSE(fired(sim, turret)) << "the rig: out of reach to begin with";
    }
    // The enemy drives in on it.
    sim.enqueue(
        Order{unit_at(sim, 1).id, orders::MoveTo{Fixed::from_int(66), Fixed::from_int(kRow)}});
    bool shot = false;
    for (int t = 0; t < 1200 && !shot; ++t) {
        sim.step();
        shot = fired(sim, turret);
    }
    EXPECT_TRUE(shot);
    EXPECT_EQ(unit_at(sim, 0).x.raw, x0.raw) << "it shoots from where it stands";
}

// ---- 2. WHOEVER ASKS ---------------------------------------------------------------------------

TEST(TurretStands, NoFileNoGroupAndNoOrderGivesItAnotherPosture) {
    for (const UnitKind kind : {UnitKind::Turret, UnitKind::DeployedTurret}) {
        for (const PostureRow& row : kPostures) {
            Unit unit{};
            unit.kind = kind;
            take_posture(unit, row.posture, true);
            EXPECT_EQ(unit.posture, Posture::Stand) << to_string(kind) << ' ' << row.name;
            EXPECT_EQ(unit.post, PostKind::None) << to_string(kind) << ' ' << row.name;
        }
    }
    // An old save's command log may still carry the menu's order: it is taken and does nothing.
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Turret, Side::Player, 60, Posture::Stand),
                     at(UnitKind::Scavenger, Side::Enemy, 60 + kSighted, Posture::Stand)});
    const Fixed x0 = unit_at(sim, 0).x;
    sim.enqueue(Order{unit_at(sim, 0).id, orders::SetPosture{Posture::Hunt}});
    for (int t = 0; t < 300; ++t) {
        sim.step();
    }
    EXPECT_EQ(unit_at(sim, 0).posture, Posture::Stand);
    EXPECT_EQ(unit_at(sim, 0).x.raw, x0.raw);
}

TEST(TurretStands, AGroupsSeekIsReadAndTheTankOfTheSameWordTakesIt) {
    const app::ScenarioParse parse = app::load_scenario_data(R"([[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
stance = "seek"

[[human.group]]
kind = "turret"
count = 1
dx = 4
dy = 2
stance = "seek"

[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
)");
    ASSERT_TRUE(parse.ok) << parse.error;
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    EXPECT_EQ(unit_at(sim, 0).kind, UnitKind::Tank);
    EXPECT_EQ(unit_at(sim, 0).posture, Posture::Seek);
    EXPECT_EQ(unit_at(sim, 1).kind, UnitKind::Turret);
    EXPECT_EQ(unit_at(sim, 1).posture, Posture::Stand);
}

// ---- 3. AN ORDER STILL MOVES IT ----------------------------------------------------------------

TEST(TurretStands, ADeployedOneToldToMoveComesDownAndGoes) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Turret, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Tank, Side::Enemy, 200, Posture::Stand)});
    const UnitId id = unit_at(sim, 0).id;
    sim.enqueue(Order{id, orders::Deploy{60, kRow}});
    for (int t = 0; t < 900 && sim.find(id)->kind != UnitKind::DeployedTurret; ++t) {
        sim.step();
    }
    ASSERT_EQ(sim.find(id)->kind, UnitKind::DeployedTurret);
    EXPECT_EQ(sim.find(id)->posture, Posture::Stand);
    sim.enqueue(Order{id, orders::MoveTo{Fixed::from_int(70), Fixed::from_int(kRow)}});
    for (int t = 0; t < 2400; ++t) {
        sim.step();
    }
    EXPECT_EQ(sim.find(id)->kind, UnitKind::Turret);
    EXPECT_LE(std::abs(sim.find(id)->x.floor_int() - 70), 2);
}

// ---- 4. NOTHING ELSE MOVED ---------------------------------------------------------------------

TEST(TurretStands, ABattleWithNoTurretInItHashesAsItDidBefore) {
    const world::ScopedGround level(testing::level_ground());
    Sim sim = build({at(UnitKind::Tank, Side::Player, 60, Posture::Seek),
                     at(UnitKind::Scout, Side::Player, 60, Posture::Leash, kRow + 4),
                     at(UnitKind::RocketTank, Side::Enemy, 60 + kSighted, Posture::Hunt),
                     at(UnitKind::Scavenger, Side::Enemy, 58 + kSighted, Posture::Withdraw)});
    for (int t = 0; t < 900; ++t) {
        sim.step();
    }
    // Read off 784bdef, the commit before the rule.
    EXPECT_EQ(sim.state_hash(), 4882789287248725801ULL);
}

// ---- 5. THE MENU -------------------------------------------------------------------------------

TEST(TurretStands, TheMenuOffersItNoStanceRowsAndNoStancePanel) {
    using game::MenuInput;
    using game::MenuRow;
    using game::MenuSubject;
    for (const UnitKind kind : {UnitKind::Turret, UnitKind::DeployedTurret}) {
        EXPECT_FALSE(game::takes_stance(kind)) << to_string(kind);
        for (const PostureRow& row : kPostures) {
            EXPECT_FALSE(game::offers_stance(kind, row.posture)) << to_string(kind) << row.name;
        }
    }
    const auto draws = [](const MenuInput& in, std::string_view verb) {
        const std::vector<MenuRow> rows = game::menu_rows(in);
        return std::any_of(rows.begin(), rows.end(),
                           [verb](const MenuRow& row) { return row.verb == verb; });
    };
    MenuInput in;
    in.subject = MenuSubject::Turret;
    EXPECT_FALSE(draws(in, game::kVerbStance));
    in.stance_panel = true;
    EXPECT_FALSE(draws(in, game::kStanceHeading));
    in.stance_panel = false;
    in.flee_panel = true;
    EXPECT_FALSE(draws(in, game::kFleeOnHeading));
    // A tank's menu keeps its row, and a tank picked out with a turret is counted without it.
    MenuInput tank;
    tank.subject = MenuSubject::Vehicle;
    tank.stance.units = 1;
    EXPECT_TRUE(draws(tank, game::kVerbStance));
    const Sim sim = build({at(UnitKind::Turret, Side::Player, 60, Posture::Stand),
                           at(UnitKind::Tank, Side::Player, 70, Posture::Seek)});
    const std::vector<UnitId> both{unit_at(sim, 0).id, unit_at(sim, 1).id};
    const game::StanceSummary summary = game::stance_summary(sim, both, UnitId{});
    EXPECT_EQ(summary.units, 1);
    EXPECT_FALSE(summary.hidden.at(static_cast<std::size_t>(Posture::Seek)));
}

// ---- 6. THE TRACE ------------------------------------------------------------------------------

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

[[nodiscard]] int count_of(const std::string& text, std::string_view needle) {
    int n = 0;
    for (std::size_t from = text.find(needle); from != std::string::npos;
         from = text.find(needle, from + needle.size())) {
        ++n;
    }
    return n;
}

TEST(TurretStands, TheScriptTraceSaysOnceThatItIgnoresTheWord) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const std::filesystem::path dir
        = std::filesystem::path(::testing::TempDir()) / "protekt_g187_trace";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string plan = (dir / "plan.toml").string();
    const std::string trace = (dir / "trace.txt").string();
    std::ofstream(plan, std::ios::binary) << R"([human]
stance = "seek"

[[human.group]]
kind = "tank"
count = 1
dx = 8
dy = 2

[[human.group]]
kind = "turret"
count = 1
dx = 4
dy = 2

[[human.group]]
kind = "turret"
count = 1
dx = 4
dy = 8
stance = "hunt"

[[alien.group]]
kind = "tank"
count = 1
dx = 8
dy = 2
)";
    const std::vector<std::string_view> args{
        "--headless", "--no-sound", "--width",           "32", "--height", "24",
        "--frames",   "6",          "--ticks-per-frame", "30", "--seed",   "42",
        "--scenario", plan,         "--script-trace",    trace};
    std::ostringstream out;
    std::ostringstream err;
    ASSERT_EQ(app::run_game_cli(args, out, err), 0) << err.str();
    std::ostringstream read;
    read << std::ifstream(trace, std::ios::binary).rdbuf();
    const std::string text = read.str();
    EXPECT_EQ(count_of(text, "stance: turret 2 ignores the side's \"seek\": a turret stands\n"), 1)
        << text;
    EXPECT_EQ(count_of(text, "stance: turret 3 ignores its group's \"hunt\": a turret stands\n"), 1)
        << text;
    EXPECT_EQ(count_of(text, "stance: "), 2) << "and nothing about the tank\n" << text;
    std::filesystem::remove_all(dir);
}

} // namespace
} // namespace protekt::sim
