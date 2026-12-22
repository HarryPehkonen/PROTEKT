// AC, the parts under the service truck's repair list (tests/test_repair_list.cpp drives the whole
// of it through a session): `nearest_wounded` on its own, the list as menu rows, and the green
// leader each row draws to the asset it names.
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "protekt/game/attack_aim.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/nav_marks.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/targets.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace protekt::game {
namespace {

using sim::Side;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr std::uint16_t kHurt = 10;
constexpr int kReach = 40;

[[nodiscard]] sim::Sim make(const std::vector<sim::Spawn>& spawns) {
    return sim::Sim::create(sim::Scenario{kSeed, spawns});
}

[[nodiscard]] std::vector<UnitId> ids_of(const std::vector<TargetRow>& rows) {
    std::vector<UnitId> ids;
    ids.reserve(rows.size());
    for (const TargetRow& row : rows) {
        ids.push_back(row.id);
    }
    return ids;
}

[[nodiscard]] UnitId nth(const sim::Sim& sim, std::size_t index) {
    return sim.units().at(index).id;
}

} // namespace

// ------------------------------------------------------------------------------ nearest_wounded

TEST(NearestWounded, OrdersByDistanceAndNotBySpawnOrOrIdAndTiesGoToTheLowerId) {
    // 0 centre, 1 truck, then wounded at 9 (id 3), 3 (id 4), 6 north (id 5), 6 east (id 6).
    const sim::Sim sim = make({{UnitKind::Tank, Side::Player, 60, 60},
                               {UnitKind::ServiceTruck, Side::Player, 60, 61},
                               {UnitKind::Tank, Side::Player, 69, 60, kHurt},
                               {UnitKind::Tank, Side::Player, 63, 60, kHurt},
                               {UnitKind::Tank, Side::Player, 60, 66, kHurt},
                               {UnitKind::Tank, Side::Player, 66, 60, kHurt}});
    const std::vector<UnitId> trucks{nth(sim, 1)};
    const std::vector<TargetRow> rows
        = nearest_wounded(sim, Side::Player, nth(sim, 0), kReach, trucks);
    EXPECT_EQ(ids_of(rows),
              (std::vector<UnitId>{nth(sim, 3), nth(sim, 4), nth(sim, 5), nth(sim, 2)}));
    EXPECT_EQ(rows.at(0).key, 1);
    EXPECT_EQ(rows.at(3).key, 4);
}

TEST(NearestWounded, AWholeUnitAndAnEnemyAreNeverListedButAHurtCentreIs) {
    // G12 moved this pin: the centre -- the driven hull -- was "never listed" (AC); Harri wants his
    // own tank serviced, so a HURT centre is the nearest patient, 0 m away.
    const sim::Sim sim = make({{UnitKind::Tank, Side::Player, 60, 60, kHurt}, // the centre, hurt
                               {UnitKind::ServiceTruck, Side::Player, 60, 61},
                               {UnitKind::Tank, Side::Player, 61, 60},          // whole
                               {UnitKind::Tank, Side::Enemy, 62, 60, kHurt},    // hostile
                               {UnitKind::Tank, Side::Player, 63, 60, kHurt}}); // the one
    const std::vector<UnitId> trucks{nth(sim, 1)};
    const std::vector<TargetRow> rows
        = nearest_wounded(sim, Side::Player, nth(sim, 0), kReach, trucks);
    EXPECT_EQ(ids_of(rows), (std::vector<UnitId>{nth(sim, 0), nth(sim, 4)}));
    ASSERT_FALSE(rows.empty());
    EXPECT_EQ(rows.front().metres, 0);
}

TEST(RepairListRows, OnlyTheDrivenHullsRowReadsMyVehicle) {
    const std::vector<TargetRow> list{TargetRow{1, UnitKind::Tank, UnitId{7}, 0},
                                      TargetRow{2, UnitKind::Tank, UnitId{9}, 40}};
    MenuInput in;
    in.subject = MenuSubject::ServiceTruck;
    in.repair_list = &list;
    in.driven = UnitId{7};
    const std::vector<MenuRow> rows = menu_rows(in);
    ASSERT_EQ(rows.size(), 3U);
    EXPECT_EQ(rows.at(1).verb, kVerbMyVehicle);
    EXPECT_FALSE(rows.at(1).leads) << "no green line to the hull the camera sits in";
    EXPECT_EQ(rows.at(1).unit, UnitId{7}) << "still the unit the digit sends the truck to";
    EXPECT_EQ(rows.at(2).verb, std::string{kind_label(UnitKind::Tank, Faction::Human)});
    EXPECT_TRUE(rows.at(2).leads) << "every other patient keeps its line";
}

TEST(RepairListRows, TheAttackAndUnitListsNeverReadMyVehicle) {
    // The label is the repair list's: the same id on the other lists keeps its kind's name.
    const std::vector<TargetRow> list{TargetRow{1, UnitKind::Tank, UnitId{7}, 0}};
    for (int which = 0; which < 2; ++which) {
        MenuInput in;
        in.subject = MenuSubject::Vehicle;
        in.driven = UnitId{7};
        (which == 0 ? in.attack_list : in.unit_list) = &list;
        const std::vector<MenuRow> rows = menu_rows(in);
        ASSERT_EQ(rows.size(), 2U);
        EXPECT_NE(rows.at(1).verb, kVerbMyVehicle) << (which == 0 ? "attack list" : "unit list");
    }
}

TEST(NearestWounded, ALoneTruckIsNotItsOwnPatientButOneOfTwoIs) {
    const sim::Sim sim = make({{UnitKind::Tank, Side::Player, 60, 60},
                               {UnitKind::ServiceTruck, Side::Player, 60, 62, kHurt},
                               {UnitKind::ServiceTruck, Side::Player, 60, 64, kHurt}});
    EXPECT_TRUE(
        nearest_wounded(sim, Side::Player, nth(sim, 0), kReach, std::vector<UnitId>{nth(sim, 1)})
            .size()
        == 1U)
        << "the other truck can be sent to it, but the lone one cannot mend itself";
    EXPECT_EQ(ids_of(nearest_wounded(sim, Side::Player, nth(sim, 0), kReach,
                                     std::vector<UnitId>{nth(sim, 1)})),
              (std::vector<UnitId>{nth(sim, 2)}))
        << "selected: truck 1 alone, so only truck 2 is a patient";
    EXPECT_EQ(nearest_wounded(sim, Side::Player, nth(sim, 0), kReach,
                              std::vector<UnitId>{nth(sim, 1), nth(sim, 2)})
                  .size(),
              2U)
        << "two trucks selected: each can mend the other";
}

TEST(NearestWounded, ADeadCentreOrNoTruckGivesNoList) {
    const sim::Sim sim = make({{UnitKind::Tank, Side::Player, 60, 60},
                               {UnitKind::ServiceTruck, Side::Player, 60, 61},
                               {UnitKind::Tank, Side::Player, 62, 60, kHurt}});
    EXPECT_TRUE(
        nearest_wounded(sim, Side::Player, UnitId{}, kReach, std::vector<UnitId>{nth(sim, 1)})
            .empty());
    EXPECT_TRUE(nearest_wounded(sim, Side::Player, nth(sim, 0), kReach, {}).empty());
    EXPECT_TRUE(
        nearest_wounded(sim, Side::Player, nth(sim, 0), kReach, std::vector<UnitId>{nth(sim, 0)})
            .empty())
        << "a tank is not a service truck";
}

// ------------------------------------------------------------------------------ the rows

TEST(RepairListRows, EachRowNamesItsAssetItsDistanceAndWhichUnitItIs) {
    const std::vector<TargetRow> list{TargetRow{1, UnitKind::Tank, UnitId{7}, 8},
                                      TargetRow{2, UnitKind::Factory, UnitId{9}, 130}};
    MenuInput in;
    in.subject = MenuSubject::ServiceTruck;
    in.repair_list = &list;
    const std::vector<MenuRow> rows = menu_rows(in);
    ASSERT_EQ(rows.size(), 3U);
    EXPECT_EQ(rows.at(0).key, "TAB");
    EXPECT_EQ(rows.at(1).key, "1");
    EXPECT_EQ(rows.at(1).right, "8m");
    EXPECT_EQ(rows.at(1).unit, UnitId{7});
    EXPECT_EQ(rows.at(2).key, "2");
    EXPECT_EQ(rows.at(2).right, "130m");
    EXPECT_EQ(rows.at(2).unit, UnitId{9});
    EXPECT_FALSE(rows.at(0).unit.valid()) << "the way out names no asset";
}

TEST(RepairListRows, TheTenthRowIsOnZero) {
    std::vector<TargetRow> list;
    list.reserve(10);
    for (int i = 0; i < 10; ++i) {
        list.push_back(
            TargetRow{(i + 1) % 10, UnitKind::Tank, UnitId{static_cast<std::uint32_t>(i + 1)}, i});
    }
    MenuInput in;
    in.repair_list = &list;
    const std::vector<MenuRow> rows = menu_rows(in);
    ASSERT_EQ(rows.size(), 11U);
    EXPECT_EQ(rows.back().key, "0");
}

TEST(RepairListRows, AnEmptyListIsTheOrdinaryTrucksMenu) {
    const std::vector<TargetRow> none;
    MenuInput in;
    in.subject = MenuSubject::ServiceTruck;
    in.repair_list = &none;
    EXPECT_EQ(menu_rows(in).front().key, "SPACE");
}

// ------------------------------------------------------------------------------ the leaders

namespace {

constexpr Extent kFrame{800, 450};

struct Watch {
    sim::Sim sim;
    SceneOptions options;
    UnitId near_one;
    UnitId far_one;
};

[[nodiscard]] Watch watch() {
    Watch w{};
    w.sim = make({{UnitKind::Tank, Side::Player, 50, 50},
                  {UnitKind::Tank, Side::Player, 50, 62, kHurt},
                  {UnitKind::Tank, Side::Player, 54, 66, kHurt}});
    w.near_one = nth(w.sim, 1);
    w.far_one = nth(w.sim, 2);
    w.options.seed = kSeed;
    w.options.radius_tiles = 20;
    w.options.extent = kFrame;
    w.options.viewer_unit = nth(w.sim, 0);
    w.options.camera = Camera{100.0F, 14.0F, 76.0F, 0.0F, -0.4F};
    w.options.show_ledger = false;
    return w;
}

[[nodiscard]] std::vector<MenuRow> list_rows(const Watch& w) {
    const std::vector<TargetRow> list{TargetRow{1, UnitKind::Tank, w.near_one, 24},
                                      TargetRow{2, UnitKind::Tank, w.far_one, 32}};
    MenuInput in;
    in.subject = MenuSubject::ServiceTruck;
    in.repair_list = &list;
    return menu_rows(in);
}

[[nodiscard]] std::vector<std::size_t> green_vertices(const Scene& scene) {
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < scene.vertices.size(); ++i) {
        if (scene.vertices.at(i).colour == kRepairLineInk) {
            found.push_back(i);
        }
    }
    return found;
}

[[nodiscard]] std::array<float, 2> pixel_of(const SceneOptions& options, const SceneVertex& v) {
    const Projected p
        = project(options.camera, options.extent, v.position[0], v.position[1], v.position[2]);
    return {p.x, p.y};
}

} // namespace

TEST(RepairListLeaders, EveryRowDrawsAGreenLineEndingOnItsOwnAsset) {
    Watch w = watch();
    const std::vector<MenuRow> rows = list_rows(w);
    w.options.show_menu = true;
    w.options.menu = &rows;
    const Scene scene = build_scene(w.sim, w.options);

    const std::vector<std::size_t> at = green_vertices(scene);
    // Two assets, each a quad (6 vertices) and a dot (a whole number of triangles).
    ASSERT_GT(at.size(), 2U * 6U);
    // The first line's quad is the first six green vertices; its far edge is b and c.
    const std::array<float, 2> b = pixel_of(w.options, scene.vertices.at(at.at(1)));
    const std::array<float, 2> c = pixel_of(w.options, scene.vertices.at(at.at(2)));
    const std::array<float, 2> end{(b.at(0) + c.at(0)) * 0.5F, (b.at(1) + c.at(1)) * 0.5F};
    const Projected first = attack_point(w.options, *w.sim.find(w.near_one));
    EXPECT_NEAR(end.at(0), first.x, 0.05F);
    EXPECT_NEAR(end.at(1), first.y, 0.05F);

    // The second asset's quad follows the first's dot: find a green triangle centred on it.
    const Projected second = attack_point(w.options, *w.sim.find(w.far_one));
    bool centred_on_second = false;
    for (std::size_t i = 6; i + 2 < at.size(); i += 3) {
        const std::array<float, 2> centre = pixel_of(w.options, scene.vertices.at(at.at(i)));
        centred_on_second = centred_on_second
                            || (std::abs(centre.at(0) - second.x) < 0.5F
                                && std::abs(centre.at(1) - second.y) < 0.5F);
    }
    EXPECT_TRUE(centred_on_second) << "a dot sits on the second row's asset too";
}

TEST(RepairListLeaders, ALineLeavesTheRowItBelongsToPastItsMetres) {
    Watch w = watch();
    const std::vector<MenuRow> rows = list_rows(w);
    w.options.show_menu = true;
    w.options.menu = &rows;
    const Scene scene = build_scene(w.sim, w.options);
    const std::vector<std::size_t> at = green_vertices(scene);
    ASSERT_GT(at.size(), 6U);

    const float px = static_cast<float>(kFrame.height) / 720.0F;
    const float cell = 2.0F * px; // the menu's layout cell, as the scene lays it out
    const MenuLayout layout
        = menu_layout(rows, 6.0F * px, protekt::game::kMenuTopPixels * px, cell);
    const std::array<float, 2> origin = row_line_origin(layout, 1, rows.at(1).right.size(), cell);
    const std::array<float, 2> a = pixel_of(w.options, scene.vertices.at(at.at(0)));
    const std::array<float, 2> d = pixel_of(w.options, scene.vertices.at(at.at(5)));
    EXPECT_NEAR((a.at(0) + d.at(0)) * 0.5F, origin.at(0), 0.05F);
    EXPECT_NEAR((a.at(1) + d.at(1)) * 0.5F, origin.at(1), 0.05F);
    EXPECT_GT(origin.at(0), layout.rows.at(1).right_left) << "clear of the metres it leaves";
}

TEST(RepairListLeaders, TheOrdinaryTrucksMenuDrawsNoGreenAtAll) {
    Watch w = watch();
    MenuInput in;
    in.subject = MenuSubject::ServiceTruck;
    const std::vector<MenuRow> rows = menu_rows(in);
    w.options.show_menu = true;
    w.options.menu = &rows;
    EXPECT_TRUE(green_vertices(build_scene(w.sim, w.options)).empty());
}

TEST(RepairListLeaders, AnAssetThatIsNotInTheSimDrawsNothing) {
    Watch w = watch();
    std::vector<MenuRow> rows = list_rows(w);
    rows.at(1).unit = UnitId{999}; // not in the sim
    rows.at(2).unit = UnitId{};
    w.options.show_menu = true;
    w.options.menu = &rows;
    EXPECT_TRUE(green_vertices(build_scene(w.sim, w.options)).empty());
}

// ------------------------------------------------------------------------ G123: the attack list

namespace {

[[nodiscard]] std::vector<std::size_t> vertices_inked(const Scene& scene,
                                                      const std::array<float, 3>& ink) {
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < scene.vertices.size(); ++i) {
        if (scene.vertices.at(i).colour == ink) {
            found.push_back(i);
        }
    }
    return found;
}

/// The watch with a hostile tank in front of the camera, and the attack list's rows naming it
/// (row 1) and a friend (row 2).
struct Foe {
    Watch w;
    UnitId enemy;
    std::vector<MenuRow> rows;
};

[[nodiscard]] Foe foe() {
    Foe f{};
    f.w = watch();
    f.w.sim = make({{UnitKind::Tank, Side::Player, 50, 50},
                    {UnitKind::Tank, Side::Player, 50, 62, kHurt},
                    {UnitKind::Tank, Side::Enemy, 54, 66}});
    f.w.near_one = nth(f.w.sim, 1);
    f.enemy = nth(f.w.sim, 2);
    const std::vector<TargetRow> list{TargetRow{1, UnitKind::Tank, f.enemy, 24}};
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    in.attack_list = &list;
    f.rows = menu_rows(in);
    f.w.options.show_menu = true;
    f.w.options.menu = &f.rows;
    return f;
}

} // namespace

TEST(AttackListLeaders, EveryAttackRowLeads) {
    const Foe f = foe();
    ASSERT_EQ(f.rows.size(), 2U);
    EXPECT_TRUE(f.rows.at(1).leads) << "the attack list is no longer the one list that does not";
}

TEST(AttackListLeaders, ARedLineLeavesTheRowAndEndsOnTheTarget) {
    const Foe f = foe();
    const Scene scene = build_scene(f.w.sim, f.w.options);
    const std::vector<std::size_t> red = vertices_inked(scene, kAttackLineInk);
    ASSERT_GE(red.size(), 6U);
    const float px = static_cast<float>(kFrame.height) / 720.0F;
    const float cell = 2.0F * px;
    const MenuLayout layout
        = menu_layout(f.rows, 6.0F * px, protekt::game::kMenuTopPixels * px, cell);
    const std::array<float, 2> origin = row_line_origin(layout, 1, f.rows.at(1).right.size(), cell);
    const std::array<float, 2> a = pixel_of(f.w.options, scene.vertices.at(red.at(0)));
    const std::array<float, 2> d = pixel_of(f.w.options, scene.vertices.at(red.at(5)));
    EXPECT_NEAR((a.at(0) + d.at(0)) * 0.5F, origin.at(0), 0.05F);
    EXPECT_NEAR((a.at(1) + d.at(1)) * 0.5F, origin.at(1), 0.05F);
    const std::array<float, 2> b = pixel_of(f.w.options, scene.vertices.at(red.at(1)));
    const std::array<float, 2> c = pixel_of(f.w.options, scene.vertices.at(red.at(2)));
    const Projected target = attack_point(f.w.options, *f.w.sim.find(f.enemy));
    EXPECT_NEAR((b.at(0) + c.at(0)) * 0.5F, target.x, 0.05F);
    EXPECT_NEAR((b.at(1) + c.at(1)) * 0.5F, target.y, 0.05F);
    EXPECT_TRUE(vertices_inked(scene, kRepairLineInk).empty()) << "a hostile is never green";
}

TEST(AttackListLeaders, AFriendInTheSameListKeepsTheGreen) {
    Foe f = foe();
    MenuRow friendly = f.rows.at(1);
    friendly.unit = f.w.near_one;
    f.rows.push_back(friendly);
    const Scene scene = build_scene(f.w.sim, f.w.options);
    EXPECT_FALSE(vertices_inked(scene, kAttackLineInk).empty());
    EXPECT_FALSE(vertices_inked(scene, kRepairLineInk).empty());
}

TEST(AttackListLeaders, NoRedOnceTheListIsClosed) {
    Foe f = foe();
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    f.rows = menu_rows(in);
    EXPECT_TRUE(vertices_inked(build_scene(f.w.sim, f.w.options), kAttackLineInk).empty());
}

TEST(AttackListLeaders, TheSelectionsAmberLeaderIsGoneWhileTheListIsOpenAndBackAfter) {
    Foe f = foe();
    const std::vector<UnitId> selected{nth(f.w.sim, 1)};
    const std::size_t open
        = vertices_inked(build_scene(f.w.sim, f.w.options, selected), kLedgerInk).size();
    const std::size_t without
        = vertices_inked(build_scene(f.w.sim, f.w.options, {}), kLedgerInk).size();
    EXPECT_EQ(open, without) << "a selection adds no amber dot or run under the attack list";
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    f.rows = menu_rows(in);
    f.rows.push_back(MenuRow{kRowKeyTab, std::string{"Go"}, true, MenuDim::None});
    const std::size_t closed
        = vertices_inked(build_scene(f.w.sim, f.w.options, selected), kLedgerInk).size();
    const std::size_t closed_none
        = vertices_inked(build_scene(f.w.sim, f.w.options, {}), kLedgerInk).size();
    EXPECT_GT(closed, closed_none) << "the ordinary menu still leads to the selected unit";
}

// ------------------------------------------------------------------------------ G130: the nav list

namespace {

constexpr std::array<float, 3> kNavYellow{1.0F, 1.0F, 0.0F};

/// The watch, two PLAIN marks (green on the map, so the only yellow in a frame is a leader), and
/// the nav list's rows over them. Mark 1 is in front of the camera, mark 2 is too.
struct Beacons {
    Watch w;
    NavMarks marks;
    std::vector<NavRow> list;
    std::vector<MenuRow> rows;
    std::vector<UnitId> selected;
};

void open_nav_list(Beacons& b) {
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    in.nav_list = &b.list;
    b.rows = menu_rows(in);
    b.w.options.show_menu = true;
    b.w.options.menu = &b.rows;
    b.w.options.nav_marks = &b.marks;
}

[[nodiscard]] Beacons beacons(int second_tile_y = 64) {
    Beacons b{};
    b.w = watch();
    b.marks.place(52, 66);
    b.marks.place(46, second_tile_y);
    b.list = {NavRow{1, 24}, NavRow{2, 30}};
    b.selected = {b.w.near_one};
    open_nav_list(b);
    return b;
}

[[nodiscard]] std::array<float, 2> mark_pixel(const Beacons& b, int tile_x, int tile_y) {
    const float x = static_cast<float>(tile_x) + 0.5F;
    const float y = static_cast<float>(tile_y) + 0.5F;
    const Projected p = project(b.w.options.camera, b.w.options.extent, x * kMetresPerTile,
                                ground_metres(b.w.options.seed, x, y), y * kMetresPerTile);
    return {p.x, p.y};
}

} // namespace

TEST(NavListLeaders, EveryNavRowNamesItsMarkAndKeepsItsDistance) {
    const Beacons b = beacons();
    ASSERT_EQ(b.rows.size(), 3U);
    EXPECT_EQ(b.rows.at(0).mark, -1);
    EXPECT_EQ(b.rows.at(1).mark, 0);
    EXPECT_EQ(b.rows.at(2).mark, 1);
    EXPECT_EQ(b.rows.at(1).right, "24m");
    EXPECT_EQ(b.rows.at(2).right, "30m");
    EXPECT_FALSE(b.rows.at(1).unit.valid()) << "a mark is no unit";
}

TEST(NavListLeaders, AYellowLineLeavesEachRowAndEndsOnItsMark) {
    const Beacons b = beacons();
    const Scene scene = build_scene(b.w.sim, b.w.options);
    const std::vector<std::size_t> at = vertices_inked(scene, kNavYellow);
    ASSERT_GE(at.size(), 12U) << "two quads and two dots";
    const float px = static_cast<float>(kFrame.height) / 720.0F;
    const float cell = 2.0F * px;
    const MenuLayout layout
        = menu_layout(b.rows, 6.0F * px, protekt::game::kMenuTopPixels * px, cell);
    const std::array<float, 2> origin = row_line_origin(layout, 1, b.rows.at(1).right.size(), cell);
    const auto pixel
        = [&](std::size_t i) { return pixel_of(b.w.options, scene.vertices.at(at.at(i))); };
    EXPECT_NEAR((pixel(0).at(0) + pixel(5).at(0)) * 0.5F, origin.at(0), 0.05F);
    EXPECT_NEAR((pixel(0).at(1) + pixel(5).at(1)) * 0.5F, origin.at(1), 0.05F);
    const std::array<float, 2> end = mark_pixel(b, 52, 66);
    EXPECT_NEAR((pixel(1).at(0) + pixel(2).at(0)) * 0.5F, end.at(0), 0.05F);
    EXPECT_NEAR((pixel(1).at(1) + pixel(2).at(1)) * 0.5F, end.at(1), 0.05F);
    // The second row's mark has a dot centred on it.
    const std::array<float, 2> second = mark_pixel(b, 46, 64);
    bool dotted = false;
    for (std::size_t i = 6; i < at.size(); ++i) {
        dotted = dotted
                 || (std::abs(pixel(i).at(0) - second.at(0)) < 0.5F
                     && std::abs(pixel(i).at(1) - second.at(1)) < 0.5F);
    }
    EXPECT_TRUE(dotted);
}

TEST(NavListLeaders, TheInkIsTheNavYellowAndNeitherTheAttackRedNorTheRepairGreen) {
    const Beacons b = beacons();
    const Scene scene = build_scene(b.w.sim, b.w.options);
    EXPECT_FALSE(vertices_inked(scene, kNavYellow).empty());
    EXPECT_TRUE(vertices_inked(scene, kAttackLineInk).empty());
    EXPECT_TRUE(vertices_inked(scene, kRepairLineInk).empty());
}

TEST(NavListLeaders, TheSelectionsLeadersStepAsideWhileTheListIsOpenAndComeBack) {
    Beacons b = beacons();
    const std::size_t open
        = vertices_inked(build_scene(b.w.sim, b.w.options, b.selected), kLedgerInk).size();
    const std::size_t none
        = vertices_inked(build_scene(b.w.sim, b.w.options, {}), kLedgerInk).size();
    EXPECT_EQ(open, none) << "a selection adds no amber run or dot under the nav list";
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    b.rows = menu_rows(in);
    b.rows.push_back(MenuRow{kRowKeyTab, std::string{"Go"}, true, MenuDim::None});
    const std::size_t closed
        = vertices_inked(build_scene(b.w.sim, b.w.options, b.selected), kLedgerInk).size();
    const std::size_t closed_none
        = vertices_inked(build_scene(b.w.sim, b.w.options, {}), kLedgerInk).size();
    EXPECT_GT(closed, closed_none);
}

TEST(NavListLeaders, AMarkBehindTheCameraLeadsToItsRadarPlus) {
    Beacons b = beacons(30); // tile y 30 is 46 m behind a camera at z = 76 m
    const Scene scene = build_scene(b.w.sim, b.w.options);
    const RadarPanel panel = radar_panel(b.w.options.extent);
    const std::vector<RadarNav> navs = radar_nav_marks(
        b.w.sim.units(), b.w.options.viewer_unit, b.marks.marks(), b.w.options.camera.yaw, panel,
        viewer_radar_radius(b.w.sim, b.w.options.viewer_unit));
    const auto plus
        = std::find_if(navs.begin(), navs.end(), [](const RadarNav& n) { return n.slot == 1; });
    ASSERT_NE(plus, navs.end()) << "the radar draws the behind mark";
    bool ends_there = false;
    const std::vector<std::size_t> at = vertices_inked(scene, kNavYellow);
    for (const std::size_t i : at) {
        const std::array<float, 2> p = pixel_of(b.w.options, scene.vertices.at(i));
        ends_there = ends_there
                     || (std::abs(p.at(0) - (panel.x + plus->px)) < 0.5F
                         && std::abs(p.at(1) - (panel.y + plus->py)) < 0.5F);
    }
    EXPECT_TRUE(ends_there);
}

TEST(NavListLeaders, AMarkTheListNamesButNoSlotHoldsDrawsNothing) {
    Beacons b = beacons();
    b.list = {NavRow{9, 5}}; // slot 8 holds no mark
    open_nav_list(b);
    EXPECT_TRUE(vertices_inked(build_scene(b.w.sim, b.w.options), kNavYellow).empty());
}

} // namespace protekt::game
