// G156: A BUILDER THAT IS BUILDING TAKES NO SECOND SITE, and the menu goes away.
//
// Harri: "While the constructor is building, it shouldn't be possible to build anything else until
// it's done. After getting the building process started, the menu should go away completely, and
// when you try to select something else to build, it should refuse until the previous building is
// completely finished."
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "one_per_key.hpp"
#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "protekt/sim/units.hpp"

namespace protekt {
namespace {

using sim::Fixed;
using sim::Order;
using sim::Side;
using sim::Sim;
using sim::Unit;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr int kBlock = 24;
constexpr const char* kSaid = "This Constructor is still building its site.";

struct Tile {
    int x{};
    int y{};
};

/// The first `kBlock` square of open ground: room for two sites and two builders far apart.
[[nodiscard]] Tile open_block() {
    for (int by = 20; by < 200; by += 2) {
        for (int bx = 20; bx < 200; bx += 2) {
            bool clear = true;
            for (int i = 0; i < kBlock * kBlock && clear; ++i) {
                clear = sim::tile_passable(kSeed, bx + (i % kBlock), by + (i / kBlock));
            }
            if (clear) {
                return Tile{bx, by};
            }
        }
    }
    return Tile{-1, -1};
}

/// Two Constructors, 15 tiles apart, each beside ground of its own; a bank to spare.
struct Yard {
    Sim sim;
    Tile at;
    UnitId one;
    UnitId two;

    /// West ground: beside `one`. East ground: beside `two`. Spare ground: near neither.
    [[nodiscard]] Order west(UnitId who) const { return place(who, 5, 4); }
    [[nodiscard]] Order east(UnitId who) const { return place(who, 19, 4); }
    [[nodiscard]] Order spare(UnitId who) const { return place(who, 10, 16); }
    [[nodiscard]] Order place(UnitId who, int dx, int dy) const {
        return Order{who, sim::orders::Place{UnitKind::Power, at.x + dx, at.y + dy, false}};
    }
    [[nodiscard]] std::vector<const Unit*> plants() const {
        std::vector<const Unit*> out;
        for (const Unit& unit : sim.units()) {
            if (unit.alive && unit.kind == UnitKind::Power) {
                out.push_back(&unit);
            }
        }
        return out;
    }
    void give(const Order& order) {
        sim.enqueue(order);
        sim.step();
    }
};

[[nodiscard]] Yard make_yard() {
    Yard y{};
    y.at = open_block();
    sim::Scenario scenario{kSeed,
                           {{UnitKind::Constructor, Side::Player, y.at.x + 3, y.at.y + 5},
                            {UnitKind::Constructor, Side::Player, y.at.x + 18, y.at.y + 5},
                            {UnitKind::Factory, Side::Enemy, 220, 220}}};
    scenario.store_capacity = 1000;
    scenario.start_ore = 1000;
    y.sim = Sim::create(scenario);
    y.one = y.sim.units().at(0).id;
    y.two = y.sim.units().at(1).id;
    return y;
}

[[nodiscard]] std::size_t places_logged(const Sim& sim) {
    return static_cast<std::size_t>(std::count_if(
        sim.command_log().begin(), sim.command_log().end(), [](const sim::Command& command) {
            return std::holds_alternative<sim::orders::Place>(command.order.payload);
        }));
}

} // namespace

// ------------------------------------------------------------------------------- the order gate

TEST(BuilderBusy, ASecondPlaceFromTheSameConstructorIsRefusedAndChargesNothing) {
    Yard y = make_yard();
    y.give(y.west(y.one));
    ASSERT_EQ(y.plants().size(), 1U);
    const unsigned bank = y.sim.ore(Side::Player);
    y.give(y.spare(y.one));
    EXPECT_EQ(y.plants().size(), 1U) << "one site a builder";
    EXPECT_EQ(y.sim.ore(Side::Player), bank);
    EXPECT_EQ(places_logged(y.sim), 1U) << "a refused order never reaches the log";
}

TEST(BuilderBusy, ABuilderStillOnItsWayToTheSiteIsBusy) {
    Yard y = make_yard();
    y.give(y.east(y.one)); // sixteen tiles off
    ASSERT_EQ(y.plants().size(), 1U);
    y.give(y.spare(y.one));
    EXPECT_EQ(y.plants().size(), 1U) << "it was sent to a site and has not built it";
}

TEST(BuilderBusy, TwoPlacesInOneTickLeaveOneSiteAndOneOrderInTheLog) {
    Yard y = make_yard();
    y.sim.enqueue(y.west(y.one));
    y.sim.enqueue(y.spare(y.one));
    y.sim.step();
    EXPECT_EQ(y.plants().size(), 1U);
    EXPECT_EQ(places_logged(y.sim), 1U);
}

TEST(BuilderBusy, TheRefusalEndsOnTheTickTheBuildingFinishes) {
    Yard y = make_yard();
    y.give(y.west(y.one));
    ASSERT_EQ(y.plants().size(), 1U);
    const UnitId first = y.plants().front()->id;
    // Asked again on every tick of the build: refused on each, and taken on the first tick there is
    // a finished building.
    int ticks = 0;
    while (sim::under_construction(*y.sim.find(first)) && ticks++ < 3000) {
        ASSERT_EQ(y.plants().size(), 1U) << "a second site " << ticks << " ticks in";
        y.give(y.spare(y.one));
    }
    ASSERT_FALSE(sim::under_construction(*y.sim.find(first)));
    ASSERT_EQ(y.plants().size(), 1U);
    y.give(y.spare(y.one));
    EXPECT_EQ(y.plants().size(), 2U) << "it is finished: he can build again";
}

TEST(BuilderBusy, ACancelledSiteFreesItsBuilder) {
    Yard y = make_yard();
    y.give(y.west(y.one));
    ASSERT_EQ(y.plants().size(), 1U);
    y.give(y.spare(y.one));
    ASSERT_EQ(y.plants().size(), 1U) << "busy until it is cancelled";
    y.give(Order{y.plants().front()->id, sim::orders::CancelSite{}});
    ASSERT_TRUE(y.plants().empty());
    y.give(y.spare(y.one));
    EXPECT_EQ(y.plants().size(), 1U);
}

TEST(BuilderBusy, ASecondConstructorBuildsItsOwnSiteTheWholeTime) {
    Yard y = make_yard();
    y.give(y.west(y.one));
    y.give(y.east(y.two));
    ASSERT_EQ(y.plants().size(), 2U) << "one site a builder, not one site a side";
    y.give(y.spare(y.one));
    y.give(y.spare(y.two));
    EXPECT_EQ(y.plants().size(), 2U) << "and each of them is busy now";
    for (int i = 0; i < 1500; ++i) {
        y.sim.step();
    }
    for (const Unit* plant : y.plants()) {
        EXPECT_FALSE(sim::under_construction(*plant));
    }
}

TEST(BuilderBusy, AnIdleConstructorWorkingASiteInReachIsBusyWithIt) {
    // `two` was never sent to the site; it stands beside it with the errand's builder gone, and
    // the site rises by its hand.
    Yard y = make_yard();
    y.give(y.east(y.one));
    y.give(Order{y.one, sim::orders::Stop{}});
    ASSERT_EQ(y.plants().size(), 1U);
    const std::uint16_t left = y.plants().front()->build_left;
    for (int i = 0; i < 20; ++i) {
        y.sim.step();
    }
    ASSERT_LT(y.plants().front()->build_left, left) << "the rig: `two` is working it";
    y.give(y.spare(y.two));
    EXPECT_EQ(y.plants().size(), 1U);
}

// ----------------------------------------------------------------------------- the player's menu

namespace {

/// The player in a tank with the yard's two Constructors, looking down at the west ground.
struct Seat {
    Yard yard;
    game::SceneOptions options;
    game::RowState row;
    UnitId tank{};
    game::Interaction player{UnitId{}};

    std::string press(std::int32_t code) {
        input::InputFrame frame{};
        frame.keys.push_back(input::KeyEvent{code, true, false});
        player.handle(frame, yard.sim, options);
        return std::string{player.message()};
    }
    /// What the last key ordered, given to the sim; how many of them were placements.
    std::size_t apply() {
        std::size_t places = 0;
        for (const Order& order : player.take_orders()) {
            places += std::holds_alternative<sim::orders::Place>(order.payload) ? 1U : 0U;
            yard.sim.enqueue(order);
        }
        yard.sim.step();
        return places;
    }
    /// Looks straight down on a tile of the block: a site asked there is centred on it.
    void look_at(int dx, int dy) {
        options.camera = game::Camera{
            (static_cast<float>(yard.at.x + dx) + 0.5F) * game::kMetresPerTile, 90.0F,
            (static_cast<float>(yard.at.y + dy) + 0.5F) * game::kMetresPerTile, 0.0F, -1.5F};
    }
    /// Presses the function key that holds `who`, and says which it was.
    std::int32_t select(UnitId who) {
        for (std::int32_t key = input::kKeyF1; key < input::kKeyF1 + 10; ++key) {
            press(key);
            const auto held = player.selection().units();
            if (std::find(held.begin(), held.end(), who) != held.end()) {
                return key;
            }
        }
        ADD_FAILURE() << "no key selects unit " << who.value;
        return 0;
    }
};

constexpr std::int32_t kConstruct = input::kKey1 + 2; ///< `3 Construct`
constexpr std::int32_t kBunker = input::kKey1 + 2;    ///< RELAY BUNKER: it needs only power

void seat(Seat& s) {
    s.yard = make_yard();
    sim::Scenario scenario{
        kSeed,
        {{UnitKind::Constructor, Side::Player, s.yard.at.x + 3, s.yard.at.y + 5},
         {UnitKind::Constructor, Side::Player, s.yard.at.x + 17, s.yard.at.y + 5},
         {UnitKind::Tank, Side::Player, s.yard.at.x + 1, s.yard.at.y + 22},
         {UnitKind::Power, Side::Player, s.yard.at.x + 12, s.yard.at.y + 20}}};
    scenario.store_capacity = 1000;
    scenario.start_ore = 1000;
    s.yard.sim = Sim::create(scenario);
    s.tank = s.yard.sim.units().at(2).id;
    s.player = game::Interaction{s.tank};
    s.options.seed = kSeed;
    s.options.extent = game::Extent{1280, 720};
    s.options.viewer_unit = s.tank;
    s.options.aim = game::Aim{640.0F, 360.0F};
    s.look_at(8, 6);
    lay_out_one_per_key(s.row, s.yard.sim, Side::Player);
    s.options.row = &s.row;
}

[[nodiscard]] std::vector<const Unit*> bunkers(const Sim& sim) {
    std::vector<const Unit*> out;
    for (const Unit& unit : sim.units()) {
        if (unit.alive && unit.kind == UnitKind::RelayBunker) {
            out.push_back(&unit);
        }
    }
    return out;
}

/// Selects `who`, arms the bunker and presses SPACE on the west ground.
void raise_west(Seat& s, UnitId who) {
    s.select(who);
    s.press(kConstruct);
    s.press(kBunker);
    ASSERT_TRUE(s.player.placing().has_value()) << s.player.message();
    ASSERT_EQ(s.press(input::kKeySpace), "Building.");
}

} // namespace

TEST(BuilderBusyMenu, ASuccessfulPlaceClearsTheArmingAndClosesTheMenu) {
    Seat s;
    seat(s);
    raise_west(s, s.yard.one);
    EXPECT_FALSE(s.player.placing().has_value()) << "nothing is armed";
    EXPECT_FALSE(s.player.construct_armed()) << "the CONSTRUCT panel is gone";
    EXPECT_TRUE(s.player.selection().empty()) << "and so is the Constructor's own menu under it";
    EXPECT_EQ(s.apply(), 1U);
    EXPECT_EQ(bunkers(s.yard.sim).size(), 1U);
}

TEST(BuilderBusyMenu, ARefusedPlaceLeavesTheBuildingArmedAndTheMenuUp) {
    Seat s;
    seat(s);
    s.select(s.yard.one);
    s.press(kConstruct);
    s.press(kBunker);
    ASSERT_TRUE(s.player.placing().has_value()) << s.player.message();
    s.look_at(13, 21);                   // on the plant that stands there
    EXPECT_EQ(s.press(input::kKeySpace), // G180: the refusal names what is in the way
              "No room to build there. The power 4 is in the way at "
                  + std::to_string(s.yard.at.x + 12) + " " + std::to_string(s.yard.at.y + 23)
                  + ".");
    EXPECT_TRUE(s.player.placing().has_value());
    EXPECT_TRUE(s.player.construct_armed());
    EXPECT_FALSE(s.player.selection().empty());
    EXPECT_EQ(s.apply(), 0U);
    s.look_at(8, 6); // and he tries again
    EXPECT_EQ(s.press(input::kKeySpace), "Building.");
}

TEST(BuilderBusyMenu, ABusyConstructorRefusesTheNextBuildingByNameUntilTheFirstIsFinished) {
    Seat s;
    seat(s);
    raise_west(s, s.yard.one);
    s.apply();
    ASSERT_EQ(bunkers(s.yard.sim).size(), 1U);
    const UnitId first = bunkers(s.yard.sim).front()->id;
    s.select(s.yard.one);
    EXPECT_EQ(s.press(kConstruct), kSaid) << "the build key says so at once";
    const unsigned bank = s.yard.sim.ore(Side::Player);
    EXPECT_EQ(s.press(kBunker), kSaid);
    EXPECT_FALSE(s.player.placing().has_value()) << "nothing is armed";
    EXPECT_EQ(s.apply(), 0U);
    EXPECT_EQ(s.yard.sim.ore(Side::Player), bank) << "and nothing is charged";

    for (int i = 0; i < 4000 && sim::under_construction(*s.yard.sim.find(first)); ++i) {
        s.yard.sim.step();
    }
    ASSERT_FALSE(sim::under_construction(*s.yard.sim.find(first)));
    EXPECT_NE(s.press(kBunker), kSaid);
    EXPECT_TRUE(s.player.placing().has_value()) << "finished: he can build again";
}

TEST(BuilderBusyMenu, ACancelledSiteLetsHimChooseAgain) {
    Seat s;
    seat(s);
    raise_west(s, s.yard.one);
    s.apply();
    ASSERT_EQ(bunkers(s.yard.sim).size(), 1U);
    s.select(s.yard.one);
    s.press(kConstruct);
    ASSERT_EQ(s.press(kBunker), kSaid);
    s.yard.give(Order{bunkers(s.yard.sim).front()->id, sim::orders::CancelSite{}});
    EXPECT_NE(s.press(kBunker), kSaid);
    EXPECT_TRUE(s.player.placing().has_value());
}

TEST(BuilderBusyMenu, AnotherConstructorIsFreeAndPlacesItsOwn) {
    Seat s;
    seat(s);
    raise_west(s, s.yard.one);
    s.apply();
    s.select(s.yard.two);
    EXPECT_EQ(s.press(kConstruct), "");
    EXPECT_NE(s.press(kBunker), kSaid);
    ASSERT_TRUE(s.player.placing().has_value());
    s.look_at(20, 12);
    EXPECT_EQ(s.press(input::kKeySpace), "Building.");
    EXPECT_EQ(s.apply(), 1U);
    EXPECT_EQ(bunkers(s.yard.sim).size(), 2U);
}

TEST(BuilderBusyMenu, OfTwoSelectedConstructorsTheFreeOneIsSent) {
    Seat s;
    seat(s);
    raise_west(s, s.yard.one);
    s.apply();
    // Both under one key: the busy one has the lower id, and is not the one that is asked.
    const std::int32_t key = s.select(s.yard.one);
    s.select(s.yard.two);
    input::InputFrame move{};
    move.keys.push_back(input::KeyEvent{key, true, true});
    s.player.handle(move, s.yard.sim, s.options);
    s.press(key);
    const auto held = s.player.selection().units();
    ASSERT_EQ(held.size(), 2U) << "the rig: both Constructors under one key";
    ASSERT_NE(std::find(held.begin(), held.end(), s.yard.one), held.end());
    EXPECT_EQ(s.press(kConstruct), "");
    s.press(kBunker);
    ASSERT_TRUE(s.player.placing().has_value()) << s.player.message();
    s.look_at(20, 12);
    EXPECT_EQ(s.press(input::kKeySpace), "Building.");
    EXPECT_EQ(s.apply(), 1U);
    EXPECT_EQ(bunkers(s.yard.sim).size(), 2U);
}

TEST(BuilderBusyMenu, ABuilderThatBecomesBusyWhileArmedIsRefusedAtSpaceAndStaysArmed) {
    Seat s;
    seat(s);
    s.select(s.yard.one);
    s.press(kConstruct);
    s.press(kBunker);
    ASSERT_TRUE(s.player.placing().has_value());
    s.yard.give(s.yard.spare(s.yard.one)); // somebody else's order got there first
    ASSERT_EQ(s.press(input::kKeySpace), kSaid);
    EXPECT_TRUE(s.player.placing().has_value());
    EXPECT_TRUE(s.player.construct_armed());
    EXPECT_EQ(s.apply(), 0U);
}

} // namespace protekt
