// G99: THE SIDES GET THEIR OWN FORCES. `[[human.group]]` and `[[alien.group]]` are the groups of
// one side each, measured from THAT side's own base and not mirrored; `player = true` marks the
// unit the human drives. Every test asserts on what the sim itself spawns (and on the seat the app
// asks for), not on what the parser stored.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "protekt/app/scenario_toml.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using namespace protekt::sim;
using protekt::app::load_scenario_data;
using protekt::app::scenario_template;
using protekt::app::ScenarioParse;

constexpr std::uint64_t kSeed = 42;

/// One group as a table of the file; `header` says whose it is.
std::string group(const std::string& header, const std::string& kind, int count, int dx, int dy,
                  const std::string& extra = {}) {
    return header + "\nkind = \"" + kind + "\"\ncount = " + std::to_string(count)
           + "\ndx = " + std::to_string(dx) + "\ndy = " + std::to_string(dy) + "\n" + extra + "\n";
}

/// A wish is nudged onto the nearest free passable tile: the tile is within two of it.
::testing::AssertionResult near_wish(int tile, int wish) {
    if (tile >= wish - 2 && tile <= wish + 2) {
        return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << "tile " << tile << " is not within 2 of " << wish;
}

const std::vector<Spawn> spawns_of(const ScenarioParse& parse, Side side) {
    const Scenario scenario = skirmish(kSeed, parse.data);
    std::vector<Spawn> out;
    for (const Spawn& spawn : scenario.spawns) {
        if (spawn.side == side) {
            out.push_back(spawn);
        }
    }
    return out;
}

::testing::AssertionResult refused_at(const ScenarioParse& parse,
                                      const std::vector<std::string>& wanted) {
    if (parse.ok) {
        return ::testing::AssertionFailure() << "parsed, but should have been refused";
    }
    for (const std::string& part : wanted) {
        if (parse.error.find(part) == std::string::npos) {
            return ::testing::AssertionFailure()
                   << "error '" << parse.error << "' lacks '" << part << "'";
        }
    }
    return ::testing::AssertionSuccess();
}

// --- per-side forces ---------------------------------------------------------------------------

TEST(SideGroups, EachSidesKindsLandOnlyOnItsSideAtItsOwnBasePlusTheOffsetUnmirrored) {
    const ScenarioParse parse = load_scenario_data(
        group("[[human.group]]", "tank", 1, 8, 2) + group("[[human.group]]", "turret", 1, 5, -3)
        + group("[[alien.group]]", "scavenger", 1, 3, 4)
        + group("[[alien.group]]", "rocket_tank", 1, -6, 2));
    ASSERT_TRUE(parse.ok) << parse.error;
    const Scenario scenario = skirmish(kSeed, parse.data);
    const auto human = spawns_of(parse, Side::Player);
    const auto alien = spawns_of(parse, Side::Enemy);
    ASSERT_EQ(human.size(), 2U);
    ASSERT_EQ(alien.size(), 2U);
    EXPECT_EQ(human[0].kind, UnitKind::Tank);
    EXPECT_EQ(human[1].kind, UnitKind::Turret);
    EXPECT_EQ(alien[0].kind, UnitKind::Scavenger);
    EXPECT_EQ(alien[1].kind, UnitKind::RocketTank);
    const auto& base_h = scenario.bases[0];
    const auto& base_a = scenario.bases[1];
    EXPECT_TRUE(near_wish(human[0].tile_x, base_h[0] + 8));
    EXPECT_TRUE(near_wish(human[0].tile_y, base_h[1] + 2));
    EXPECT_TRUE(near_wish(human[1].tile_x, base_h[0] + 5));
    EXPECT_TRUE(near_wish(human[1].tile_y, base_h[1] - 3));
    // The alien's offsets are ADDED to its own base: the number written is the number from the
    // base.
    EXPECT_TRUE(near_wish(alien[0].tile_x, base_a[0] + 3));
    EXPECT_TRUE(near_wish(alien[0].tile_y, base_a[1] + 4));
    EXPECT_TRUE(near_wish(alien[1].tile_x, base_a[0] - 6));
    EXPECT_TRUE(near_wish(alien[1].tile_y, base_a[1] + 2));
}

TEST(SideGroups, ASharedGroupFileSpawnsSpawnForSpawnLikeTheSameFileWrittenPerSide) {
    const std::string shared
        = group("[[group]]", "tank", 2, 8, 2) + group("[[group]]", "factory", 1, 0, 0)
          + group("[[group]]", "turret", 2, 5, -3) + group("[[group]]", "recycler", 1, -3, -3);
    // The alien's offsets of a shared group are MIRRORED: written per side they are the negatives.
    const std::string sided = group("[[human.group]]", "tank", 2, 8, 2)
                              + group("[[human.group]]", "factory", 1, 0, 0)
                              + group("[[human.group]]", "turret", 2, 5, -3)
                              + group("[[human.group]]", "recycler", 1, -3, -3)
                              + group("[[alien.group]]", "tank", 2, -8, -2)
                              + group("[[alien.group]]", "factory", 1, 0, 0)
                              + group("[[alien.group]]", "turret", 2, -5, 3)
                              + group("[[alien.group]]", "recycler", 1, 3, 3);
    const ScenarioParse a = load_scenario_data(shared);
    const ScenarioParse b = load_scenario_data(sided);
    ASSERT_TRUE(a.ok) << a.error;
    ASSERT_TRUE(b.ok) << b.error;
    const Scenario sa = skirmish(kSeed, a.data);
    const Scenario sb = skirmish(kSeed, b.data);
    ASSERT_EQ(sa.spawns.size(), sb.spawns.size());
    for (std::size_t i = 0; i < sa.spawns.size(); ++i) {
        EXPECT_EQ(sa.spawns[i].kind, sb.spawns[i].kind) << i;
        EXPECT_EQ(sa.spawns[i].side, sb.spawns[i].side) << i;
        EXPECT_EQ(sa.spawns[i].tile_x, sb.spawns[i].tile_x) << i;
        EXPECT_EQ(sa.spawns[i].tile_y, sb.spawns[i].tile_y) << i;
    }
    EXPECT_EQ(sa.bases, sb.bases);
}

TEST(SideGroups, TheBuiltInCompositionStillSpawnsWhereItDid) {
    // No file at all is `default_data()`: its tiles are the ones the older rule gave (the mirror).
    const Scenario s = skirmish(kSeed, default_data());
    const std::size_t half = s.spawns.size() / 2;
    ASSERT_EQ(s.spawns.size(), 2 * half);
    EXPECT_TRUE(near_wish(s.spawns[0].tile_x, s.bases[0][0] + 8));
    EXPECT_TRUE(near_wish(s.spawns[0].tile_y, s.bases[0][1] + 2));
    EXPECT_TRUE(near_wish(s.spawns[half].tile_x, s.bases[1][0] - 8));
    EXPECT_TRUE(near_wish(s.spawns[half].tile_y, s.bases[1][1] - 2));
}

TEST(SideGroups, WrittenOrderIsSpawnOrderOnEachSide) {
    const ScenarioParse parse = load_scenario_data(
        group("[[alien.group]]", "scout", 1, 1, 1) + group("[[human.group]]", "tank", 1, 2, 2)
        + group("[[alien.group]]", "tank", 1, 3, 3) + group("[[human.group]]", "scout", 1, 4, 4));
    ASSERT_TRUE(parse.ok) << parse.error;
    const auto human = spawns_of(parse, Side::Player);
    const auto alien = spawns_of(parse, Side::Enemy);
    ASSERT_EQ(human.size(), 2U);
    ASSERT_EQ(alien.size(), 2U);
    EXPECT_EQ(human[0].kind, UnitKind::Tank);
    EXPECT_EQ(human[1].kind, UnitKind::Scout);
    EXPECT_EQ(alien[0].kind, UnitKind::Scout);
    EXPECT_EQ(alien[1].kind, UnitKind::Tank);
}

TEST(SideGroups, TheCapsAreTheSameAsForAGroup) {
    EXPECT_TRUE(refused_at(load_scenario_data(group("[[human.group]]", "tank", 65, 0, 0)
                                              + group("[[alien.group]]", "tank", 1, 0, 0)),
                           {"line 3", "'count' is 65"}));
    EXPECT_TRUE(refused_at(load_scenario_data(group("[[human.group]]", "tank", 1, 33, 0)
                                              + group("[[alien.group]]", "tank", 1, 0, 0)),
                           {"line 4", "'dx' is 33"}));
    // 100 a side (G132), over all of ONE side's groups; the other side's count is its own.
    const ScenarioParse over = load_scenario_data(group("[[human.group]]", "tank", 64, 0, 0)
                                                  + group("[[human.group]]", "tank", 37, 0, 0)
                                                  + group("[[alien.group]]", "tank", 64, 0, 0));
    EXPECT_TRUE(refused_at(over, {"line 7", "101 units", "100"}));
    EXPECT_TRUE(load_scenario_data(group("[[human.group]]", "tank", 64, 0, 0)
                                   + group("[[human.group]]", "tank", 36, 0, 0)
                                   + group("[[alien.group]]", "tank", 64, 0, 0)
                                   + group("[[alien.group]]", "tank", 36, 0, 0))
                    .ok);
}

TEST(SideGroups, ASideWithNoGroupsIsRefusedByName) {
    EXPECT_TRUE(refused_at(load_scenario_data(group("[[human.group]]", "tank", 1, 0, 0)),
                           {"[[alien.group]]"}));
    EXPECT_TRUE(refused_at(load_scenario_data(group("[[alien.group]]", "tank", 1, 0, 0)),
                           {"[[human.group]]"}));
    EXPECT_TRUE(refused_at(load_scenario_data("[human]\nforce = \"light\"\n"), {"no [[group]]"}));
}

TEST(SideGroups, StandingIsAskedOfTheGroupsOfItsOwnSide) {
    const std::string base = group("[[human.group]]", "tank", 1, 0, 0)
                             + group("[[human.group]]", "factory", 1, 0, 0)
                             + group("[[alien.group]]", "tank", 1, 0, 0);
    // The alien side carries no factory, so it cannot be asked to stand one.
    EXPECT_TRUE(refused_at(load_scenario_data("[alien]\nstanding = \"factory\"\n" + base),
                           {"line 1", "'factory'", "[[alien.group]]"}));
    EXPECT_TRUE(load_scenario_data("[human]\nstanding = \"factory\"\n" + base).ok);
}

// --- one spelling or the other ---------------------------------------------------------------

TEST(SideGroups, BothSpellingsInOneFileAreRefusedNamingBothLines) {
    const std::string text = group("[[group]]", "tank", 1, 0, 0) // line 1
                             + group("[[human.group]]", "tank", 1, 0, 0);
    ASSERT_NE(text.find("[[human.group]]"), std::string::npos);
    const ScenarioParse parse = load_scenario_data(text);
    EXPECT_TRUE(refused_at(parse, {"line 7", "(line 1)", "[[human.group]]", "[[group]]"}));
    // The other way round, and with the alien's table: the first header named is the one first.
    const ScenarioParse back = load_scenario_data(group("[[alien.group]]", "tank", 1, 0, 0)
                                                  + group("[[group]]", "tank", 1, 0, 0));
    EXPECT_TRUE(refused_at(back, {"line 7", "(line 1)", "[[alien.group]]", "[[group]]"}));
}

// --- the seat ----------------------------------------------------------------------------------

TEST(SideGroups, TwoSeatsOnOneSideAreRefusedNamingBothLines) {
    const std::string text = group("[[human.group]]", "tank", 1, 0, 0, "player = true") // 1..6
                             + group("[[human.group]]", "tank", 1, 2, 0, "player = true")
                             + group("[[alien.group]]", "tank", 1, 0, 0);
    EXPECT_TRUE(refused_at(load_scenario_data(text), {"line 12", "line 6", "human"}));
    // One on EACH side is the point, and is fine.
    EXPECT_TRUE(load_scenario_data(group("[[human.group]]", "tank", 1, 0, 0, "player = true")
                                   + group("[[alien.group]]", "tank", 1, 0, 0, "player = true"))
                    .ok);
    // Two shared marks are two on both sides.
    EXPECT_TRUE(
        refused_at(load_scenario_data(group("[[group]]", "tank", 1, 0, 0, "player = true")
                                      + group("[[group]]", "tank", 1, 2, 0, "player = true")),
                   {"line 12", "line 6"}));
}

TEST(SideGroups, ASeatMustBeAKindTheGameLetsHimDriveAndIsRefusedByName) {
    const ScenarioParse parse
        = load_scenario_data(group("[[human.group]]", "deployed_recycler", 1, 0, 0, "player = true")
                             + group("[[alien.group]]", "tank", 1, 0, 0));
    EXPECT_TRUE(refused_at(parse, {"line 6", "deployed_recycler", "player", "unit that can move"}));
    EXPECT_FALSE(
        load_scenario_data(group("[[human.group]]", "deployed_turret", 1, 0, 0, "player = true"))
            .ok);
    // Shared, it is the same refusal.
    EXPECT_TRUE(
        refused_at(load_scenario_data(group("[[group]]", "factory", 1, 0, 0, "player = true")),
                   {"line 6", "factory"}));
    EXPECT_TRUE(load_scenario_data(group("[[group]]", "hover_tank", 1, 0, 0, "player = true")).ok);
    // Anything but true or false is refused as a value.
    EXPECT_TRUE(
        refused_at(load_scenario_data(group("[[group]]", "tank", 1, 0, 0, "player = \"yes\"")),
                   {"line 6", "player"}));
}

TEST(SideGroups, ASeatIsOneUnitSoCountIsLeftOutOrOneAndNeverMore) {
    const ScenarioParse omitted
        = load_scenario_data("[[human.group]]\nkind = \"tank\"\ndx = 1\ndy = 1\nplayer = true\n\n"
                             + group("[[alien.group]]", "tank", 1, 0, 0));
    ASSERT_TRUE(omitted.ok) << omitted.error;
    ASSERT_FALSE(omitted.data.human_groups.empty());
    EXPECT_EQ(omitted.data.human_groups.front().count, 1);
    EXPECT_TRUE(omitted.data.human_groups.front().player);
    EXPECT_TRUE(
        refused_at(load_scenario_data(group("[[human.group]]", "tank", 2, 0, 0, "player = true")
                                      + group("[[alien.group]]", "tank", 1, 0, 0)),
                   {"line 3", "count"}));
    // A group that is NOT a seat still needs its count: nothing else was relaxed.
    EXPECT_TRUE(refused_at(load_scenario_data("[[group]]\nkind = \"tank\"\ndx = 1\ndy = 1\n"),
                           {"line 1", "no 'count'"}));
}

TEST(SideGroups, TheMarkedUnitIsTheDrivenOneAndAnUnmarkedSideKeepsItsFirstTank) {
    const ScenarioParse parse = load_scenario_data(
        group("[[human.group]]", "tank", 1, 8, 2)
        + group("[[human.group]]", "tank", 1, 2, 8, "player = true")
        + group("[[human.group]]", "factory", 1, 0, 0) + group("[[alien.group]]", "tank", 1, 8, 2)
        + group("[[alien.group]]", "tank", 1, 2, 8));
    ASSERT_TRUE(parse.ok) << parse.error;
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    const auto& units = sim.units();
    // Human: the SECOND tank (unit 2) is the seat; the first is an ordinary tank.
    EXPECT_EQ(seat_unit(sim, Side::Player), units[1].id);
    EXPECT_NE(seat_unit(sim, Side::Player), units[0].id);
    // Alien: nothing marked, so today's rule -- the first tank of that side (unit 4).
    EXPECT_EQ(units[3].side, Side::Enemy);
    EXPECT_EQ(seat_unit(sim, Side::Enemy), units[3].id);
}

TEST(SideGroups, ASharedGroupSeatMarksBothSidesMirrored) {
    const ScenarioParse parse
        = load_scenario_data(group("[[group]]", "tank", 1, 8, 2)
                             + group("[[group]]", "hover_tank", 1, 2, 8, "player = true"));
    ASSERT_TRUE(parse.ok) << parse.error;
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    const auto& units = sim.units();
    ASSERT_EQ(units.size(), 4U);
    EXPECT_EQ(seat_unit(sim, Side::Player), units[1].id);
    EXPECT_EQ(units[1].kind, UnitKind::HoverTank);
    EXPECT_EQ(seat_unit(sim, Side::Enemy), units[3].id);
}

TEST(SideGroups, AFileWithNoMarkIsTheSeatItWas) {
    const Sim sim = Sim::create(skirmish(kSeed, default_data()));
    UnitId first{};
    for (const Unit& unit : sim.units()) {
        if (unit.side == Side::Player && unit.kind == UnitKind::Tank) {
            first = unit.id;
            break;
        }
    }
    ASSERT_TRUE(first.valid());
    EXPECT_EQ(seat_unit(sim, Side::Player), first);
}

TEST(SideGroups, ASeatThatAForceClassWouldReplaceIsRefusedNotQuietlyDropped) {
    const std::string groups = group("[[human.group]]", "tank", 1, 8, 2, "player = true")
                               + group("[[alien.group]]", "tank", 1, 8, 2);
    EXPECT_TRUE(refused_at(load_scenario_data("[human]\nforce = \"light\"\n" + groups),
                           {"line 8", "force", "line 2"}));
    // A hover tank is not a tank group, so a force class leaves it where it is.
    EXPECT_TRUE(
        load_scenario_data("[human]\nforce = \"light\"\n"
                           + group("[[human.group]]", "hover_tank", 1, 8, 2, "player = true")
                           + group("[[alien.group]]", "tank", 1, 8, 2))
            .ok);
}

// --- G101: anything that can move is a seat ---------------------------------------------------

TEST(SideGroups, CanSeatIsWhetherTheKindMovesNotWhetherItIsATank) {
    for (const UnitKind kind :
         {UnitKind::Scout, UnitKind::Scavenger, UnitKind::Recycler, UnitKind::Turret,
          UnitKind::RocketTank, UnitKind::HoverTank, UnitKind::Tank, UnitKind::MortarBike}) {
        EXPECT_TRUE(can_seat(kind)) << spec_of(kind).name;
    }
    for (const UnitKind kind : {UnitKind::Factory, UnitKind::DeployedRecycler,
                                UnitKind::DeployedTurret, UnitKind::DeployedScavenger}) {
        EXPECT_FALSE(can_seat(kind)) << spec_of(kind).name;
    }
}

TEST(SideGroups, PlayerTrueOnAnyMovingKindStartsAndTheDrivenUnitIsThatUnit) {
    const std::array<std::pair<const char*, UnitKind>, 5> kinds{
        {{"scout", UnitKind::Scout},
         {"scavenger", UnitKind::Scavenger},
         {"turret", UnitKind::Turret},
         {"rocket_tank", UnitKind::RocketTank},
         {"recycler", UnitKind::Recycler}}};
    for (const auto& [name, kind] : kinds) {
        const ScenarioParse parse
            = load_scenario_data(group("[[human.group]]", "tank", 1, 8, 2)
                                 + group("[[human.group]]", name, 1, 2, 8, "player = true")
                                 + group("[[alien.group]]", "tank", 1, 8, 2));
        ASSERT_TRUE(parse.ok) << name << ": " << parse.error;
        const Sim sim = Sim::create(skirmish(kSeed, parse.data));
        const UnitId seat = seat_unit(sim, Side::Player);
        ASSERT_TRUE(seat.valid()) << name;
        EXPECT_EQ(seat, sim.units()[1].id) << name;
        EXPECT_EQ(sim.find(seat)->kind, kind) << name;
    }
}

TEST(SideGroups, AnUnarmedSeatCanStillBeMovedAndNothingAssumesAGun) {
    const ScenarioParse parse
        = load_scenario_data(group("[[human.group]]", "scavenger", 1, 8, 2, "player = true")
                             + group("[[alien.group]]", "tank", 1, 8, 2));
    ASSERT_TRUE(parse.ok) << parse.error;
    Sim sim = Sim::create(skirmish(kSeed, parse.data));
    const UnitId seat = seat_unit(sim, Side::Player);
    ASSERT_TRUE(seat.valid());
    const Unit before = *sim.find(seat);
    sim.enqueue(Order{seat, orders::TakeControl{}}); // the app does this for the seat
    for (int tick = 0; tick < 60; ++tick) {
        sim.enqueue(Order{seat, orders::Strafe{Fixed::from_int(1), Fixed{}}});
        sim.step();
    }
    const Unit& after = *sim.find(seat);
    EXPECT_TRUE(after.alive);
    EXPECT_TRUE(after.x != before.x || after.y != before.y) << "the unarmed seat did not move";
}

// --- the template ----------------------------------------------------------------------------

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        out.push_back(line);
    }
    return out;
}

/// The template with its live `[[group]]` tables taken out and the commented per-side block
/// written as live lines: the edit a person makes by hand.
std::string per_side_template() {
    static const std::regex key_line(
        R"(^(kind|count|dx|dy|player|stance|leash|flee_on|target) = )");
    static const std::regex commented(
        R"(^# (\[\[(?:human|alien)\.group\]\]|(?:kind|count|dx|dy|player|stance|leash|flee_on|target) = .*)$)");
    std::string out;
    bool in_group = false;
    bool per_side = false; // the shared table's own commented `# player = true` is not an edit
    for (const std::string& line : lines_of(scenario_template())) {
        per_side = per_side || line.rfind("# [[human.group]]  (written", 0) == 0;
        if (line == "[[group]]") {
            in_group = true;
            continue;
        }
        if (in_group && (line.starts_with('[') || line.starts_with("# ---"))) {
            in_group = false;
        }
        if (in_group && std::regex_search(line, key_line)) {
            continue;
        }
        std::smatch match;
        out += per_side && std::regex_match(line, match, commented) ? match[1].str() : line;
        out += "\n";
    }
    return out;
}

TEST(SideGroups, TheTemplateStillLoadsAndTeachesBothTablesAsCommentedExamples) {
    const std::string text = scenario_template();
    const ScenarioParse parse = load_scenario_data(text);
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_FALSE(parse.data.groups.empty());
    EXPECT_TRUE(parse.data.human_groups.empty());
    EXPECT_TRUE(parse.data.alien_groups.empty());
    EXPECT_NE(text.find("\n# [[human.group]]\n"), std::string::npos);
    EXPECT_NE(text.find("\n# [[alien.group]]\n"), std::string::npos);
    EXPECT_NE(text.find("INSTEAD of [[group]], never both"), std::string::npos);
    EXPECT_NE(text.find("\n# player = true\n"), std::string::npos);
    EXPECT_EQ(text.find("\n[[human.group]]"), std::string::npos) << "a live per-side table";
    EXPECT_EQ(text.find("\n[[alien.group]]"), std::string::npos) << "a live per-side table";
}

TEST(SideGroups, TheCommentedPerSideBlockUncommentedLoadsToo) {
    const ScenarioParse parse = load_scenario_data(per_side_template());
    ASSERT_TRUE(parse.ok) << parse.error;
    EXPECT_TRUE(parse.data.groups.empty());
    EXPECT_FALSE(parse.data.human_groups.empty());
    EXPECT_FALSE(parse.data.alien_groups.empty());
    bool seat = false;
    for (const Group& g : parse.data.human_groups) {
        seat = seat || g.player;
    }
    EXPECT_TRUE(seat) << "the template's example marks a seat";
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    EXPECT_TRUE(seat_unit(sim, Side::Player).valid());
}

// --- his acceptance --------------------------------------------------------------------------

TEST(SideGroups, HisFileGivesEachSideItsOwnForcesAndHimTheMarkedSeat) {
    const ScenarioParse parse = load_scenario_data(
        group("[[human.group]]", "factory", 1, 0, 0) + group("[[human.group]]", "tank", 1, 8, 2)
        + group("[[human.group]]", "tank", 1, 2, 8, "player = true")
        + group("[[human.group]]", "turret", 1, 5, -3)
        + group("[[alien.group]]", "factory", 1, 0, 0)
        + group("[[alien.group]]", "scavenger", 2, 4, 4)
        + group("[[alien.group]]", "rocket_tank", 1, -5, 3)
        + group("[[alien.group]]", "tank", 1, 6, -2, "player = true"));
    ASSERT_TRUE(parse.ok) << parse.error;
    const Sim sim = Sim::create(skirmish(kSeed, parse.data));
    std::array<std::vector<UnitKind>, 2> kinds;
    for (const Unit& unit : sim.units()) {
        if (unit.kind != UnitKind::PowerLung) {
            kinds.at(static_cast<std::size_t>(unit.side)).push_back(unit.kind);
        }
    }
    EXPECT_EQ(kinds[0], (std::vector<UnitKind>{UnitKind::Factory, UnitKind::Tank, UnitKind::Tank,
                                               UnitKind::Turret}));
    EXPECT_EQ(kinds[1],
              (std::vector<UnitKind>{UnitKind::Factory, UnitKind::Scavenger, UnitKind::Scavenger,
                                     UnitKind::RocketTank, UnitKind::Tank}));
    const UnitId seat = seat_unit(sim, Side::Player);
    ASSERT_TRUE(seat.valid());
    // The third unit of the file's human side: the factory, then the unmarked tank, then the seat.
    EXPECT_EQ(seat, sim.units()[2].id);
    EXPECT_EQ(sim.units()[2].kind, UnitKind::Tank);
}

} // namespace
