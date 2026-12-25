// G126: A STANCE HE CAN SET -- the seven postures as a menu row, and `flee_on` beside them.
//
// The brief's acceptance: he selects a tank, picks 4 LEASH from the menu, watches it chase and
// come back, and can put a scavenger on HUNT and see that it is on HUNT without opening the menu
// again. One test per rule, so a red names the rule that broke:
//
//  * the row names the CURRENT posture, and the panel the seven numbers in the brief's order;
//  * a choice applies to EVERY unit of a mixed selection, and the row said MIXED before it;
//  * `flee_on` choices set 10 / 25 / 50 / 75 / 100, and (G148) NEVER, which is 0;
//  * the DRIVEN unit keeps its keyboard: no order for it, its posture untouched;
//  * the menu's setter IS the file's (`sim::take_posture`): asserted on the values the sim reads
//    (`Unit::posture`, its post, its leg, `flee_on`), never on the menu's label;
//  * `8` collides with no key any menu already draws.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "level_ground.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/posture.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"
#include "protekt/world/ground.hpp"

namespace protekt::game {
namespace {

using input::InputFrame;
using input::KeyEvent;
using sim::Posture;
using sim::Side;
using sim::UnitId;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;

[[nodiscard]] sim::Spawn spawn(UnitKind kind, Side side, int x, int y,
                               Posture posture = Posture::Stand, bool written = false) {
    sim::Spawn s{kind, side, x, y};
    s.posture = posture;
    s.posture_written = written;
    return s;
}

/// The rig: the tank he drives, two tanks of his on DIFFERENT postures (HUNT and STAND, so a
/// selection of both is mixed), a scavenger, and an enemy far out of everyone's radar.
struct Rig {
    sim::Sim sim;
    SceneOptions options;
    RowState row;
    UnitId driven;
    UnitId hunter;
    UnitId stander;
    UnitId scav;
    UnitId enemy;
};

[[nodiscard]] Rig make_rig() {
    Rig r{};
    sim::Scenario scenario;
    scenario.seed = kSeed;
    scenario.spawns = {spawn(UnitKind::Tank, Side::Player, 30, 40),
                       spawn(UnitKind::Tank, Side::Player, 34, 40, Posture::Hunt, true),
                       spawn(UnitKind::Tank, Side::Player, 38, 40),
                       spawn(UnitKind::Scavenger, Side::Player, 42, 40),
                       spawn(UnitKind::Tank, Side::Enemy, 200, 200)};
    r.sim = sim::Sim::create(scenario);
    const auto& units = r.sim.units();
    r.driven = units[0].id;
    r.hunter = units[1].id;
    r.stander = units[2].id;
    r.scav = units[3].id;
    r.enemy = units[4].id;
    r.sim.enqueue(sim::Order{r.driven, sim::orders::TakeControl{}});
    r.sim.step();
    r.options.seed = kSeed;
    r.options.driven_unit = r.driven;
    r.options.viewer_unit = r.driven;
    r.options.row = &r.row;
    return r;
}

[[nodiscard]] InputFrame key_frame(std::int32_t scancode) {
    InputFrame frame{};
    frame.keys.push_back(KeyEvent{scancode, true, false});
    return frame;
}

[[nodiscard]] std::int32_t digit_key(int digit) {
    return digit == 0 ? input::kKey1 + 9 : input::kKey1 + digit - 1;
}

/// Select exactly `ids` the way he does: they are put under F1 and F1 is pressed.
[[nodiscard]] Interaction select(Rig& r, std::vector<UnitId> ids) {
    r.row.slots.at(kRowFirstGroup).units = std::move(ids);
    Interaction player{r.driven};
    player.handle(key_frame(input::kKeyF1), r.sim, r.options);
    return player;
}

void press(Interaction& player, Rig& r, int digit) {
    player.handle(key_frame(digit_key(digit)), r.sim, r.options);
}

/// Hand what the player asked for to the sim and run one tick, so the sim has applied it.
void apply(Interaction& player, Rig& r) {
    for (const sim::Order& order : player.take_orders()) {
        r.sim.enqueue(order);
    }
    r.sim.step();
}

[[nodiscard]] const sim::Unit& unit_of(const Rig& r, UnitId id) { return *r.sim.find(id); }

[[nodiscard]] MenuInput vehicle_input(const Rig& r, std::span<const UnitId> selected) {
    MenuInput in;
    in.subject = menu_subject_of(r.sim, selected);
    in.group = selected.size() > 1;
    in.stance = stance_summary(r.sim, selected, r.driven);
    return in;
}

[[nodiscard]] const MenuRow* row_for(const std::vector<MenuRow>& rows, std::string_view key) {
    for (const MenuRow& row : rows) {
        if (!row.heading && row.key == key) {
            return &row;
        }
    }
    return nullptr;
}

// ---- 1. THE ROW NAMES THE CURRENT POSTURE, THE PANEL THE SEVEN NUMBERS ----------------------

TEST(StanceMenu, TheRowNamesTheUnitsCurrentPosture) {
    Rig r = make_rig();
    const std::vector<UnitId> one{r.hunter};
    const std::vector<MenuRow> rows = menu_rows(vehicle_input(r, one));
    const MenuRow* stance = row_for(rows, kStanceKey);
    ASSERT_NE(stance, nullptr) << "a selected tank's menu has no `8` row";
    EXPECT_EQ(stance->verb, kVerbStance);
    EXPECT_EQ(stance->right, "HUNT") << "the row must say what the unit is on now";
    EXPECT_TRUE(stance->enabled);

    const std::vector<UnitId> other{r.stander};
    const std::vector<MenuRow> plain = menu_rows(vehicle_input(r, other));
    ASSERT_NE(row_for(plain, kStanceKey), nullptr);
    EXPECT_EQ(row_for(plain, kStanceKey)->right, "STAND") << "the default is a posture too";
}

TEST(StanceMenu, ThePanelIsTheSevenPosturesInTheBriefsOrderThenFleeOn) {
    Rig r = make_rig();
    const std::vector<UnitId> one{r.hunter};
    MenuInput in = vehicle_input(r, one);
    in.stance_panel = true;
    const std::vector<MenuRow> rows = menu_rows(in);
    const std::vector<std::pair<std::string_view, std::string_view>> want{
        {"1", "STAND"},     {"2", "SEEK"},   {"3", "HUNT"},     {"4", "LEASH"},
        {"5", "RETALIATE"}, {"6", "DEFEND"}, {"7", "WITHDRAW"}, {"8", kVerbFleeOn}};
    for (const auto& [key, verb] : want) {
        const MenuRow* row = row_for(rows, key);
        ASSERT_NE(row, nullptr) << "no row on " << key;
        EXPECT_EQ(row->verb, verb) << "key " << key;
        EXPECT_TRUE(row->enabled) << "key " << key;
    }
    EXPECT_EQ(rows.front().key, kRowKeyTab) << "the panel's way out comes first, as every panel's";
    EXPECT_EQ(row_for(rows, "3")->right, kStanceNow) << "HUNT is the one it is on";
    EXPECT_TRUE(row_for(rows, "4")->right.empty()) << "LEASH is not";
    EXPECT_EQ(row_for(rows, "8")->right, "25%") << "flee_on reads its value: the default, 25";
    EXPECT_EQ(row_for(rows, "9"), nullptr);
    EXPECT_EQ(row_for(rows, "0"), nullptr);
}

TEST(StanceMenu, TheNumbersSendTheLadderTheyName) {
    // Every digit, its posture: what the sim reads after the press, not the row's label.
    for (int digit = 1; digit <= static_cast<int>(kStanceLadder.size()); ++digit) {
        Rig r = make_rig();
        Interaction player = select(r, {r.stander});
        press(player, r, 8);
        ASSERT_TRUE(player.stance_armed()) << "`8` did not open the stance panel";
        press(player, r, digit);
        apply(player, r);
        EXPECT_EQ(unit_of(r, r.stander).posture,
                  kStanceLadder.at(static_cast<std::size_t>(digit - 1)))
            << "digit " << digit;
        EXPECT_FALSE(player.stance_armed()) << "a choice closes the panel";
        EXPECT_FALSE(player.selection().empty())
            << "a stance is a setting, not an errand: the unit stays selected";
    }
}

// ---- 2. A MIXED SELECTION: SAID, THEN SET FOR EVERY UNIT ------------------------------------

TEST(StanceMenu, AMixedSelectionSaysSoAndEveryUnitTakesTheChoice) {
    Rig r = make_rig();
    const std::vector<UnitId> both{r.hunter, r.stander};
    const std::vector<MenuRow> rows = menu_rows(vehicle_input(r, both));
    ASSERT_NE(row_for(rows, kStanceKey), nullptr);
    EXPECT_EQ(row_for(rows, kStanceKey)->right, kStanceMixed)
        << "a menu that silently names one unit's posture for two is a menu that lies";
    MenuInput panel_in = vehicle_input(r, both);
    panel_in.stance_panel = true;
    const std::vector<MenuRow> panel = menu_rows(panel_in);
    EXPECT_EQ(row_for(panel, "1")->right, "1") << "one of the two stands";
    EXPECT_EQ(row_for(panel, "3")->right, "1") << "one of the two hunts";

    Interaction player = select(r, both);
    press(player, r, 8);
    press(player, r, 4); // LEASH
    EXPECT_NE(player.message().find('2'), std::string_view::npos)
        << "the press says how many it set: " << player.message();
    apply(player, r);
    EXPECT_EQ(unit_of(r, r.hunter).posture, Posture::Leash);
    EXPECT_EQ(unit_of(r, r.stander).posture, Posture::Leash);
    const std::vector<MenuRow> after = menu_rows(vehicle_input(r, both));
    EXPECT_EQ(row_for(after, kStanceKey)->right, "LEASH") << "no longer mixed";
}

// ---- 3. FLEE ON ------------------------------------------------------------------------------

TEST(StanceMenu, FleeOnChoicesSetTenTwentyFiveFiftySeventyFiveAHundredAndNever) {
    // NEVER (G148) came last, on 6, so the five numbers he knew kept their keys.
    const std::array<int, 6> want{10, 25, 50, 75, 100, 0};
    for (int digit = 1; digit <= 6; ++digit) {
        Rig r = make_rig();
        Interaction player = select(r, {r.hunter, r.stander});
        press(player, r, 8);
        press(player, r, 8);
        ASSERT_TRUE(player.flee_armed()) << "the stance panel's `8` did not open FLEE ON";
        press(player, r, digit);
        apply(player, r);
        const int expect = want.at(static_cast<std::size_t>(digit - 1));
        EXPECT_EQ(unit_of(r, r.hunter).flee_on, expect) << "digit " << digit;
        EXPECT_EQ(unit_of(r, r.stander).flee_on, expect) << "digit " << digit;
        EXPECT_EQ(unit_of(r, r.hunter).posture, Posture::Hunt) << "flee_on leaves the posture";
        EXPECT_FALSE(player.flee_armed());
    }
}

TEST(StanceMenu, TheFleePanelShowsTheCurrentValue) {
    Rig r = make_rig();
    const std::vector<UnitId> one{r.hunter};
    MenuInput in = vehicle_input(r, one);
    in.flee_panel = true;
    const std::vector<MenuRow> rows = menu_rows(in);
    const std::vector<std::pair<std::string_view, std::string_view>> want{
        {"1", "10%"}, {"2", "25%"}, {"3", "50%"}, {"4", "75%"}, {"5", "100%"}, {"6", "NEVER"}};
    for (const auto& [key, verb] : want) {
        ASSERT_NE(row_for(rows, key), nullptr) << key;
        EXPECT_EQ(row_for(rows, key)->verb, verb);
    }
    EXPECT_EQ(row_for(rows, "2")->right, kStanceNow) << "25 is the default";
    EXPECT_EQ(row_for(rows, "7"), nullptr);
}

TEST(StanceMenu, NeverReadsNeverEverywhereAndNeverNoughtPerCent) {
    // G148: the notice, the stance panel's `8 Flee On` and the FLEE ON panel's own row.
    Rig r = make_rig();
    const std::vector<UnitId> one{r.hunter};
    Interaction player = select(r, one);
    press(player, r, 8);
    press(player, r, 8);
    press(player, r, 6);
    EXPECT_EQ(player.message(), "FLEE ON NEVER: 1 unit.");
    apply(player, r);
    ASSERT_EQ(unit_of(r, r.hunter).flee_on, 0) << "the sim refused it";
    MenuInput in = vehicle_input(r, one);
    in.stance_panel = true;
    const std::vector<MenuRow> stance = menu_rows(in);
    EXPECT_EQ(row_for(stance, "8")->right, "NEVER");
    in.stance_panel = false;
    in.flee_panel = true;
    const std::vector<MenuRow> flee = menu_rows(in);
    ASSERT_NE(row_for(flee, "6"), nullptr);
    EXPECT_EQ(row_for(flee, "6")->right, kStanceNow);
    for (const std::vector<MenuRow>* rows : {&stance, &flee}) {
        for (const MenuRow& row : *rows) {
            EXPECT_NE(row.verb, "0%");
            EXPECT_NE(row.right, "0%");
        }
    }
    // The numbers still read as numbers, in the notice too.
    press(player, r, 8);
    press(player, r, 8);
    press(player, r, 2);
    EXPECT_EQ(player.message(), "FLEE ON 25%: 1 unit.");
}

// ---- 4. THE DRIVEN UNIT KEEPS ITS KEYBOARD ---------------------------------------------------

TEST(StanceMenu, TheDrivenUnitIsNeverSetAndNeverCounted) {
    Rig r = make_rig();
    Interaction player = select(r, {r.driven, r.stander});
    press(player, r, 8);
    press(player, r, 3); // HUNT
    const std::vector<sim::Order> orders = player.take_orders();
    ASSERT_EQ(orders.size(), 1U) << "one order, for the tank he is not driving";
    EXPECT_EQ(orders.front().unit, r.stander);
    for (const sim::Order& order : orders) {
        r.sim.enqueue(order);
    }
    r.sim.step();
    EXPECT_EQ(unit_of(r, r.driven).posture, Posture::Stand) << "his own hull took a stance";
    EXPECT_EQ(stance_summary(r.sim, std::vector<UnitId>{r.driven}, r.driven).units, 0);
}

TEST(StanceMenu, ADrivenOnlySelectionDimsTheRowAndRefusesIt) {
    Rig r = make_rig();
    const std::vector<UnitId> his{r.driven};
    MenuInput in = vehicle_input(r, his);
    in.subject = MenuSubject::Vehicle;
    const std::vector<MenuRow> rows = menu_rows(in);
    ASSERT_NE(row_for(rows, kStanceKey), nullptr);
    EXPECT_FALSE(row_for(rows, kStanceKey)->enabled);
    EXPECT_EQ(row_for(rows, kStanceKey)->reason, MenuDim::DoesNotApply);
    Interaction player = select(r, {r.driven});
    press(player, r, 8);
    EXPECT_FALSE(player.stance_armed());
    EXPECT_TRUE(player.take_orders().empty());
}

// ---- 5. THE SETTER IS THE FILE'S ------------------------------------------------------------

TEST(StanceMenu, TheMenusPostureIsTheFilesPostureField_ForField) {
    // A tank the FILE put on LEASH, and a tank put on LEASH from the MENU, standing on the same
    // tile in two otherwise identical battles: every field the sim's posture step reads agrees.
    sim::Scenario filed;
    filed.seed = kSeed;
    filed.spawns = {spawn(UnitKind::Tank, Side::Player, 30, 40),
                    spawn(UnitKind::Tank, Side::Player, 34, 40, Posture::Leash, true),
                    spawn(UnitKind::Tank, Side::Enemy, 200, 200)};
    sim::Sim file_sim = sim::Sim::create(filed);
    file_sim.step();

    Rig r = make_rig(); // its stander is a STAND tank at (38, 40); move the file's to match
    filed.spawns.at(1).tile_x = 38;
    file_sim = sim::Sim::create(filed);
    file_sim.step();
    file_sim.step();
    Interaction player = select(r, {r.stander});
    press(player, r, 8);
    press(player, r, 4);
    apply(player, r);

    const sim::Unit& by_file = file_sim.units().at(1);
    const sim::Unit& by_menu = unit_of(r, r.stander);
    ASSERT_EQ(by_file.x, by_menu.x);
    ASSERT_EQ(by_file.y, by_menu.y);
    EXPECT_EQ(by_file.posture, by_menu.posture);
    EXPECT_EQ(by_file.posture_written, by_menu.posture_written);
    EXPECT_EQ(by_file.post, by_menu.post);
    EXPECT_EQ(by_file.post_x, by_menu.post_x);
    EXPECT_EQ(by_file.post_y, by_menu.post_y);
    EXPECT_EQ(by_file.posture_leg, by_menu.posture_leg);
    EXPECT_EQ(by_menu.post, sim::PostKind::Place) << "LEASH is posted where it stands";
}

TEST(StanceMenu, TheMenusFleeOnIsTheFilesFleeOn) {
    sim::Unit a{};
    sim::Unit b{};
    sim::take_flee_on(a, 50);
    sim::Scenario filed;
    filed.seed = kSeed;
    sim::Spawn s = spawn(UnitKind::Tank, Side::Player, 34, 40);
    s.flee_on = 50;
    filed.spawns = {s};
    const sim::Sim file_sim = sim::Sim::create(filed);
    b = file_sim.units().at(0);
    EXPECT_EQ(a.flee_on, b.flee_on);
    sim::take_flee_on(a, 0);
    EXPECT_EQ(a.flee_on, sim::kMinFleeOn) << "the setter keeps the file's range";
    sim::take_flee_on(a, 250);
    EXPECT_EQ(a.flee_on, sim::kMaxFleeOn);
}

TEST(StanceMenu, AnOrderedTankAnswersToTheMenusPostureOnceItsOrderIsDone) {
    // A tank he moved is the order's for good (G124) -- unless he then gives it a stance: the
    // menu's choice is his latest word, so the leg is free again.
    Rig r = make_rig();
    r.sim.enqueue(sim::Order{r.hunter, sim::orders::Stop{}});
    r.sim.step();
    ASSERT_EQ(unit_of(r, r.hunter).posture_leg, sim::PostureLeg::Ordered);
    Interaction player = select(r, {r.hunter});
    press(player, r, 8);
    press(player, r, 2); // SEEK
    apply(player, r);
    EXPECT_EQ(unit_of(r, r.hunter).posture, Posture::Seek);
    EXPECT_EQ(unit_of(r, r.hunter).posture_leg, sim::PostureLeg::Free);
    EXPECT_EQ(unit_of(r, r.hunter).post, sim::PostKind::Place) << "posted where it stood";
}

TEST(StanceMenu, ATankPutOnLeashFromTheMenuChasesAndComesBack) {
    // His acceptance, the first half, on G125's own leash rig (level ground, an intruder 16 tiles
    // out -- inside the leash's 20, beyond the gun's 12 -- driving away east): the tank is put on
    // LEASH FROM THE MENU, chases, turns back at the leash and comes home. The same rig left on
    // STAND never leaves its tile.
    const world::ScopedGround level(testing::level_ground());
    constexpr int kRow = 128;
    for (const bool leash : {false, true}) {
        sim::Scenario scenario;
        scenario.seed = kSeed;
        scenario.spawns = {spawn(UnitKind::Tank, Side::Player, 20, kRow),
                           spawn(UnitKind::Tank, Side::Player, 60, kRow),
                           spawn(UnitKind::Scavenger, Side::Enemy, 76, kRow)};
        Rig r{};
        r.sim = sim::Sim::create(scenario);
        r.driven = r.sim.units().at(0).id;
        r.stander = r.sim.units().at(1).id;
        const UnitId prey = r.sim.units().at(2).id;
        r.sim.enqueue(sim::Order{r.driven, sim::orders::TakeControl{}});
        r.sim.enqueue(sim::Order{
            prey, sim::orders::MoveTo{sim::Fixed::from_int(220), sim::Fixed::from_int(kRow)}});
        r.options.row = &r.row;
        Interaction player = select(r, {r.stander});
        if (leash) {
            press(player, r, 8);
            press(player, r, 4);
        }
        apply(player, r);
        const sim::Unit& posted = unit_of(r, r.stander);
        const std::int64_t post_x = posted.x.raw;
        std::int64_t furthest = 0;
        bool turned = false;
        for (int tick = 0; tick < 1800; ++tick) {
            r.sim.step();
            const sim::Unit& tank = unit_of(r, r.stander);
            furthest = std::max(furthest, std::abs(tank.x.raw - post_x));
            turned = turned || tank.posture_leg == sim::PostureLeg::Return;
        }
        const sim::Unit& home = unit_of(r, r.stander);
        if (leash) {
            EXPECT_EQ(home.posture, Posture::Leash);
            EXPECT_GT(furthest, 4 * sim::Fixed::kOne) << "it never chased";
            EXPECT_TRUE(turned) << "it never turned back";
            EXPECT_LE(furthest, home.leash_raw) << "it crossed the leash";
            EXPECT_LE(std::abs(home.x.raw - post_x), sim::Fixed::kOne) << "it did not come home";
        } else {
            EXPECT_EQ(furthest, 0) << "a STAND tank walked";
        }
    }
}

// ---- 6. A SCAVENGER ON HUNT, SEEN WITHOUT THE MENU -------------------------------------------

TEST(StanceMenu, AScavengerOnHuntSaysSoOverItsHead) {
    Rig r = make_rig();
    EXPECT_TRUE(posture_readout(unit_of(r, r.scav), Side::Player).empty())
        << "a STAND unit wears no word: every battle without a stance draws as it did";
    Interaction player = select(r, {r.scav});
    press(player, r, 8);
    press(player, r, 3); // HUNT
    apply(player, r);
    EXPECT_EQ(unit_of(r, r.scav).posture, Posture::Hunt);
    EXPECT_TRUE(unit_of(r, r.scav).posture_written)
        << "chosen for it: the posted-scavenger default no longer applies (bait)";
    EXPECT_EQ(posture_readout(unit_of(r, r.scav), Side::Player), "HUNT");
    EXPECT_TRUE(posture_readout(unit_of(r, r.hunter), Side::Enemy).empty())
        << "the enemy's posture is not his to read, and his is not theirs";
}

TEST(StanceMenu, APostedScavengerReadsTheWithdrawItWillDo) {
    // The G125 default: a scavenger sent to a pool with no stance of its own acts as WITHDRAW. The
    // menu and the readout name what it DOES, so he can see the default and turn it off.
    sim::Unit scav{};
    scav.kind = UnitKind::Scavenger;
    scav.side = Side::Player;
    scav.alive = true;
    scav.stance = sim::Stance::Deploy;
    EXPECT_EQ(posture_readout(scav, Side::Player), "WITHDRAW");
    scav.posture_written = true; // he chose STAND for it: bait
    EXPECT_TRUE(posture_readout(scav, Side::Player).empty());
}

// ---- 7. THE KEY COLLIDES WITH NOTHING ---------------------------------------------------------

TEST(StanceMenu, EightCollidesWithNoKeyAnyMenuAlreadyDraws) {
    MenuInput in;
    in.stance.units = 1;
    for (const MenuSubject subject :
         {MenuSubject::Recycler, MenuSubject::Harvester, MenuSubject::Deployment,
          MenuSubject::Factory, MenuSubject::Turret, MenuSubject::Vehicle,
          MenuSubject::ServiceTruck, MenuSubject::Constructor, MenuSubject::Site}) {
        in.subject = subject;
        for (const bool deployed : {false, true}) {
            for (const bool group : {false, true}) {
                in.deployed = deployed;
                in.group = group;
                for (const bool panel : {false, true}) {
                    for (const bool flee : {false, true}) {
                        in.stance_panel = panel;
                        in.flee_panel = flee;
                        const std::vector<MenuRow> rows = menu_rows(in);
                        std::multiset<std::string_view> keys;
                        for (const MenuRow& row : rows) {
                            if (!row.heading) {
                                keys.insert(row.key);
                            }
                        }
                        for (const std::string_view key : keys) {
                            EXPECT_EQ(keys.count(key), 1U)
                                << "subject " << static_cast<int>(subject) << " panel " << panel
                                << " flee " << flee << ": key " << key << " drawn twice";
                        }
                    }
                }
            }
        }
    }
}

TEST(StanceMenu, TheEightOldRowsKeepTheirKeysAndVerbsAndEightIsStance) {
    // The vehicle's eight rows (`~ 1 2 3 4 5 9 0`) are exactly as they were; `8` is the new one.
    MenuInput in;
    in.subject = MenuSubject::Vehicle;
    in.stance.units = 1;
    const std::vector<MenuRow> rows = menu_rows(in);
    const std::vector<std::pair<std::string_view, std::string_view>> want{
        {"~", kVerbSelectUnit}, {"1", kVerbFollowMe}, {"2", kVerbGoToNav},
        {"3", kVerbAttack},     {"4", kVerbHold},     {"5", kVerbPickMeUp},
        {"9", kVerbBailout},    {"0", kVerbRecycle},  {"8", kVerbStance}};
    for (const auto& [key, verb] : want) {
        ASSERT_NE(row_for(rows, key), nullptr) << key;
        EXPECT_EQ(row_for(rows, key)->verb, verb) << key;
    }
    EXPECT_EQ(row_for(rows, "6"), nullptr);
    EXPECT_EQ(row_for(rows, "7"), nullptr);
    // A producer and a site have no stance row: a stance moves a hull or nothing.
    for (const MenuSubject still : {MenuSubject::Site, MenuSubject::Deployment}) {
        in.subject = still;
        const std::vector<MenuRow> none = menu_rows(in);
        for (const MenuRow& row : none) {
            EXPECT_NE(row.verb, kVerbStance) << static_cast<int>(still);
        }
    }
}

// ---- 8. THE ORDER IS REPLAYED -----------------------------------------------------------------

TEST(StanceMenu, TheTwoOrdersRoundTripThroughTheReplayGrammar) {
    sim::Replay replay;
    replay.seed = kSeed;
    replay.commands
        = {sim::Command{3, sim::Order{UnitId{2}, sim::orders::SetPosture{Posture::Withdraw}}},
           sim::Command{4, sim::Order{UnitId{2}, sim::orders::SetFleeOn{100}}},
           sim::Command{5, sim::Order{UnitId{2}, sim::orders::SetFleeOn{0}}}};
    std::string error;
    const std::optional<sim::Replay> back = sim::parse(sim::to_text(replay), &error);
    ASSERT_TRUE(back.has_value()) << error;
    if (!back.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    const std::vector<sim::Command>& commands = back->commands;
    ASSERT_EQ(commands.size(), 3U);
    const auto* posture = std::get_if<sim::orders::SetPosture>(&commands[0].order.payload);
    ASSERT_NE(posture, nullptr);
    EXPECT_EQ(posture->posture, Posture::Withdraw);
    const auto* flee = std::get_if<sim::orders::SetFleeOn>(&commands[1].order.payload);
    ASSERT_NE(flee, nullptr);
    EXPECT_EQ(flee->per_cent, 100);
    const auto* never = std::get_if<sim::orders::SetFleeOn>(&commands[2].order.payload);
    ASSERT_NE(never, nullptr);
    EXPECT_EQ(never->per_cent, 0) << "NEVER is replayed as NEVER (G148)";
}

TEST(StanceMenu, AReplaysFleeOnBelowNoughtIsRefusedNotReadAsNever) {
    // G148: 0 is a value now, so a line saying less must not be rounded up into it.
    sim::Replay replay;
    replay.seed = kSeed;
    replay.commands = {sim::Command{0, sim::Order{UnitId{2}, sim::orders::SetFleeOn{10}}}};
    std::string text = sim::to_text(replay);
    const std::string ten = std::to_string(10 * sim::Fixed::kOne);
    ASSERT_NE(text.find(ten), std::string::npos) << text;
    text.replace(text.find(ten), ten.size(), "-" + ten);
    const std::optional<sim::Replay> back = sim::parse(text);
    ASSERT_TRUE(back.has_value());
    if (!back.has_value()) {
        return; // unreachable once the ASSERT above has passed: for the analyzer, not the test
    }
    Rig r = make_rig();
    sim::Order order = back->commands.at(0).order;
    order.unit = r.hunter;
    r.sim.enqueue(order);
    r.sim.step();
    EXPECT_EQ(unit_of(r, r.hunter).flee_on, sim::kDefaultFleeOn) << "a bad line set it";
}

TEST(StanceMenu, ATankSetToNeverFromTheMenuStandsAndFightsAtASliver) {
    // HIS ACCEPTANCE (G148): on WITHDRAW with a service bay to run to (G155), shot down from 33 of
    // 100. Left at the default it runs; with FLEE ON set to NEVER from the menu it never leaves its
    // tile and its gun goes on.
    const world::ScopedGround level(testing::level_ground());
    constexpr int kRow = 128;
    for (const bool never : {false, true}) {
        sim::Scenario scenario;
        scenario.seed = kSeed;
        scenario.spawns = {spawn(UnitKind::Tank, Side::Player, 20, 40),
                           spawn(UnitKind::Tank, Side::Player, 60, kRow, Posture::Withdraw, true),
                           spawn(UnitKind::ServiceBay, Side::Player, 20, kRow),
                           spawn(UnitKind::Tank, Side::Enemy, 70, kRow)};
        scenario.spawns.at(1).hp = 33;
        Rig r{};
        r.sim = sim::Sim::create(scenario);
        r.driven = r.sim.units().at(0).id;
        r.stander = r.sim.units().at(1).id;
        r.enemy = r.sim.units().at(3).id;
        r.sim.enqueue(sim::Order{r.driven, sim::orders::TakeControl{}});
        r.options.row = &r.row;
        if (never) {
            Interaction player = select(r, {r.stander});
            press(player, r, 8);
            press(player, r, 8);
            press(player, r, 6);
            apply(player, r);
        }
        const std::int32_t x0 = unit_of(r, r.stander).x.raw;
        int least = 100;
        bool ran = false;
        int foe_at_quarter = -1;
        for (int tick = 0; tick < 600; ++tick) {
            r.sim.step();
            const sim::Unit* tank = r.sim.find(r.stander);
            const sim::Unit* foe = r.sim.find(r.enemy);
            if (tank == nullptr || !tank->alive || foe == nullptr || !foe->alive) {
                break;
            }
            least = std::min(least, static_cast<int>(tank->hp));
            ran = ran || tank->flee || tank->x.raw != x0;
            if (foe_at_quarter < 0 && tank->hp <= 25) {
                foe_at_quarter = foe->hp;
            }
        }
        if (never) {
            EXPECT_FALSE(ran) << "set to NEVER, it ran";
            EXPECT_EQ(least, 1) << "the rig: it was never down to a sliver";
            const sim::Unit* foe = r.sim.find(r.enemy);
            EXPECT_TRUE(foe == nullptr || !foe->alive || foe->hp < foe_at_quarter)
                << "it stood, and did not fight";
        } else {
            EXPECT_TRUE(ran) << "the rig: at the default it runs";
        }
    }
}

} // namespace
} // namespace protekt::game
