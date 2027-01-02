// G199: THE GUN IS NOT THE HULL'S. The ballistics and the price are the WEAPON's, a hull lists what
// it may carry, and one unit may carry another of them than its kind's own: a battery of two turret
// guns and two rockets. And a battle in which nobody does is the battle it was, hash and dump.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "level_ground.hpp"
#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/info_panel.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace {

using namespace protekt;
using app::load_scenario_data;
using app::ScenarioParse;
using sim::Fixed;
using sim::Order;
using sim::Side;
using sim::Sim;
using sim::Tick;
using sim::Unit;
using sim::UnitId;
using sim::UnitKind;
using sim::WeaponId;

constexpr std::uint64_t kSeed = 42;

std::string group(const std::string& side, const std::string& kind, int count, int dx, int dy,
                  const std::string& extra = {}) {
    return "[[" + side + ".group]]\nkind = \"" + kind + "\"\ncount = " + std::to_string(count)
           + "\ndx = " + std::to_string(dx) + "\ndy = " + std::to_string(dy) + "\n" + extra + "\n";
}

/// Each side needs a group of its own; the factory is the alien's producer.
std::string two_bases() {
    return group("human", "tank", 1, 0, 0) + group("alien", "factory", 1, 0, 0);
}

/// Two turrets with the turret's gun and two with the rocket, as he would write it.
std::string battery() {
    return two_bases() + group("human", "turret", 2, 6, 0)
           + group("human", "turret", 2, 6, 6, "weapon = \"rocket\"\n");
}

::testing::AssertionResult refused(const std::string& text, const std::vector<std::string>& parts) {
    const ScenarioParse parse = load_scenario_data(text);
    if (parse.ok) {
        return ::testing::AssertionFailure() << "it was read, not refused";
    }
    for (const std::string& part : parts) {
        if (parse.error.find(part) == std::string::npos) {
            return ::testing::AssertionFailure()
                   << "'" << parse.error << "' lacks '" << part << "'";
        }
    }
    return ::testing::AssertionSuccess();
}

std::vector<Unit> turrets_of(const Sim& battle, Side side) {
    std::vector<Unit> out;
    for (const Unit& unit : battle.units()) {
        if (unit.alive && unit.side == side && sim::is_turret(unit.kind)) {
            out.push_back(unit);
        }
    }
    return out;
}

/// The alien's minimums, run by its commander over a bank that can pay, until `tick`.
struct Yard {
    Sim battle;
    ai::ScriptedCommander commander;
    void run(Tick ticks) {
        for (Tick t = 0; t < ticks; ++t) {
            std::vector<Order> orders;
            commander.think(sim::observe(battle, Side::Enemy), orders);
            for (const Order& order : orders) {
                battle.enqueue(order);
            }
            battle.step();
        }
    }
};
constexpr std::uint16_t kBank = 300;
Yard yard(const std::string& maintain) {
    const ScenarioParse parse = load_scenario_data(two_bases() + "[script.maintain]\n" + maintain);
    EXPECT_TRUE(parse.ok) << parse.error;
    sim::Scenario scenario = sim::skirmish(kSeed, parse.data);
    scenario.store_capacity = kBank;
    scenario.start_ore_enemy = kBank;
    Yard out{Sim::create(scenario), ai::ScriptedCommander{}};
    out.commander.set_script(parse.data.script, sim::observe(out.battle, Side::Enemy));
    return out;
}

// ------------------------------------------------------------------------------------- the build

TEST(Mounts, MaintainBuildsRocketTurretsWithTheRocketsReachDamageAndPrice) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Yard rig = yard("turret:rocket = 2\n");
    rig.run(4000);
    const std::vector<Unit> made = turrets_of(rig.battle, Side::Enemy);
    ASSERT_EQ(made.size(), 2U) << "two and no more";
    for (const Unit& turret : made) {
        EXPECT_EQ(sim::weapon_of(turret), WeaponId::Rocket);
        EXPECT_EQ(sim::profile(turret).weapon_range.raw, 18 << 16) << "not the turret gun's 16";
        EXPECT_EQ(sim::profile(turret).damage, 24) << "not the turret gun's 12";
        EXPECT_EQ(sim::profile(turret).cooldown_ticks, 75) << "not the turret gun's 20";
        EXPECT_EQ(sim::profile(turret).hp, sim::kTurretHp) << "the hull is the turret's";
    }
    EXPECT_EQ(rig.battle.ore(Side::Enemy), kBank - 2 * 45) << "each costs what a rocket costs";
}

TEST(Mounts, AMinimumCountsTheGunItNames) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Yard rig = yard("turret:rocket = 2\nturret = 2\n");
    rig.run(8000);
    const std::vector<Unit> made = turrets_of(rig.battle, Side::Enemy);
    ASSERT_EQ(made.size(), 4U) << "a rocket turret is not one of the two with guns";
    EXPECT_EQ(std::count_if(made.begin(), made.end(),
                            [](const Unit& u) { return sim::weapon_of(u) == WeaponId::Rocket; }),
              2);
    EXPECT_EQ(rig.battle.ore(Side::Enemy), kBank - 2 * 45 - 2 * 40);
}

TEST(Mounts, ABuildOrderCarriesItsGunThroughTheLogAndTheSimRefusesAnotherHulls) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Sim battle = yard("turret = 1\n").battle;
    UnitId factory{};
    for (const Unit& unit : battle.units()) {
        factory = unit.kind == UnitKind::Factory ? unit.id : factory;
    }
    battle.enqueue(Order{factory, sim::orders::Build{UnitKind::Turret, 0, WeaponId::Mortar}});
    battle.enqueue(
        Order{factory, sim::orders::Build{UnitKind::Turret, 0, static_cast<WeaponId>(200)}});
    EXPECT_TRUE(battle.command_log().empty()) << "no turret carries those";
    battle.enqueue(Order{factory, sim::orders::Build{UnitKind::Turret, 0, WeaponId::Rocket}});
    ASSERT_EQ(battle.command_log().size(), 1U);
    const std::string text = sim::to_text(sim::Replay{kSeed, battle.command_log()});
    const std::optional<sim::Replay> read = sim::parse(text);
    ASSERT_TRUE(read.has_value()) << text;
    EXPECT_EQ(
        std::get<sim::orders::Build>(read.value_or(sim::Replay{}).commands.at(0).order.payload)
            .weapon,
        WeaponId::Rocket);
    // And one with the kind's own gun is spelled as it always was: five fields.
    const std::string plain = sim::to_text(sim::Replay{
        kSeed, {sim::Command{7, Order{factory, sim::orders::Build{UnitKind::Turret, 0}}}}});
    EXPECT_NE(plain.find("\n7 build " + std::to_string(factory.value) + " 65536 0\n"),
              std::string::npos)
        << plain;
    // A cancelled one gives back what it cost.
    battle.step();
    battle.step();
    ASSERT_EQ(battle.ore(Side::Enemy), kBank - 45);
    battle.enqueue(Order{factory, sim::orders::CancelBuild{}});
    battle.step();
    EXPECT_EQ(battle.ore(Side::Enemy), kBank);
}

// ------------------------------------------------------------------------------------- the words

TEST(Mounts, AnIllegalMountIsRefusedByNameWithWhatTheHullCarries) {
    EXPECT_TRUE(
        refused(two_bases() + group("human", "turret", 1, 6, 0, "weapon = \"boulder launcher\"\n"),
                {"line 18", "turret", "boulder launcher", "turretgun", "rocket"}));
    EXPECT_TRUE(refused(two_bases() + group("alien", "tank", 1, 6, 0, "weapon = \"rocket\"\n"),
                        {"line 18", "tank", "'rocket'", "tankgun"}));
    EXPECT_TRUE(refused(two_bases() + group("human", "scavenger", 1, 6, 0, "weapon = \"rocket\"\n"),
                        {"line 18", "scavenger", "'rocket'", "carries no weapon"}));
    EXPECT_TRUE(refused(two_bases() + group("human", "turret", 1, 6, 0, "weapon = rocket\n"),
                        {"line 18", "weapon", "double-quoted"}));
    // Written before its kind, it is still asked of the kind.
    EXPECT_TRUE(refused(two_bases()
                            + "[[human.group]]\nweapon = \"mortar\"\nkind = \"turret\"\ncount = 1\n"
                              "dx = 1\ndy = 1\n",
                        {"line 14", "turret", "'mortar'"}));
    const std::string maintain = two_bases() + "[script.maintain]\n";
    EXPECT_TRUE(refused(maintain + "turret:mortar = 2\n",
                        {"line 14", "turret", "'mortar'", "turretgun", "rocket"}));
    EXPECT_TRUE(refused(maintain + "scavenger:rocket = 2\n", {"scavenger", "carries no weapon"}));
    EXPECT_TRUE(refused(maintain + "turret:rocket = 2\nturret:rocket = 1\n",
                        {"'turret:rocket' is given twice"}));
    EXPECT_TRUE(refused(maintain + "turret = 2\nturret:turretgun = 1\n",
                        {"'turret:turretgun' is given twice"}));
    EXPECT_TRUE(refused(maintain + "turrret:rocket = 2\n", {"unknown kind"}));
}

// --------------------------------------------------------------------------------- the same battle

/// `ticks` of the battle in `text`, both sides scripted, and the dump of its end.
struct Fought {
    std::string dump;
    std::string state;
    std::uint64_t hash{};
    std::vector<Unit> turrets;
};
Fought fight(const std::string& text, Tick ticks) {
    const ScenarioParse parse = load_scenario_data(text);
    EXPECT_TRUE(parse.ok) << parse.error;
    Sim battle = Sim::create(sim::skirmish(kSeed, parse.data));
    ai::ScriptedCommander human;
    ai::ScriptedCommander alien;
    for (Tick t = 0; t < ticks; ++t) {
        std::vector<Order> orders;
        human.think(sim::observe(battle, Side::Player), orders);
        alien.think(sim::observe(battle, Side::Enemy), orders);
        for (const Order& order : orders) {
            battle.enqueue(order);
        }
        battle.step();
    }
    app::DumpContext context;
    context.scenario = app::DumpSource{"battery.toml", text};
    return Fought{app::write_dump(battle, context), app::describe_state(battle),
                  battle.state_hash(), turrets_of(battle, Side::Player)};
}

TEST(Mounts, AGunWrittenOutInFullIsTheSameBattleAndNoDumpNamesAGunNobodyChanged) {
    const std::string plain = two_bases() + group("human", "turret", 2, 6, 0);
    const std::string spelled
        = two_bases() + group("human", "turret", 2, 6, 0, "weapon = \"turretgun\"\n");
    const Fought a = fight(plain, 300);
    const Fought b = fight(spelled, 300);
    EXPECT_EQ(a.hash, b.hash);
    EXPECT_EQ(a.state, b.state);
    EXPECT_EQ(a.state.find(" weapon "), std::string::npos);
    const Fought rockets
        = fight(two_bases() + group("human", "turret", 2, 6, 0, "weapon = \"rocket\"\n"), 1);
    EXPECT_NE(rockets.hash, fight(plain, 1).hash) << "the gun on a unit is the battle's state";
}

TEST(Mounts, AMixedBatterysDumpKeepsWhichIsWhich) {
    const Fought fought = fight(battery(), 300);
    std::string error;
    const std::optional<app::Dump> dump = app::parse_dump(fought.dump, &error);
    ASSERT_TRUE(dump.has_value()) << error;
    std::vector<Unit> back;
    app::ReplayWatch watch;
    watch.finished = [&back](const Sim& again) { back = turrets_of(again, Side::Player); };
    const app::DumpReplay replay
        = app::replay_dump(dump.value_or(app::Dump{}), {}, {}, 0, 0, watch);
    EXPECT_TRUE(replay.ok) << replay.error;
    EXPECT_EQ(replay.hash, fought.hash);
    EXPECT_EQ(replay.state, fought.state);
    ASSERT_EQ(back.size(), 4U);
    for (std::size_t i = 0; i < back.size(); ++i) {
        EXPECT_EQ(back[i].weapon, fought.turrets.at(i).weapon) << i;
        EXPECT_EQ(sim::weapon_of(back[i]), i < 2 ? WeaponId::TurretGun : WeaponId::Rocket) << i;
    }
    EXPECT_NE(fought.state.find(" weapon rocket"), std::string::npos);
}

// ------------------------------------------------------------------------------------- the fight

/// A turret of `weapon` at (100, 100), up or on its wheels, and an unarmed Constructor
/// that stands its ground `tiles` east of it.
Sim duel(UnitKind kind, WeaponId weapon, int tiles) {
    sim::Scenario scenario;
    scenario.seed = kSeed;
    sim::Spawn gun{kind, Side::Player, 100, 100};
    gun.weapon = weapon;
    scenario.spawns = {gun, sim::Spawn{UnitKind::Constructor, Side::Enemy, 100 + tiles, 100}};
    scenario.spawns.at(1).posture = sim::Posture::Stand;
    scenario.spawns.at(1).flee_on = 0;
    return Sim::create(scenario);
}

/// The shots unit 1 fires in `ticks`.
std::vector<Sim::Shot> shots_in(Sim& battle, Tick ticks) {
    std::vector<Sim::Shot> out;
    for (Tick t = 0; t < ticks; ++t) {
        battle.step();
        for (const Sim::Shot& shot : battle.shots()) {
            if (shot.shooter == UnitId{1}) {
                out.push_back(shot);
            }
        }
    }
    return out;
}

TEST(Mounts, TheRocketReachesEighteenTilesAndTheGunSixteen) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Sim gun_far = duel(UnitKind::Turret, WeaponId::None, 17);
    EXPECT_TRUE(shots_in(gun_far, 90).empty()) << "17 tiles is past the turret's gun";
    Sim gun_near = duel(UnitKind::Turret, WeaponId::None, 15);
    EXPECT_FALSE(shots_in(gun_near, 90).empty());

    Sim rocket = duel(UnitKind::Turret, WeaponId::Rocket, 17);
    std::vector<Sim::Shot> fired;
    std::uint16_t damage = 0;
    std::int32_t travel = 0;
    std::int32_t speed = 0;
    for (Tick t = 0; t < 76 && fired.empty(); ++t) {
        fired = shots_in(rocket, 1);
        if (!fired.empty()) {
            ASSERT_EQ(rocket.projectiles().size(), 1U);
            damage = rocket.projectiles().at(0).damage;
            travel = rocket.projectiles().at(0).max_travel.raw;
            speed = rocket.projectiles().at(0).vx.raw;
        }
    }
    ASSERT_EQ(fired.size(), 1U);
    EXPECT_EQ(fired.at(0).weapon, WeaponId::Rocket) << "the shot says which gun it was";
    EXPECT_EQ(damage, 24);
    EXPECT_EQ(travel, 20 << 16) << "not the turret gun's 16: it would fizzle short";
    EXPECT_EQ(speed, sim::kProjectileSpeedRaw * 3 / 4);
    EXPECT_EQ(rocket.find(UnitId{1})->cooldown, 75);
    const std::uint16_t before = rocket.find(UnitId{2})->hp;
    (void)shots_in(rocket, 60);
    EXPECT_EQ(rocket.find(UnitId{2})->hp, before - 24) << "and it gets there";
}

// HIS ACCEPTANCE: the battery as he would write it, against tanks that come for the base. Every
// shot is measured as it leaves: the rockets open fire past the guns' reach and the guns never do.
TEST(Mounts, AMixedBatteryFightsAsWritten) {
    const world::ScopedGround level(protekt::testing::level_ground());
    const ScenarioParse parse
        = load_scenario_data(battery() + group("alien", "tank", 6, 4, 0, "stance = \"hunt\"\n"));
    ASSERT_TRUE(parse.ok) << parse.error;
    Sim battle = Sim::create(sim::skirmish(kSeed, parse.data));
    std::int64_t furthest_gun = 0;
    std::int64_t furthest_rocket = 0;
    for (Tick t = 0; t < 9000; ++t) {
        battle.step();
        for (const Sim::Shot& shot : battle.shots()) {
            const Unit* shooter = battle.find(shot.shooter);
            if (shooter->side != Side::Player || !sim::is_turret(shooter->kind)) {
                continue;
            }
            const WeaponId gun
                = shooter->weapon == WeaponId::None ? WeaponId::TurretGun : WeaponId::Rocket;
            ASSERT_EQ(shot.weapon, gun);
            const std::int64_t x = shot.line_x;
            const std::int64_t y = shot.line_y;
            std::int64_t& furthest = gun == WeaponId::Rocket ? furthest_rocket : furthest_gun;
            furthest = std::max(furthest, sim::isqrt(x * x + y * y));
        }
    }
    EXPECT_GT(furthest_gun, std::int64_t{15} << 16) << "the guns fought";
    EXPECT_LE(furthest_gun, std::int64_t{16} << 16);
    EXPECT_GT(furthest_rocket, std::int64_t{17} << 16) << "the rockets open fire first";
    EXPECT_LE(furthest_rocket, std::int64_t{18} << 16);
}

TEST(Mounts, TheTriggerFiresTheGunThatIsOnIt) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Sim battle = duel(UnitKind::Turret, WeaponId::Rocket, 60);
    (void)shots_in(battle, 80);
    battle.enqueue(Order{UnitId{1}, sim::orders::FireTowards{Fixed::from_int(1), Fixed::zero(),
                                                             UnitId{}, Fixed::zero()}});
    const std::vector<Sim::Shot> fired = shots_in(battle, 1);
    ASSERT_EQ(fired.size(), 1U);
    EXPECT_EQ(fired.at(0).weapon, WeaponId::Rocket);
    ASSERT_EQ(battle.projectiles().size(), 1U);
    EXPECT_EQ(battle.projectiles().at(0).damage, 24);
    EXPECT_EQ(battle.projectiles().at(0).max_travel.raw, 20 << 16);
}

TEST(Mounts, ATurretKeepsItsGunThroughItsDeployAndBackAndDefendsFromTheGunsOwnReach) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Sim battle = duel(UnitKind::Turret, WeaponId::Rocket, 40);
    battle.enqueue(Order{UnitId{1}, sim::orders::Defend{UnitId{2}}});
    for (Tick t = 0; t < 3000 && battle.find(UnitId{1})->kind != UnitKind::DeployedTurret; ++t) {
        battle.step();
    }
    const Unit up = *battle.find(UnitId{1});
    ASSERT_EQ(up.kind, UnitKind::DeployedTurret);
    EXPECT_EQ(sim::weapon_of(up), WeaponId::Rocket);
    const int off = (battle.find(UnitId{2})->x.raw - up.x.raw) >> Fixed::kShift;
    EXPECT_EQ(off, 17) << "it stops as soon as the ROCKET reaches, not two tiles on";
    battle.enqueue(Order{UnitId{1}, sim::orders::Undeploy{}});
    for (Tick t = 0; t < 600 && battle.find(UnitId{1})->kind != UnitKind::Turret; ++t) {
        battle.step();
    }
    EXPECT_EQ(battle.find(UnitId{1})->kind, UnitKind::Turret);
    EXPECT_EQ(sim::weapon_of(*battle.find(UnitId{1})), WeaponId::Rocket);
}

// ------------------------------------------------------------------------------------- the price

TEST(Mounts, EveryPriceIsTheWeaponsAndNoBuildsPriceMoved) {
    // What each weapon costs, and what every kind cost before the price was the weapon's.
    const auto weapon_cost = std::to_array<int>({0, 55, 40, 50, 45, 45, 0, 100, 50, 70, 50, 45});
    ASSERT_EQ(weapon_cost.size(), sim::kWeaponCount);
    for (std::size_t w = 0; w < weapon_cost.size(); ++w) {
        EXPECT_EQ(sim::kWeaponSpecs.at(w).cost, weapon_cost.at(w)) << sim::kWeaponSpecs.at(w).name;
    }
    const auto before = std::to_array<int>({55, 40, 55, 0,  45,  65, 20, 0,  0,  50, 70, 100,
                                            50, 75, 45, 0,  0,   45, 40, 50, 2,  30, 50, 60,
                                            50, 50, 70, 80, 100, 60, 75, 60, 50, 70, 50, 0});
    ASSERT_EQ(before.size(), static_cast<std::size_t>(sim::kUnitKindCount));
    for (std::size_t k = 0; k < before.size(); ++k) {
        const auto kind = static_cast<UnitKind>(k);
        const sim::UnitSpec& row = sim::spec_of(kind);
        EXPECT_EQ(sim::price_of(kind, WeaponId::None), before.at(k)) << row.name;
        EXPECT_EQ(row.cost(), before.at(k)) << row.name;
        if (before.at(k) != 0) {
            EXPECT_EQ(row.cost(), row.hull_cost + row.gun().cost) << row.name;
        }
    }
    EXPECT_EQ(sim::price_of(UnitKind::Turret, WeaponId::Rocket), 45) << "what a rocket costs";
    EXPECT_EQ(sim::price_of(UnitKind::DeployedTurret, WeaponId::Rocket), 0) << "never built";
    EXPECT_EQ(sim::recycle_refund(UnitKind::Turret, WeaponId::Rocket), 22) << "half of it";
}

TEST(Mounts, AHullCarriesItsOwnGunAndOnlyATurretAndABikeHaveAChoice) {
    for (int k = 0; k < sim::kUnitKindCount; ++k) {
        const auto kind = static_cast<UnitKind>(k);
        int carries = 0;
        for (const sim::WeaponSpec& weapon : sim::kWeaponSpecs) {
            carries += sim::may_mount(kind, weapon.id) ? 1 : 0;
        }
        // G200: the bike carries its mortar or a bouncer.
        const bool chooses = sim::is_turret(kind) || kind == UnitKind::MortarBike;
        const int want = !sim::is_armed(kind) ? 0 : (chooses ? 2 : 1);
        EXPECT_EQ(carries, want) << sim::spec_of(kind).name;
        EXPECT_EQ(sim::may_mount(kind, sim::spec_of(kind).weapon), sim::is_armed(kind));
    }
}

// --------------------------------------------------------------------------------------- the eye

TEST(Mounts, TheInfoPanelSaysWhichIsWhich) {
    const auto says = [](const Unit& unit, const std::string& line) {
        const std::vector<std::string> lines = game::unit_facts(unit, game::Faction::Human, true);
        return std::find(lines.begin(), lines.end(), line) != lines.end();
    };
    Unit turret{};
    turret.kind = UnitKind::DeployedTurret;
    turret.hp = 1;
    EXPECT_TRUE(says(turret, "WEAPON TURRETGUN"));
    EXPECT_TRUE(says(turret, "REACH 32 M"));
    turret.weapon = WeaponId::Rocket;
    EXPECT_TRUE(says(turret, "WEAPON ROCKET"));
    EXPECT_TRUE(says(turret, "DAMAGE 24"));
    EXPECT_TRUE(says(turret, "RELOAD 75 TICKS  2.5 S"));
    EXPECT_TRUE(says(turret, "REACH 36 M"));
    turret.kind = UnitKind::Turret;
    EXPECT_TRUE(says(turret, "COST 45 SCRAP"));
    EXPECT_FALSE(says(turret, "WILL RAISE ROCKET")) << "nobody has told it to deploy";
    turret.stance = sim::Stance::Deploy;
    EXPECT_TRUE(says(turret, "WILL RAISE ROCKET"));
    turret.weapon = WeaponId::None;
    EXPECT_TRUE(says(turret, "WILL RAISE TURRETGUN"));
}

TEST(Mounts, TheDeployOrderNamesTheGunsItWillRaise) {
    const world::ScopedGround level(protekt::testing::level_ground());
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.spawns = {sim::Spawn{UnitKind::Turret, Side::Player, 100, 100},
                       sim::Spawn{UnitKind::Turret, Side::Player, 110, 100},
                       sim::Spawn{UnitKind::Scavenger, Side::Player, 120, 100}};
    scenario.spawns.at(1).weapon = WeaponId::Rocket;
    const Sim battle = Sim::create(scenario);
    const auto text
        = [&battle](std::vector<UnitId> ids) { return game::deploying_message(battle, ids); };
    EXPECT_EQ(text({UnitId{1}}), "deploying the turretgun.");
    EXPECT_EQ(text({UnitId{2}}), "deploying the rocket.");
    EXPECT_EQ(text({UnitId{1}, UnitId{2}}), "deploying the turretgun and the rocket.");
    EXPECT_EQ(text({UnitId{3}}), "deploying.") << "a scavenger raises none";
}

} // namespace
