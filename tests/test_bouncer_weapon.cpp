// G200: THE BOUNCER IS A WEAPON (`WeaponId::Bouncer`), a gun the mortar bike may carry, and a shell
// that bounces is physics: it meets the ground a unit's wheels ride on, keeps a fraction of its
// speed, goes on, and bursts on the first hull it meets or where its energy runs out. It is not the
// carried bouncer ROUND (`Round::Bounce`, tests/test_bouncer.cpp), which glances, rests and pulses.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "level_ground.hpp"
#include "protekt/app/audio.hpp"
#include "protekt/app/audio_pipeline.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/sounds.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace {

using namespace protekt;
using sim::Fixed;
using sim::Impact;
using sim::Landing;
using sim::Order;
using sim::Projectile;
using sim::Side;
using sim::Sim;
using sim::Tick;
using sim::Unit;
using sim::UnitId;
using sim::UnitKind;
using sim::WeaponId;

constexpr std::uint64_t kSeed = 42;
constexpr int kX = 100;
constexpr int kY = 100;

const sim::WeaponSpec& bouncer() { return sim::weapon_spec(WeaponId::Bouncer); }

Unit unit_at(std::uint32_t id, UnitKind kind, Side side, double tx, double ty,
             WeaponId weapon = WeaponId::None) {
    Unit unit{};
    unit.id = UnitId{id};
    unit.kind = kind;
    unit.side = side;
    unit.weapon = sim::mount_of(kind, weapon);
    unit.x = Fixed::from_raw(static_cast<std::int32_t>(tx * Fixed::kOne));
    unit.y = Fixed::from_raw(static_cast<std::int32_t>(ty * Fixed::kOne));
    unit.hp = sim::spec_of(kind).hp;
    unit.alive = true;
    return unit;
}

Unit bike_with(WeaponId weapon) {
    return unit_at(1, UnitKind::MortarBike, Side::Player, kX, kY, weapon);
}

/// The trigger's shot, due east at `slope` tiles of rise a tile, from the gun the bike carries.
Projectile pull(const Unit& bike, double slope) {
    return sim::launch_towards(bike, Fixed::from_int(1), Fixed::zero(),
                               Fixed::from_raw(static_cast<std::int32_t>(slope * Fixed::kOne)),
                               UnitId{}, sim::gun_of(bike).damage, kSeed);
}

/// A shell flown to its end among `units`.
struct Flight {
    std::vector<double> bounces; ///< tiles east of the gun of each contact it went on from
    std::vector<double> peaks;   ///< the height over the ground (units) each hop reached
    std::vector<Impact> impacts;
    std::vector<Landing> ends; ///< the landings that were no bounce
    double stopped{};          ///< tiles east of the gun where it was last seen
    int ticks{};
    bool rested{};
};
Flight fly(const Projectile& shell, std::vector<Unit>& units) {
    Flight out;
    std::vector<Projectile> air{shell};
    std::vector<Landing> landings;
    out.peaks.push_back(0.0);
    for (; out.ticks < 900 && !air.empty(); ++out.ticks) {
        landings.clear();
        out.stopped = static_cast<double>(air.front().x.raw) / Fixed::kOne - kX;
        sim::advance_projectiles(air, units, out.impacts, landings, kSeed);
        for (const Landing& landing : landings) {
            if (landing.bounced && !air.empty()) {
                out.bounces.push_back(static_cast<double>(air.front().x.raw) / Fixed::kOne - kX);
                out.peaks.push_back(0.0);
            } else {
                out.ends.push_back(landing);
            }
        }
        if (!air.empty()) {
            out.rested = out.rested || air.front().resting;
            const double over
                = static_cast<double>(air.front().z.raw
                                      - sim::ground_height(kSeed, air.front().x, air.front().y).raw)
                  / Fixed::kOne;
            out.peaks.back() = std::max(out.peaks.back(), over);
        }
    }
    return out;
}
Flight fly_alone(const Projectile& shell) {
    std::vector<Unit> nobody;
    return fly(shell, nobody);
}

// ------------------------------------------------------------------------------------ the physics

TEST(BouncerWeapon, OnFlatGroundItBouncesTheRowsCountAndEachHopIsShorterAndLower) {
    const world::ScopedGround level(protekt::testing::level_ground());
    const Flight flight = fly_alone(pull(bike_with(WeaponId::Bouncer), 1.0));
    ASSERT_EQ(flight.bounces.size(), bouncer().bounce.count);
    ASSERT_EQ(bouncer().bounce.count, 3U);
    ASSERT_EQ(flight.ends.size(), 1U) << "and then it stops, once";
    double from = 0.0;
    double last_hop = 1.0e9;
    std::vector<double> lands = flight.bounces;
    lands.push_back(static_cast<double>(flight.ends.front().tile_x - kX));
    for (const double at : lands) {
        EXPECT_GT(at, from) << "it carries ON";
        EXPECT_LT(at - from, last_hop) << "and lands shorter each time";
        last_hop = at - from;
        from = at;
    }
    for (std::size_t i = 1; i < flight.peaks.size(); ++i) {
        EXPECT_LT(flight.peaks.at(i), flight.peaks.at(i - 1)) << i;
        EXPECT_GT(flight.peaks.at(i), 0.0) << i;
    }
    EXPECT_NEAR(flight.bounces.front(), 13.0, 1.0)
        << "45 degrees comes down at the row's 12 and what the muzzle's height adds";
}

TEST(BouncerWeapon, EachBounceKeepsExactlyTheRowsFractionsOfBothSpeeds) {
    const world::ScopedGround level(protekt::testing::level_ground());
    std::vector<Projectile> air{pull(bike_with(WeaponId::Bouncer), 1.0)};
    std::vector<Unit> nobody;
    std::vector<Impact> impacts;
    std::vector<Landing> landings;
    std::size_t bounced = 0;
    while (!air.empty()) {
        const Projectile before = air.front();
        landings.clear();
        sim::advance_projectiles(air, nobody, impacts, landings, kSeed);
        if (landings.empty() || !landings.front().bounced) {
            continue;
        }
        ++bounced;
        ASSERT_EQ(air.size(), 1U);
        const auto kept = [](Fixed speed, Fixed keep) {
            return static_cast<std::int64_t>(speed.raw) * keep.raw / Fixed::kOne;
        };
        EXPECT_EQ(air.front().vz.raw, -kept(before.vz, bouncer().bounce.up_keep));
        EXPECT_EQ(air.front().vx.raw, kept(before.vx, bouncer().bounce.along_keep));
        EXPECT_EQ(air.front().z.raw, 0) << "it leaves from the ground it met";
    }
    EXPECT_EQ(bounced, bouncer().bounce.count);
}

TEST(BouncerWeapon, AShellWithNoEnergyLeftStopsBurstsAndDoesNotLinger) {
    const world::ScopedGround level(protekt::testing::level_ground());
    // Dropped from a hand's height, its rebound is under the row's least: a roll, which is a stop.
    Projectile weak = pull(bike_with(WeaponId::Bouncer), 0.0);
    weak.z = Fixed::from_int(2);
    weak.vx = Fixed::from_raw(Fixed::kOne / 30);
    std::vector<Unit> units{
        unit_at(2, UnitKind::Constructor, Side::Enemy, kX + 0.6, kY + 0.6),
        unit_at(3, UnitKind::Constructor, Side::Enemy, kX + 3.0, kY),
    };
    const Flight flight = fly(weak, units);
    EXPECT_TRUE(flight.bounces.empty());
    EXPECT_FALSE(flight.rested) << "it does not lie there and spin";
    EXPECT_LE(flight.ticks, 3);
    ASSERT_EQ(flight.ends.size(), 1U) << "its end is seen and heard, like any shell's";
    EXPECT_TRUE(flight.ends.front().lob);
    EXPECT_FALSE(flight.ends.front().hit);
    EXPECT_EQ(units.at(0).hp, sim::spec_of(UnitKind::Constructor).hp - bouncer().damage)
        << "it bursts where it stops: the row's splash";
    EXPECT_EQ(units.at(1).hp, sim::spec_of(UnitKind::Constructor).hp);

    // And a full shot is gone for good the tick its last contact is made.
    const Flight full = fly_alone(pull(bike_with(WeaponId::Bouncer), 1.0));
    EXPECT_FALSE(full.rested);
    EXPECT_LT(full.ticks, 5 * 30);
}

TEST(BouncerWeapon, ItNeverFliesPastTheRowsTravelAndBurstsWhereThatEnds) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Projectile shell = pull(bike_with(WeaponId::Bouncer), 1.0);
    shell.max_travel = Fixed::from_int(15); // in the middle of its second hop
    const Flight flight = fly_alone(shell);
    EXPECT_EQ(flight.bounces.size(), 1U);
    ASSERT_EQ(flight.ends.size(), 1U) << "a shell that is spent in the air does not just vanish";
    EXPECT_NEAR(flight.ends.front().tile_x, kX + 15, 1);
}

TEST(BouncerWeapon, ABounceIntoAHullDamagesItWithTheRowsSplash) {
    const world::ScopedGround level(protekt::testing::level_ground());
    const Unit bike = bike_with(WeaponId::Bouncer);
    const double first = fly_alone(pull(bike, 0.3)).bounces.at(0);
    const std::uint16_t whole = sim::spec_of(UnitKind::Constructor).hp;
    std::vector<Unit> units{
        bike,
        unit_at(2, UnitKind::Constructor, Side::Enemy, kX + first + 2.0, kY),
        unit_at(3, UnitKind::Constructor, Side::Enemy, kX + first + 2.0, kY + 0.75),
        unit_at(4, UnitKind::Constructor, Side::Enemy, kX + first + 2.0, kY + 3.0),
    };
    const Flight flight = fly(pull(bike, 0.3), units);
    EXPECT_EQ(flight.bounces.size(), 1U) << "it reached the hull on the bounce";
    EXPECT_EQ(units.at(1).hp, whole - bouncer().damage) << "the hull it met";
    EXPECT_EQ(units.at(2).hp, whole - bouncer().damage) << "the one beside it, in the splash";
    EXPECT_EQ(units.at(3).hp, whole) << "and nobody past the splash";
    ASSERT_EQ(flight.ends.size(), 1U);
    EXPECT_TRUE(flight.ends.front().hit);
}

// ------------------------------------------------------------------------------------- the replay

sim::Scenario one_bike() {
    sim::Scenario scenario;
    scenario.seed = kSeed;
    sim::Spawn bike{UnitKind::MortarBike, Side::Player, kX, kY};
    bike.weapon = WeaponId::Bouncer;
    scenario.spawns = {bike};
    return scenario;
}

struct Told {
    std::vector<std::uint64_t> hashes;
    std::vector<std::array<std::int32_t, 3>> landed;
    std::vector<sim::Command> log;
};
/// The real hills of the seed, not level ground: the bounce off a slope has to replay too.
Told shoot(const std::vector<sim::Command>* recorded) {
    Sim battle = Sim::create(one_bike());
    Told out;
    for (Tick t = 0; t < 300; ++t) {
        if (recorded != nullptr) {
            for (const sim::Command& command : *recorded) {
                if (command.tick == battle.tick()) {
                    battle.enqueue(command.order);
                }
            }
        } else if (t == 60) {
            battle.enqueue(
                Order{UnitId{1}, sim::orders::FireTowards{Fixed::from_int(2), Fixed::from_int(1),
                                                          UnitId{}, Fixed::from_int(1)}});
        }
        battle.step();
        out.hashes.push_back(battle.state_hash());
        for (const Landing& landing : battle.landings()) {
            out.landed.push_back({landing.tile_x, landing.tile_y, landing.bounced ? 1 : 0});
        }
    }
    out.log = battle.command_log();
    return out;
}

TEST(BouncerWeapon, TheSameShotTwiceIsTheSameTileAndTheSameHash) {
    const Told once = shoot(nullptr);
    const Told twice = shoot(nullptr);
    ASSERT_GE(once.landed.size(), 2U) << "it bounced and it ended";
    EXPECT_EQ(once.landed.front().at(2), 1);
    EXPECT_EQ(once.landed.back().at(2), 0);
    EXPECT_EQ(once.landed, twice.landed);
    EXPECT_EQ(once.hashes, twice.hashes);
    // And from the text of its own replay.
    const std::optional<sim::Replay> read = sim::parse(sim::to_text(sim::Replay{kSeed, once.log}));
    ASSERT_TRUE(read.has_value());
    const std::vector<sim::Command> commands = read.value_or(sim::Replay{}).commands;
    const Told again = shoot(&commands);
    EXPECT_EQ(once.landed, again.landed);
    EXPECT_EQ(once.hashes, again.hashes);
}

// -------------------------------------------------------------------------------------- the mount

std::string mission(const std::string& weapon) {
    return "[[human.group]]\nkind = \"mortar_bike\"\ncount = 1\ndx = 0\ndy = 0\nweapon = \""
           + weapon + "\"\n[[alien.group]]\nkind = \"factory\"\ncount = 1\ndx = 0\ndy = 0\n";
}

TEST(BouncerWeapon, ABikeMayCarryItAndMayNotCarryTheTankGun) {
    const app::ScenarioParse good = app::load_scenario_data(mission("bouncer"));
    ASSERT_TRUE(good.ok) << good.error;
    const Sim battle = Sim::create(sim::skirmish(kSeed, good.data));
    const auto bike
        = std::find_if(battle.units().begin(), battle.units().end(),
                       [](const Unit& unit) { return unit.kind == UnitKind::MortarBike; });
    ASSERT_NE(bike, battle.units().end());
    EXPECT_EQ(sim::weapon_of(*bike), WeaponId::Bouncer);

    const app::ScenarioParse bad = app::load_scenario_data(mission("tankgun"));
    EXPECT_FALSE(bad.ok);
    for (const char* part : {"line 6", "mortar_bike", "'tankgun'", "mortar", "bouncer"}) {
        EXPECT_NE(bad.error.find(part), std::string::npos) << bad.error << " lacks " << part;
    }
    EXPECT_FALSE(sim::may_mount(UnitKind::MortarBike, WeaponId::TankGun));
    EXPECT_FALSE(sim::may_mount(UnitKind::Bomber, WeaponId::Bouncer)) << "only the bike";
    EXPECT_EQ(sim::spec_of(UnitKind::MortarBike).weapon, WeaponId::Mortar) << "its own gun stays";
}

// ---------------------------------------------------------------------------------- the gun's aim

TEST(BouncerWeapon, OnOpenGroundTheGunThrowsItLowAndHitsWhatItIsAimedAt) {
    const world::ScopedGround level(protekt::testing::level_ground());
    const Unit bike = bike_with(WeaponId::Bouncer);
    const Unit mortar = bike_with(WeaponId::None);
    for (int tiles = 3; tiles <= 12; ++tiles) {
        const Unit target = unit_at(2, UnitKind::Constructor, Side::Enemy, kX + tiles, kY);
        EXPECT_TRUE(sim::has_line(bike, target, kSeed)) << tiles;
        const Projectile shell = sim::launch(bike, target, bouncer().damage, kSeed);
        EXPECT_LE(shell.vz.raw / sim::kHeightUnitsPerTile, shell.vx.raw + 64)
            << tiles << ": at most 45 degrees";
        std::vector<Unit> units{bike, target};
        const Flight flight = fly(shell, units);
        ASSERT_FALSE(flight.impacts.empty()) << tiles;
        EXPECT_EQ(flight.impacts.front().victim, target.id) << tiles;
        if (tiles >= 8 && tiles <= 11) {
            std::vector<Unit> same{mortar, target};
            EXPECT_LT(flight.ticks, fly(sim::launch(mortar, target, 16, kSeed), same).ticks)
                << tiles << ": it is there before the mortar's high shell";
        }
    }
}

/// Level ground with a ridge across it, `height` units at its crest and falling `grade` a tile
/// either side, its crest `tiles` east of the bike.
world::MapGround ridge(int tiles, int height, int grade) {
    world::MapGround ground = protekt::testing::level_ground();
    for (int y = 0; y < 256; ++y) {
        for (int x = 0; x < 256; ++x) {
            const int rise = height - (std::abs(x - (kX + tiles)) * grade);
            ground.tiles.at((static_cast<std::size_t>(y) * 256U) + static_cast<std::size_t>(x))
                .height
                = static_cast<std::int16_t>(std::max(rise, 0));
        }
    }
    return ground;
}

// HIS ACCEPTANCE, by the trigger: something behind a crest no tank could see over.
TEST(BouncerWeapon, AShellBouncesOverACrestAndHitsWhatIsBehindIt) {
    const world::ScopedGround hill(ridge(7, 96, 32));
    const Unit bike = bike_with(WeaponId::Bouncer);
    const Unit tank = unit_at(1, UnitKind::Tank, Side::Player, kX, kY);
    const Unit target = unit_at(2, UnitKind::Constructor, Side::Enemy, kX + 11, kY);
    ASSERT_FALSE(sim::has_line(tank, target, kSeed)) << "there is no straight shot";
    std::vector<double> over;
    for (double slope = 0.0; slope <= 4.0; slope += 0.05) {
        std::vector<Unit> units{bike, target};
        const Flight flight = fly(pull(bike, slope), units);
        if (!flight.bounces.empty() && flight.bounces.front() < 7.0 && !flight.impacts.empty()
            && units.at(1).hp < target.hp) {
            over.push_back(slope);
        }
    }
    EXPECT_GE(over.size(), 2U) << "bounced BEFORE the crest and came down on what is behind it";
}

TEST(BouncerWeapon, TheGunItselfFiresOverTheCrestAndHits) {
    const world::ScopedGround hill(ridge(7, 96, 32));
    sim::Scenario scenario = one_bike();
    scenario.spawns.push_back(sim::Spawn{UnitKind::Constructor, Side::Enemy, kX + 11, kY});
    for (sim::Spawn& spawn : scenario.spawns) {
        spawn.posture = sim::Posture::Stand;
        spawn.flee_on = 0;
    }
    Sim battle = Sim::create(scenario);
    for (Tick t = 0; t < 600; ++t) {
        battle.step();
    }
    EXPECT_LT(battle.find(UnitId{2})->hp, sim::spec_of(UnitKind::Constructor).hp);
    EXPECT_EQ(battle.find(UnitId{1})->x.floor_int(), kX) << "from where it stands";
}

TEST(BouncerWeapon, AFriendInItsLowLaneIsAskedAbout) {
    const Unit target = unit_at(2, UnitKind::Constructor, Side::Enemy, kX + 9, kY);
    const Unit friendly = unit_at(3, UnitKind::Tank, Side::Player, kX + 2, kY);
    const std::vector<Unit> units{target, friendly};
    const Unit bike = bike_with(WeaponId::Bouncer);
    EXPECT_TRUE(sim::friend_in_lane(bike, bike.x, bike.y, target, units));
    const Unit mortar = bike_with(WeaponId::None);
    EXPECT_FALSE(sim::friend_in_lane(mortar, mortar.x, mortar.y, target, units));
}

// ---------------------------------------------------------------------------- what he sees, hears

class CountingSink final : public app::SampleSink {
public:
    int plays{0};
    [[nodiscard]] bool ok() const noexcept override { return true; }
    void play(std::span<const float> /*samples*/, int /*sample_rate*/) noexcept override {
        ++plays;
    }
};

TEST(BouncerWeapon, EveryBounceIsHeardAndOnlyTheEndIsAnExplosion) {
    const world::ScopedGround level(protekt::testing::level_ground());
    Sim battle = Sim::create(one_bike());
    for (Tick t = 0; t < 60; ++t) {
        battle.step();
    }
    battle.enqueue(Order{UnitId{1}, sim::orders::FireTowards{Fixed::from_int(1), Fixed::zero(),
                                                             UnitId{}, Fixed::from_int(1)}});
    battle.step();
    game::HitFlash flash;
    game::HitMark mark;
    game::RadarActivity radar;
    CountingSink sink;
    const app::AudioPipeline pipeline{&sink};
    app::AudioFrame frame{};
    frame.listener.x = static_cast<float>(kX) * game::kMetresPerTile;
    frame.listener.z = static_cast<float>(kY) * game::kMetresPerTile;
    frame.player_alive_before = true;
    frame.player_alive_now = true;
    frame.player = UnitId{1};
    std::size_t bounces = 0;
    std::size_t blasts = 0;
    for (Tick t = 0; t < 150; ++t) {
        const int before = sink.plays;
        const app::AdvanceResult result = pipeline.advance(battle, 1, frame, flash, mark, radar);
        blasts += result.blasts.size();
        const bool bounced = std::any_of(battle.landings().begin(), battle.landings().end(),
                                         [](const Landing& landing) { return landing.bounced; });
        if (bounced) {
            ++bounces;
            EXPECT_GT(sink.plays, before) << "a bounce is heard";
            EXPECT_TRUE(result.blasts.empty()) << "and lights no fireball";
        }
    }
    EXPECT_EQ(bounces, 3U);
    EXPECT_EQ(blasts, 1U) << "it ends in one burst";
}

TEST(BouncerWeapon, TheBounceHasItsOwnSoundFromWhereItHappened) {
    const game::Listener here{100.0F, 100.0F, 0.0F, Side::Player};
    const auto tile = static_cast<std::int32_t>(100.0F / game::kMetresPerTile);
    const std::optional<audio::Voice> knock
        = game::impact_voice(here, tile - 5, tile, audio::SoundKind::Bounce);
    ASSERT_TRUE(knock.has_value());
    const audio::Voice voice = knock.value_or(audio::Voice{audio::SoundKind::Explosion});
    EXPECT_EQ(voice.kind, audio::SoundKind::Bounce);
    EXPECT_GT(voice.pan, 0.9F);
}

TEST(BouncerWeapon, TheShellIsTheMortarsShapeInItsOwnColourTheWholeWay) {
    const world::ScopedGround level(protekt::testing::level_ground());
    const auto shells = [](WeaponId weapon, Tick after) {
        sim::Scenario scenario = one_bike();
        scenario.spawns.front().weapon = weapon;
        Sim battle = Sim::create(scenario);
        game::SceneOptions options;
        options.seed = kSeed;
        options.radius_tiles = 20;
        options.show_ship_gauge = false; // the HUD's tail, which is not the shell
        options.show_ledger = false;
        options.camera.x = static_cast<float>(kX) * game::kMetresPerTile;
        options.camera.y = 20.0F;
        options.camera.z = static_cast<float>(kY) * game::kMetresPerTile;
        for (Tick t = 0; t < 60; ++t) {
            battle.step();
        }
        const std::size_t bare = game::build_scene(battle, options).vertices.size();
        battle.enqueue(Order{UnitId{1}, sim::orders::FireTowards{Fixed::from_int(1), Fixed::zero(),
                                                                 UnitId{}, Fixed::from_int(1)}});
        for (Tick t = 0; t < after; ++t) {
            battle.step();
        }
        EXPECT_EQ(battle.projectiles().size(), 1U);
        const game::Scene with = game::build_scene(battle, options);
        return std::vector<game::SceneVertex>{
            with.vertices.begin() + static_cast<std::ptrdiff_t>(bare), with.vertices.end()};
    };
    const std::vector<game::SceneVertex> mortar = shells(WeaponId::None, 5);
    const std::vector<game::SceneVertex> flying = shells(WeaponId::Bouncer, 5);
    const std::vector<game::SceneVertex> bounced = shells(WeaponId::Bouncer, 40);
    ASSERT_FALSE(mortar.empty());
    ASSERT_EQ(flying.size(), mortar.size()) << "the mortar's geometry";
    ASSERT_EQ(bounced.size(), mortar.size()) << "and it is still drawn after its bounce";
    EXPECT_NE(flying.front().colour, mortar.front().colour);
    EXPECT_EQ(flying.front().colour, bounced.front().colour);
    EXPECT_EQ(flying.back().colour, mortar.back().colour) << "the trail still says whose it is";
}

} // namespace
