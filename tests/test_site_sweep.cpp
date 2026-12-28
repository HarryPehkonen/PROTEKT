#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "level_ground.hpp"
#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/site_sweep.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

/// G180: A FRIENDLY VEHICLE IN THE WAY IS SWEPT OFF A SITE (Harri: "Is it possible to "sweep" any
/// vehicles out of the way? Not buildings, but just vehicles, including deployed turrets.").
namespace protekt {
namespace {

using sim::Fixed;
using sim::Order;
using sim::Side;
using sim::Sim;
using sim::Spawn;
using sim::Stance;
using sim::Unit;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr int kX = 100; ///< the site's north-west tile; a relay bunker is 4 x 4
constexpr int kY = 100;
constexpr int kSide = 4;
constexpr std::int32_t kConstruct = input::kKey1 + 2; ///< `3 Construct`
constexpr std::int32_t kBunker = input::kKey1 + 2;    ///< RELAY BUNKER: it needs only power

[[nodiscard]] Spawn mine(UnitKind kind, int x, int y) { return Spawn{kind, Side::Player, x, y}; }

/// Level ground, a tank he drives (unit 1), a Constructor (unit 2) and his power, all clear of the
/// site; whoever stands on it is unit 4 and on. The crosshair is on the site.
struct Rig {
    world::MapGround ground = testing::level_ground();
    std::optional<world::ScopedGround> scope{std::in_place, ground};
    Sim sim;
    game::SceneOptions options;
    game::RowState row;
    game::Interaction player{UnitId{1}};
    std::vector<std::string> lines;
    std::string said; ///< every sentence, one a line
    std::size_t places{0};

    explicit Rig(const std::vector<Spawn>& extra, const std::vector<sim::Pool>& pools = {},
                 int builder_x = kX - 3, int builder_y = kY + 1) {
        std::vector<Spawn> units{mine(UnitKind::Tank, 80, 80),
                                 mine(UnitKind::Constructor, builder_x, builder_y),
                                 mine(UnitKind::Power, 80, 110)};
        units.insert(units.end(), extra.begin(), extra.end());
        sim::Scenario scenario{kSeed, units};
        scenario.store_capacity = 1000;
        scenario.start_ore = 1000;
        scenario.pools = pools;
        sim = Sim::create(scenario);
        options.seed = kSeed;
        options.extent = game::Extent{1280, 720};
        options.viewer_unit = UnitId{1};
        options.aim = game::Aim{640.0F, 360.0F};
        options.camera = game::Camera{
            (static_cast<float>(kX + 1) + 0.5F) * game::kMetresPerTile, 90.0F,
            (static_cast<float>(kY + 1) + 0.5F) * game::kMetresPerTile, 0.0F, -1.5707F};
        row.update(sim, Side::Player, 0);
        options.row = &row;
        sim.enqueue(Order{UnitId{1}, sim::orders::TakeControl{}});
        sim.step();
    }
    [[nodiscard]] const Unit& unit(std::uint32_t id) const { return *sim.find(UnitId{id}); }
    void take_lines() {
        for (std::string& line : player.take_site_lines()) {
            lines.push_back(std::move(line));
        }
    }
    /// One frame of the hands, its orders given to the sim, and no step.
    std::string frame(const input::InputFrame& hands) {
        player.handle(hands, sim, options);
        take_lines();
        const std::string message{player.message()};
        said += message.empty() ? "" : message + "\n";
        for (const Order& order : player.take_orders()) {
            places += std::holds_alternative<sim::orders::Place>(order.payload) ? 1U : 0U;
            sim.enqueue(order);
        }
        return message;
    }
    std::string press(std::int32_t code) {
        input::InputFrame hands{};
        hands.keys.push_back(input::KeyEvent{code, true, false});
        return frame(hands);
    }
    void run(int ticks) {
        for (int t = 0; t < ticks; ++t) {
            frame(input::InputFrame{});
            sim.step();
        }
    }
    /// Selects the Constructor, arms the bunker and presses SPACE.
    std::string build() {
        for (std::int32_t key = input::kKeyF1; key < input::kKeyF1 + 10; ++key) {
            press(key);
            if (player.selection().size() == 1U
                && player.selection().units().front() == UnitId{2}) {
                break;
            }
        }
        press(kConstruct);
        press(kBunker);
        EXPECT_TRUE(player.placing().has_value()) << player.message();
        return press(input::kKeySpace);
    }
    [[nodiscard]] const Unit* bunker() const {
        const auto found
            = std::find_if(sim.units().begin(), sim.units().end(), [](const Unit& unit) {
                  return unit.alive && unit.kind == UnitKind::RelayBunker;
              });
        return found == sim.units().end() ? nullptr : &*found;
    }
    [[nodiscard]] bool built() const {
        return bunker() != nullptr && !sim::under_construction(*bunker());
    }
    [[nodiscard]] bool on_site(std::uint32_t id) const {
        return sim::Footprint{kX, kY, kSide, kSide}.covers(unit(id).x.floor_int(),
                                                           unit(id).y.floor_int());
    }
    [[nodiscard]] bool green() const {
        const game::Placing placing{UnitKind::RelayBunker, false, 0,
                                    sim::footprint_of(UnitKind::RelayBunker)};
        return game::placement_preview(sim, placing, kX + 1, kY + 1, UnitId{1}).valid;
    }
    [[nodiscard]] std::size_t count(const std::string& part) const {
        return static_cast<std::size_t>(
            std::count_if(lines.begin(), lines.end(), [&part](const std::string& line) {
                return line.find(part) != std::string::npos;
            }));
    }
};

const int kBuilt = int{sim::spec_of(UnitKind::RelayBunker).build_ticks} + 300;

/// Pressed, refused: the sentence, the one trace line, nothing ordered, nothing built or moved.
void expect_refused(Rig& rig, std::uint32_t blocker, const std::string& sentence,
                    const std::string& line) {
    const Fixed x = rig.unit(blocker).x;
    EXPECT_FALSE(rig.green());
    EXPECT_EQ(rig.build(), sentence);
    EXPECT_TRUE(rig.player.site_said()) << "or the notice line drops it after one frame";
    EXPECT_TRUE(rig.player.placing().has_value()) << "he can aim elsewhere";
    rig.run(60);
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(rig.lines.front(), line);
    EXPECT_EQ(rig.places, 0U);
    EXPECT_EQ(rig.bunker(), nullptr);
    EXPECT_EQ(rig.unit(blocker).x, x);
}

} // namespace

// ------------------------------------------------------------------------------------ it is swept

TEST(SiteSweep, ATankOnAnyTileOfTheSiteStepsOffAndTheBuildingGoesUp) {
    for (int i = 0; i < kSide * kSide; ++i) {
        const int x = kX + (i % kSide);
        const int y = kY + (i / kSide);
        Rig rig({mine(UnitKind::Tank, x, y)});
        ASSERT_TRUE(rig.on_site(4));
        EXPECT_TRUE(rig.green()) << x << "," << y;
        EXPECT_EQ(rig.build(), "Building once the vehicle there has moved aside.");
        EXPECT_FALSE(rig.player.construct_armed()) << "the command is given: the menu is gone";
        rig.run(kBuilt);
        EXPECT_FALSE(rig.on_site(4)) << x << "," << y;
        EXPECT_TRUE(rig.built()) << x << "," << y;
        EXPECT_EQ(rig.places, 1U);
        EXPECT_EQ(rig.unit(4).stance, Stance::Idle);
    }
}

TEST(SiteSweep, TheTraceNamesTheTankWhereItStoodWhereItGoesAndWhatFor) {
    Rig rig({mine(UnitKind::Tank, kX, kY)});
    rig.build();
    rig.run(kBuilt);
    ASSERT_FALSE(rig.lines.empty());
    EXPECT_EQ(rig.lines.front(),
              "sweep: tank 4 (100,100) -> (100,99) for relay bunker at (100,100)");
    EXPECT_EQ(rig.count(" -> "), 1U) << "one line a thing moved";
    EXPECT_EQ(rig.unit(4).x.floor_int(), kX) << "and there it is";
    EXPECT_EQ(rig.unit(4).y.floor_int(), kY - 1);
}

TEST(SiteSweep, OfTwoTilesAsNearItTakesTheOneAwayFromTheBuilder) {
    // The corner tile has a free tile above it and one to its left, each one tile off.
    Rig west({mine(UnitKind::Tank, kX, kY)}, {}, kX - 6, kY);
    west.build();
    EXPECT_EQ(west.count("-> (100,99)"), 1U) << "the builder is in the west";
    Rig north({mine(UnitKind::Tank, kX, kY)}, {}, kX, kY - 6);
    north.build();
    EXPECT_EQ(north.count("-> (99,100)"), 1U) << "the builder is in the north";
}

TEST(SiteSweep, TwoTanksBothMoveInIdOrderToTilesOfTheirOwn) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY), mine(UnitKind::Tank, kX + 1, kY)});
    EXPECT_EQ(rig.build(), "Building once the 2 vehicles there have moved aside.");
    ASSERT_EQ(rig.lines.size(), 2U);
    EXPECT_EQ(rig.lines.at(0).rfind("sweep: tank 4 ", 0), 0U) << rig.lines.at(0);
    EXPECT_EQ(rig.lines.at(1).rfind("sweep: tank 5 ", 0), 0U) << rig.lines.at(1);
    EXPECT_NE(rig.lines.at(0).substr(rig.lines.at(0).find("->")),
              rig.lines.at(1).substr(rig.lines.at(1).find("->")));
    rig.run(kBuilt);
    EXPECT_FALSE(rig.on_site(4));
    EXPECT_FALSE(rig.on_site(5));
    EXPECT_TRUE(rig.built());
}

TEST(SiteSweep, TheConstructorItselfStandingThereStepsOffAndBuilds) {
    // His own case: "I moved the constructor out of the way, and suddenly I was able to build".
    Rig rig({}, {}, kX + 1, kY + 1);
    ASSERT_TRUE(rig.on_site(2));
    EXPECT_TRUE(rig.green());
    rig.build();
    rig.run(kBuilt);
    EXPECT_FALSE(rig.on_site(2));
    EXPECT_TRUE(rig.built());
}

TEST(SiteSweep, ACrowdOfNineIsSweptAndNobodyIsBuried) {
    std::vector<Spawn> crowd;
    crowd.reserve(9);
    for (int i = 0; i < 9; ++i) {
        crowd.push_back(
            mine(i % 2 == 0 ? UnitKind::Tank : UnitKind::Scout, kX + (i % 3), kY + (i / 3)));
    }
    Rig rig(crowd);
    rig.build();
    rig.run(kBuilt + 600);
    EXPECT_TRUE(rig.built());
    for (std::uint32_t id = 4; id < 13; ++id) {
        EXPECT_FALSE(rig.on_site(id)) << id;
    }
}

// ----------------------------------------------------------------------------- the deployed turret

TEST(SiteSweep, ADeployedTurretComesDownStepsOffAndStandsUpAgain) {
    Rig rig({mine(UnitKind::Turret, kX, kY + 1)});
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::Deploy{kX, kY + 1}});
    rig.run(sim::kTurretDeployTicks + 5);
    ASSERT_EQ(rig.unit(4).kind, UnitKind::DeployedTurret);
    ASSERT_TRUE(rig.on_site(4));
    EXPECT_TRUE(rig.green());
    rig.build();
    const sim::Tick told = rig.sim.tick();
    sim::Tick down = 0;
    sim::Tick up = 0;
    sim::Tick begun = 0;
    for (int t = 0; t < kBuilt + 600; ++t) {
        rig.run(1);
        const bool deployed = rig.unit(4).kind == UnitKind::DeployedTurret;
        down = down == 0 && !deployed ? rig.sim.tick() : down;
        up = down != 0 && up == 0 && deployed ? rig.sim.tick() : up;
        begun = begun == 0 && rig.bunker() != nullptr ? rig.sim.tick() : begun;
        EXPECT_FALSE(rig.bunker() != nullptr && rig.on_site(4)) << "nothing is ever buried";
    }
    EXPECT_FALSE(rig.on_site(4));
    EXPECT_EQ(rig.unit(4).kind, UnitKind::DeployedTurret) << "the player's turret is back up";
    EXPECT_TRUE(rig.built());
    // WHAT IT COSTS: the take-down, the walk of a tile, and the deploy.
    EXPECT_EQ(down - told, sim::Tick{sim::kTurretUndeployTicks});
    ASSERT_NE(up, 0U);
    const sim::Tick walk = up - down - sim::Tick{sim::kTurretDeployTicks};
    EXPECT_GT(walk, 0U);
    EXPECT_LT(walk, 90U) << "a tile and a half at the turret's crawl";
    EXPECT_GT(begun, down) << "the site waited for it";
    EXPECT_LT(begun, up) << "and not for the gun to be up again";
    EXPECT_EQ(rig.count("sweep: turret 4 stood down, (100,101), to deploy again"), 1U);
    EXPECT_EQ(rig.count(" -> "), 0U);
    EXPECT_GE(rig.count("waits for turret 4 on (100,101)"), 2U) << "it says who it waits for";
}

// ------------------------------------------------------------------------------- it does not
// return

TEST(SiteSweep, TheGuardedSpotAndThePostMoveWithItAndItsOrderIsKept) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY)});
    const Fixed guard_x = Fixed::from_int(kX + 1);
    const Fixed guard_y = Fixed::from_int(kY);
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::SetPosture{sim::Posture::Leash}});
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::GuardAt{guard_x, guard_y}});
    rig.run(3);
    ASSERT_EQ(rig.unit(4).post, sim::PostKind::Guard);
    rig.build();
    rig.run(kBuilt);
    ASSERT_TRUE(rig.built());
    EXPECT_EQ(rig.unit(4).stance, Stance::GuardAt) << "its order is kept";
    EXPECT_EQ(rig.unit(4).posture, sim::Posture::Leash);
    EXPECT_EQ(rig.unit(4).guard_x, rig.unit(4).x);
    EXPECT_EQ(rig.unit(4).guard_y, rig.unit(4).y);
    EXPECT_EQ(rig.unit(4).post_x, rig.unit(4).x);
    EXPECT_EQ(rig.unit(4).post_y, rig.unit(4).y);
    const Fixed x = rig.unit(4).x;
    rig.run(300);
    EXPECT_EQ(rig.unit(4).x, x) << "nobody walks back";
}

TEST(SiteSweep, AnOrderThatGoesElsewhereGoesOnWhenItIsOut) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY + 1)});
    const Fixed far = Fixed::from_int(120);
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::MoveTo{far, far}});
    rig.build(); // told both in one tick: it steps off first
    rig.run(kBuilt + 200);
    EXPECT_TRUE(rig.built());
    EXPECT_NEAR(rig.unit(4).x.floor_int(), 120, 1);
    EXPECT_NEAR(rig.unit(4).y.floor_int(), 120, 1);
}

TEST(SiteSweep, AnOrderOfHisOutranksTheSweep) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY + 1)});
    rig.build();
    rig.run(1);
    const Fixed far = Fixed::from_int(120);
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::MoveTo{far, far}});
    rig.run(kBuilt + 200);
    EXPECT_TRUE(rig.built()) << "it is off the site either way";
    EXPECT_NEAR(rig.unit(4).x.floor_int(), 120, 1);
}

// ------------------------------------------------------------------------------------ it is
// refused

TEST(SiteSweep, ADeployedScavengerRefusesTheSiteByName) {
    Rig rig({mine(UnitKind::DeployedScavenger, kX + 2, kY + 1)});
    expect_refused(rig, 4,
                   "No room to build there. The deployed scavenger 4 is in the way at 102 101 and "
                   "it can never move.",
                   "sweep: refused, deployed scavenger 4 holds (102,101)");
}

TEST(SiteSweep, ABuildingAndABuildingSiteRefuseByName) {
    Rig rig({mine(UnitKind::Armory, kX + 3, kY)}); // its rectangle is 103..106 by 100..103
    expect_refused(rig, 4, "No room to build there. The armory 4 is in the way at 103 100.",
                   "sweep: refused, armory 4 holds (103,100)");

    Rig rising({});
    rising.sim.enqueue(Order{UnitId{2}, sim::orders::Place{UnitKind::Power, kX + 3, kY, false}});
    rising.sim.step();
    ASSERT_TRUE(sim::under_construction(rising.unit(4)));
    EXPECT_FALSE(rising.green());
    rising.sim.enqueue(Order{UnitId{2}, sim::orders::Stop{}});
    rising.run(kBuilt * 3); // finished: the builder is free, and the refusal is the building's
    EXPECT_EQ(rising.build(), "No room to build there. The power 4 is in the way at 103 100.");
}

TEST(SiteSweep, AnEnemyRefusesByName) {
    Rig rig({Spawn{UnitKind::Turret, Side::Enemy, kX + 1, kY + 1}});
    expect_refused(rig, 4, "No room to build there. The enemy guardian 4 is in the way at 101 101.",
                   "sweep: refused, enemy turret 4 holds (101,101)");
}

TEST(SiteSweep, APoolRefusesByName) {
    Rig rig({}, {sim::Pool{kX + 1, kY + 2}});
    expect_refused(rig, 2, "No room to build there. A biometal pool is in the way at 101 102.",
                   "sweep: refused, a biometal pool holds (101,102)");
}

TEST(SiteSweep, TheUnitHeDrivesRefusesAndIsToldApart) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY + 1)});
    rig.player = game::Interaction{UnitId{4}};
    const game::Placing placing{UnitKind::RelayBunker, false, 0,
                                sim::footprint_of(UnitKind::RelayBunker)};
    EXPECT_FALSE(game::placement_preview(rig.sim, placing, kX + 1, kY + 1, UnitId{4}).valid);
    EXPECT_EQ(rig.build(), "You are in the way. Drive the tank 4 off 101 101 first.");
    ASSERT_EQ(rig.lines.size(), 1U);
    EXPECT_EQ(rig.lines.front(), "sweep: refused, the driven tank 4 holds (101,101)");
    rig.run(60);
    EXPECT_TRUE(rig.on_site(4)) << "his hands are on it";
    EXPECT_EQ(rig.bunker(), nullptr);
}

TEST(SiteSweep, AVehicleWithNowhereToGoRefusesByName) {
    // The site is the floor of a pit no vehicle drives out of.
    Rig rig({mine(UnitKind::Tank, kX + 1, kY + 1)});
    rig.scope.reset();
    for (int y = kY - 12; y <= kY + 16; ++y) {
        for (int x = kX - 12; x <= kX + 16; ++x) {
            // (A tile's height is its north-west corner's, so the floor is one corner wider.)
            const bool floor = x >= kX && x <= kX + kSide && y >= kY && y <= kY + kSide;
            if (!floor) {
                rig.ground.tiles
                    .at((static_cast<std::size_t>(y) * 256) + static_cast<std::size_t>(x))
                    .height
                    = 400;
            }
        }
    }
    rig.scope.emplace(rig.ground);
    EXPECT_FALSE(rig.green());
    const game::SiteReading reading
        = game::read_site(rig.sim, {UnitKind::RelayBunker, false, 0, {kSide, kSide}},
                          sim::Footprint{kX, kY, kSide, kSide}, UnitId{1});
    EXPECT_EQ(reading.block, game::SiteBlock::NoRoom);
    EXPECT_EQ(game::site_refusal(rig.sim, reading, game::Factions{}),
              "No room to build there. The tank 4 is in the way at 101 101 and has nowhere to go.");
}

TEST(SiteSweep, OneThatCannotMoveLeavesTheOthersWhereTheyAre) {
    Rig rig({mine(UnitKind::Tank, kX, kY), mine(UnitKind::DeployedScavenger, kX + 2, kY + 2)});
    rig.build();
    rig.run(60);
    EXPECT_TRUE(rig.on_site(4)) << "nobody is moved for a site that will not be built";
    EXPECT_EQ(rig.count("->"), 0U);
}

// --------------------------------------------------------------------------- what can happen
// meanwhile

TEST(SiteSweep, TheBuilderIsHeldAndASecondBuildingWaitsItsTurn) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY + 1)});
    rig.build();
    for (std::int32_t key = input::kKeyF1; key < input::kKeyF1 + 10; ++key) {
        rig.press(key);
        if (rig.player.selection().units().front() == UnitId{2}) {
            break;
        }
    }
    EXPECT_EQ(rig.press(kConstruct), game::kRefusalStillBuilding);
}

TEST(SiteSweep, ABuilderGivenOtherOrdersCallsItOff) {
    Rig rig({mine(UnitKind::Tank, kX + 1, kY + 1)});
    rig.build();
    rig.run(2);
    for (std::int32_t key = input::kKeyF1; key < input::kKeyF1 + 10; ++key) {
        rig.press(key);
        if (rig.player.selection().size() == 1U
            && rig.player.selection().units().front() == UnitId{2}) {
            break;
        }
    }
    rig.press(input::kKeyM); // go to the ground under the mark
    rig.run(kBuilt);
    EXPECT_EQ(rig.bunker(), nullptr);
    EXPECT_EQ(rig.count("called off"), 1U);
}

TEST(SiteSweep, AnEnemyThatDrivesOnMeanwhileEndsTheWaitOutLoud) {
    Rig rig({mine(UnitKind::Turret, kX, kY), Spawn{UnitKind::Scout, Side::Enemy, kX + 22, kY + 2}});
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::Deploy{kX, kY}});
    rig.run(sim::kTurretDeployTicks + 5);
    ASSERT_EQ(rig.unit(4).kind, UnitKind::DeployedTurret);
    rig.build();
    rig.sim.enqueue(
        Order{UnitId{5}, sim::orders::MoveTo{Fixed::from_int(kX + 2), Fixed::from_int(kY + 2)}});
    rig.run(kBuilt);
    EXPECT_EQ(rig.count("sweep: refused, enemy scout 5 holds"), 1U);
    EXPECT_NE(rig.said.find("The enemy scout 5 is in the way"), std::string::npos) << rig.said;
    EXPECT_EQ(rig.bunker(), nullptr);
}

// ----------------------------------------------------------------------- and nothing else is
// changed

TEST(SiteSweep, WithNobodyInTheWayThePlaceIsGivenAtOnceAndTheTraceIsSilent) {
    Rig rig({mine(UnitKind::Tank, kX + 6, kY)});
    EXPECT_EQ(rig.build(), "Building.");
    EXPECT_EQ(rig.places, 1U) << "in the very frame of the press";
    rig.run(kBuilt);
    EXPECT_TRUE(rig.built());
    EXPECT_TRUE(rig.lines.empty());
    // What the sim was told is what it was told before there was a sweep, and so is the hash.
    Rig plain({mine(UnitKind::Tank, kX + 6, kY)});
    plain.sim.enqueue(Order{UnitId{2}, sim::orders::Place{UnitKind::RelayBunker, kX, kY, false}});
    for (int t = 0; t < kBuilt; ++t) {
        plain.sim.step();
    }
    EXPECT_EQ(rig.sim.state_hash(), plain.sim.state_hash());
    EXPECT_EQ(rig.sim.command_log().size(), plain.sim.command_log().size());
}

TEST(SiteSweep, ASweptBattleReplaysFromItsCommandsTickForTick) {
    // What was said to the sim is all there is: stopped at any tick, the turret half down, on its
    // way or half up, the log rebuilds it.
    Rig rig({mine(UnitKind::Turret, kX, kY + 1), mine(UnitKind::Tank, kX + 2, kY + 2)});
    const Sim start = rig.sim;
    rig.sim.enqueue(Order{UnitId{4}, sim::orders::Deploy{kX, kY + 1}});
    rig.run(sim::kTurretDeployTicks + 5);
    rig.build();
    std::vector<std::uint64_t> hashes;
    const sim::Tick from = rig.sim.tick();
    for (int t = 0; t < 300; ++t) {
        rig.run(1);
        hashes.push_back(rig.sim.state_hash());
    }
    ASSERT_NE(rig.bunker(), nullptr);
    sim::Replay log{};
    log.seed = kSeed;
    log.commands = rig.sim.command_log();
    const std::optional<sim::Replay> read = sim::parse(sim::to_text(log));
    ASSERT_TRUE(read.has_value());
    const std::vector<sim::Command> commands = read.value_or(sim::Replay{}).commands;
    Sim again = start;
    for (const sim::Command& command : commands) {
        if (command.tick < start.tick()) {
            continue; // the helm, taken before the copy
        }
        while (again.tick() < command.tick) {
            again.step();
            if (again.tick() > from) {
                EXPECT_EQ(again.state_hash(), hashes.at(again.tick() - from - 1)) << again.tick();
            }
        }
        again.enqueue(command.order);
    }
    while (again.tick() < rig.sim.tick()) {
        again.step();
    }
    EXPECT_EQ(again.state_hash(), rig.sim.state_hash());
}

} // namespace protekt
