// G170: TASK GROUPS, AND ONE OWNER PER UNIT. A plan can name a formation (`[script.groups.NAME]`)
// and send it as one (`who`). Every unit belongs to one hold, one group, one wave that named its
// `units`, or to the RESERVE; and the reserve is everybody else, so a plan swapped in can use the
// army that is already there. (A task group is not one of the player's F1-F10 groups.)
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"
#include "slow_tests.hpp"

namespace {

using namespace protekt::sim;
using namespace protekt::app;
using protekt::ai::ScriptedCommander;
using Ids = std::vector<std::uint32_t>;

constexpr std::uint64_t kSeed = 42;

// ---------------------------------------------------------------- the commander, on a hand view

UnitView own_unit(std::uint32_t id, UnitKind kind) {
    UnitView v;
    v.id = UnitId{id};
    v.kind = kind;
    v.side = Side::Enemy;
    v.x = 100 + static_cast<int>(id);
    v.y = 190;
    v.hp = 100;
    v.raw_x = v.x << 16;
    v.raw_y = v.y << 16;
    return v;
}

UnitView human_unit(std::uint32_t id) {
    UnitView v = own_unit(id, UnitKind::Tank);
    v.side = Side::Player;
    v.x = 30;
    v.y = 30;
    return v;
}

/// A side of a factory (unit 1) and these, ids 2 and up. Fog off, and no ground to seat anyone on.
Observation view_of(const std::vector<UnitKind>& kinds) {
    Observation o;
    o.own.push_back(own_unit(1, UnitKind::Factory));
    for (const UnitKind kind : kinds) {
        o.own.push_back(own_unit(static_cast<std::uint32_t>(o.own.size()) + 1, kind));
    }
    return o;
}
Observation tanks(std::size_t count) {
    return view_of(std::vector<UnitKind>(count, UnitKind::Tank));
}

void kill(Observation& seen, const Ids& ids) {
    std::erase_if(seen.own, [&](const UnitView& u) {
        return std::find(ids.begin(), ids.end(), u.id.value) != ids.end();
    });
}
void build(Observation& seen, std::uint32_t id, UnitKind kind = UnitKind::Tank) {
    seen.own.push_back(own_unit(id, kind));
}

ScriptGroup group_of(std::string name, std::size_t tank_count, std::string home = "ridge") {
    return ScriptGroup{std::move(name), std::vector<UnitKind>(tank_count, UnitKind::Tank),
                       std::move(home)};
}

/// The wave `name` that sends the task group `who`, `delay` ticks after its plan goes live.
ScriptWave send(std::string name, std::string who, Tick delay, std::string to = "gate") {
    ScriptWave wave;
    wave.name = std::move(name);
    wave.who = std::move(who);
    wave.delay = delay;
    wave.to = std::move(to);
    return wave;
}

Script plan_of(std::vector<ScriptGroup> groups, std::vector<ScriptWave> waves = {}) {
    Script script;
    script.points = {ScriptPoint{"gate", 150, 150}, ScriptPoint{"ridge", 170, 170},
                     ScriptPoint{"yard", 60, 60}};
    script.groups = std::move(groups);
    script.waves = std::move(waves);
    return script;
}

struct Rig {
    Observation seen;
    std::ostringstream trace;
    ScriptedCommander commander;

    Rig(Observation opening, const Script& script) : seen(std::move(opening)) {
        commander.set_trace(&trace);
        commander.set_script(script, seen);
    }
    std::vector<Order> think(Tick tick) {
        seen.tick = tick;
        std::vector<Order> out;
        commander.think(seen, out);
        for (const UnitView& unit : seen.own) {
            EXPECT_LE(commander.owner_count(unit.id), 1U) << "unit " << unit.id.value;
        }
        return out;
    }
    void swap(const Script& script, Tick tick) {
        seen.tick = tick;
        ASSERT_EQ(commander.reload(script, seen), "");
    }
    [[nodiscard]] Ids members(const std::string& name) const {
        Ids ids;
        for (const auto& group : commander.plan(seen).groups) {
            for (const UnitId id : group.units) {
                if (group.name == name) {
                    ids.push_back(id.value);
                }
            }
        }
        return ids;
    }
    [[nodiscard]] bool said(const std::string& text) const {
        return trace.str().find(text) != std::string::npos;
    }
};

/// Who, among `orders`, was sent to guard (`x`, `y`).
Ids sent_to(const std::vector<Order>& orders, int x, int y) {
    Ids ids;
    for (const Order& order : orders) {
        const auto* guard = std::get_if<orders::GuardAt>(&order.payload);
        if (guard != nullptr && guard->x == Fixed::from_int(x) && guard->y == Fixed::from_int(y)) {
            ids.push_back(order.unit.value);
        }
    }
    return ids;
}
Ids to_gate(const std::vector<Order>& orders) { return sent_to(orders, 150, 150); }
Ids to_ridge(const std::vector<Order>& orders) { return sent_to(orders, 170, 170); }
Ids attackers(const std::vector<Order>& orders) {
    Ids ids;
    for (const Order& order : orders) {
        if (std::holds_alternative<orders::Attack>(order.payload)) {
            ids.push_back(order.unit.value);
        }
    }
    return ids;
}
Ids ordered(const std::vector<Order>& orders) {
    Ids ids;
    for (const Order& order : orders) {
        ids.push_back(order.unit.value);
    }
    return ids;
}

TEST(TaskGroups, FillInWrittenOrderFromTheLowestIdsWhicheverWayTheUnitsAreListed) {
    Script script = plan_of(
        {group_of("first", 2),
         ScriptGroup{"second", {UnitKind::Tank, UnitKind::Scout, UnitKind::Tank}, "yard"}});
    script.holds.push_back(ScriptHold{"gate", {UnitKind::Tank}, {}});
    Observation seen = tanks(5); // 2..6
    build(seen, 7, UnitKind::Scout);
    build(seen, 8);
    for (const bool backwards : {false, true}) {
        SCOPED_TRACE(backwards);
        if (backwards) {
            std::reverse(seen.own.begin(), seen.own.end());
        }
        Rig rig(seen, script);
        (void)rig.think(0);
        ASSERT_EQ(rig.commander.plan(rig.seen).holds.at(0).units, std::vector<UnitId>{UnitId{2}})
            << "a hold is served first";
        EXPECT_EQ(rig.members("first"), (Ids{3, 4}));
        EXPECT_EQ(rig.members("second"), (Ids{5, 7, 6}));
        EXPECT_TRUE(rig.commander.owner_of(UnitId{8}).reserve());
    }
}

TEST(TaskGroups, AMemberGoesHomeOnceAndWithNoHomeStaysPut) {
    Rig rig(tanks(3), plan_of({group_of("strike", 2), group_of("spare", 1, "")}));
    const std::vector<Order> first = rig.think(0);
    EXPECT_EQ(to_ridge(first), (Ids{2, 3}));
    EXPECT_EQ(sent_to(first, 104, 190), Ids{4}) << "where it stands";
    rig.seen.own.at(3).x = 90; // pushed about: it was told once
    for (Tick tick = 30; tick < 600; tick += 30) {
        EXPECT_TRUE(rig.think(tick).empty()) << tick;
    }
    // One that falls at home is replaced, by the reserve and by nobody else's.
    kill(rig.seen, {2});
    EXPECT_TRUE(rig.think(600).empty());
    EXPECT_EQ(rig.members("spare"), Ids{4});
    build(rig.seen, 20);
    EXPECT_EQ(to_ridge(rig.think(630)), Ids{20});
    EXPECT_EQ(rig.members("strike"), (Ids{20, 3}));
}

TEST(TaskGroups, AWaveGoesShortRatherThanWaitingButNotWithNobody) {
    Rig rig(tanks(0), plan_of({group_of("strike", 3)}, {send("the push", "strike", 300)}));
    for (Tick tick = 0; tick <= 330; tick += 30) {
        EXPECT_TRUE(rig.think(tick).empty()) << tick;
    }
    EXPECT_FALSE(rig.commander.plan(rig.seen).waves.at(0).sent);
    build(rig.seen, 20);
    build(rig.seen, 21);
    const std::vector<Order> out = rig.think(360);
    EXPECT_EQ(to_gate(out), (Ids{20, 21}));
    EXPECT_EQ(to_ridge(out), Ids{}) << "not home first";
    EXPECT_TRUE(rig.said("strike goes, 2 of 3")) << rig.trace.str();
}

TEST(TaskGroups, WhileItIsOutItIsNotRefilledAndWhenItIsLostItIs) {
    Rig rig(tanks(2), plan_of({group_of("strike", 2)}, {send("the push", "strike", 60)}));
    (void)rig.think(0);
    (void)rig.think(30);
    EXPECT_EQ(to_gate(rig.think(60)), (Ids{2, 3}));
    build(rig.seen, 20);
    build(rig.seen, 21);
    kill(rig.seen, {2});
    EXPECT_EQ(to_ridge(rig.think(90)), Ids{}) << "one of it lives: it is still out";
    EXPECT_EQ(rig.members("strike"), Ids{3});
    EXPECT_TRUE(rig.commander.owner_of(UnitId{20}).reserve());
    kill(rig.seen, {3});
    EXPECT_EQ(to_ridge(rig.think(120)), (Ids{20, 21}));
    EXPECT_EQ(rig.members("strike"), (Ids{20, 21}));
}

TEST(TaskGroups, ARepeatingWaveGoesAgainOnlyWhenTheGroupIsFullAgain) {
    ScriptWave push = send("the push", "strike", 60);
    push.every = 300;
    Rig rig(tanks(2), plan_of({group_of("strike", 2)}, {push}));
    (void)rig.think(0);
    EXPECT_EQ(to_gate(rig.think(60)), (Ids{2, 3}));
    EXPECT_EQ(to_gate(rig.think(360)), Ids{}) << "its beat, and it is still out";
    kill(rig.seen, {2, 3});
    build(rig.seen, 20);
    EXPECT_EQ(to_ridge(rig.think(390)), Ids{20});
    EXPECT_EQ(to_gate(rig.think(420)), Ids{}) << "one of two: it is not refilled";
    build(rig.seen, 21);
    EXPECT_EQ(to_gate(rig.think(450)), (Ids{20, 21}));
    EXPECT_EQ(to_gate(rig.think(480)), Ids{});
}

TEST(TaskGroups, ASecondWaveTakesTheSameGroupOn) {
    ScriptWave second = send("on", "strike", 0, "yard");
    second.after = "the push";
    second.delay = 90;
    Rig rig(tanks(2), plan_of({group_of("strike", 2)}, {send("the push", "strike", 60), second}));
    (void)rig.think(0);
    EXPECT_EQ(to_gate(rig.think(60)), (Ids{2, 3}));
    kill(rig.seen, {2});
    EXPECT_EQ(sent_to(rig.think(150), 60, 60), Ids{3}) << "what lives of it";
}

TEST(TaskGroups, WaveLostAndPlanDoneWorkForAGroupsWave) {
    ScriptWave counter = send("counter", "second", 0, "yard");
    counter.when = WaveWhen::WaveLost;
    counter.after = "the push";
    Rig lost(tanks(3), plan_of({group_of("strike", 2), group_of("second", 1)},
                               {send("the push", "strike", 60), counter}));
    (void)lost.think(0);
    (void)lost.think(60);
    kill(lost.seen, {2});
    EXPECT_EQ(sent_to(lost.think(90), 60, 60), Ids{});
    kill(lost.seen, {3});
    EXPECT_EQ(sent_to(lost.think(120), 60, 60), Ids{4});

    ScriptWave after = send("after", "second", 0, "yard");
    after.when = WaveWhen::PlanDone;
    Rig done(tanks(3), plan_of({group_of("strike", 2), group_of("second", 1)},
                               {send("the push", "strike", 60), after}));
    (void)done.think(0);
    (void)done.think(60);
    done.seen.own.at(1).raw_vx = 100; // on its way
    for (Tick tick = 90; tick < 300; tick += 30) {
        EXPECT_EQ(sent_to(done.think(tick), 60, 60), Ids{}) << tick;
    }
    done.seen.own.at(1).raw_vx = 0;
    EXPECT_EQ(sent_to(done.think(300), 60, 60), Ids{}) << "still for one think";
    EXPECT_EQ(sent_to(done.think(330), 60, 60), Ids{4});
}

// ---------------------------------------------------------------- the new plan and the old army

/// Tanks 2, 3 and 4 opened as a wave and went to `to` at tick 60; tank 3 fell.
Rig spent(const std::string& to) {
    ScriptWave raid;
    raid.name = "raid";
    raid.delay = 60;
    raid.to = to;
    raid.units = std::vector<UnitKind>(3, UnitKind::Tank);
    Rig rig(tanks(3), plan_of({}, {raid}));
    rig.seen.enemy.push_back(human_unit(900));
    (void)rig.think(0);
    EXPECT_FALSE(rig.think(60).empty());
    kill(rig.seen, {3});
    (void)rig.think(90);
    return rig;
}

TEST(TaskGroups, SurvivorsOfARetiredWaveAreANewPlansGroup) {
    Rig rig = spent("gate");
    rig.swap(plan_of({group_of("strike", 3)}), 120);
    EXPECT_EQ(to_ridge(rig.think(120)), (Ids{2, 4}));
    EXPECT_EQ(rig.members("strike"), (Ids{2, 4}));
}

TEST(TaskGroups, SurvivorsOfARetiredWaveFillANewPlansHold) {
    Rig rig = spent("gate");
    Script script = plan_of({});
    script.holds.push_back(ScriptHold{"ridge", {UnitKind::Tank, UnitKind::Tank}, {}});
    rig.swap(script, 120);
    EXPECT_EQ(to_ridge(rig.think(120)), (Ids{2, 4}));
}

TEST(TaskGroups, ASurvivorNobodyClaimsKeepsTheOrderItHas) {
    Rig still = spent("gate");
    still.swap(plan_of({group_of("strike", 1)}), 120);
    EXPECT_EQ(ordered(still.think(120)), Ids{2}) << "unit 4 is told nothing";
    EXPECT_TRUE(still.think(150).empty());

    // One sent at the enemy goes on attacking him, two plans later too, until it is claimed.
    Rig attack = spent("human");
    attack.swap(plan_of({group_of("strike", 1)}), 120);
    const std::vector<Order> orders = attack.think(120);
    EXPECT_EQ(to_ridge(orders), Ids{2});
    EXPECT_EQ(attackers(orders), Ids{4});
    attack.swap(plan_of({}), 150);
    EXPECT_EQ(attackers(attack.think(150)), Ids{4})
        << "and unit 2, claimed since, is not sent back to the raid";
    attack.swap(plan_of({group_of("all", 2)}), 180);
    EXPECT_EQ(to_ridge(attack.think(180)), (Ids{2, 4}));
    EXPECT_EQ(attackers(attack.think(210)), Ids{});
}

TEST(TaskGroups, ADroppedGroupsMembersStayWhereTheyWereSentUntilClaimed) {
    Rig rig(tanks(2), plan_of({group_of("strike", 2)}));
    (void)rig.think(0);
    rig.swap(plan_of({}), 30);
    EXPECT_TRUE(rig.think(30).empty()) << "a reload recalls nobody";
    EXPECT_TRUE(rig.commander.owner_of(UnitId{2}).reserve());
    rig.swap(plan_of({group_of("other", 1, "yard")}), 60);
    EXPECT_EQ(sent_to(rig.think(60), 60, 60), Ids{2});
}

TEST(TaskGroups, ADroppedHoldsUnitIsNotRecalledEither) {
    Script script = plan_of({});
    script.holds.push_back(ScriptHold{"ridge", {UnitKind::Tank}, {}});
    Rig rig(tanks(1), script);
    EXPECT_EQ(to_ridge(rig.think(0)), Ids{2});
    rig.swap(plan_of({}), 30);
    EXPECT_TRUE(rig.think(30).empty());
}

TEST(TaskGroups, AHoldKeptByThePlanKeepsItsUnitThoughAWaveLeftALowerOne) {
    ScriptWave raid;
    raid.name = "raid";
    raid.built = true;
    raid.units = {UnitKind::Tank};
    raid.to = "gate";
    raid.delay = 0;
    Script script = plan_of({}, {raid});
    script.holds.push_back(ScriptHold{"ridge", {UnitKind::Tank}, {}});
    Rig rig(tanks(1), script); // the hold has 2
    build(rig.seen, 20);
    EXPECT_EQ(to_gate(rig.think(0)), Ids{20});
    kill(rig.seen, {2});
    build(rig.seen, 21);
    EXPECT_EQ(to_ridge(rig.think(30)), Ids{21});
    Script next = plan_of({});
    next.holds = script.holds;
    rig.swap(next, 60);
    EXPECT_EQ(to_ridge(rig.think(60)), Ids{21}) << "not 20, from across the map";
}

TEST(TaskGroups, AGroupKeptByNameKeepsTheMembersThatFit) {
    Rig rig(tanks(4), plan_of({group_of("early", 1, "yard"), group_of("strike", 3)}));
    (void)rig.think(0);
    ASSERT_EQ(rig.members("strike"), (Ids{3, 4, 5}));
    // Written first now, and tank 2 has the lower id: the members are still the members.
    rig.swap(plan_of({group_of("strike", 2)}), 30);
    EXPECT_TRUE(rig.think(30).empty()) << "each is at the home it was sent to";
    EXPECT_EQ(rig.members("strike"), (Ids{3, 4}));
    EXPECT_TRUE(rig.commander.owner_of(UnitId{5}).reserve());
    rig.swap(plan_of({group_of("strike", 3, "yard")}), 60);
    EXPECT_EQ(sent_to(rig.think(60), 60, 60), (Ids{2, 3, 4})) << "a new home, and 2 fills the gap";
}

TEST(TaskGroups, ANewPlanFillsAGroupThatWasOut) {
    Rig rig(tanks(2), plan_of({group_of("strike", 2)}, {send("the push", "strike", 0)}));
    EXPECT_EQ(to_gate(rig.think(0)), (Ids{2, 3}));
    build(rig.seen, 20);
    kill(rig.seen, {2});
    (void)rig.think(30);
    rig.swap(plan_of({group_of("strike", 2)}, {send("again", "strike", 600)}), 60);
    EXPECT_EQ(to_ridge(rig.think(60)), (Ids{3, 20}));
    EXPECT_EQ(rig.members("strike"), (Ids{20, 3}));
    EXPECT_EQ(to_gate(rig.think(660)), (Ids{3, 20}));
}

TEST(TaskGroups, ABuiltUnitNobodyWantedIsOfferedToALaterPlansWave) {
    Rig rig(tanks(0), plan_of({group_of("strike", 1)}, {send("the push", "strike", 0)}));
    build(rig.seen, 20);
    EXPECT_EQ(to_gate(rig.think(0)), Ids{20});
    build(rig.seen, 21);
    (void)rig.think(30); // the group is out: nobody wants 21
    ScriptWave raid;
    raid.name = "raid";
    raid.built = true;
    raid.units = {UnitKind::Tank, UnitKind::Tank};
    raid.to = "yard";
    raid.delay = 60;
    rig.swap(plan_of({}, {raid}), 60);
    (void)rig.think(60);
    EXPECT_EQ(sent_to(rig.think(120), 60, 60), Ids{21})
        << "20 is a survivor in the field, not what the factory makes";
}

TEST(TaskGroups, TheScoutIsTakenFromTheReserveOnly) {
    Observation seen = view_of({UnitKind::Scout, UnitKind::Scout});
    seen.fog = true;
    ScriptGroup eyes{"eyes", {UnitKind::Scout}, "ridge"};
    Rig rig(seen, plan_of({eyes}, {send("look", "eyes", 9000)}));
    for (Tick tick = 0; tick < 300; tick += 30) {
        (void)rig.think(tick);
        EXPECT_EQ(rig.commander.scout_unit().value, 3U) << tick;
    }
    eyes.units.push_back(UnitKind::Scout);
    rig.swap(plan_of({eyes}), 300);
    EXPECT_EQ(to_ridge(rig.think(300)), Ids{3}) << "the scout itself is claimed, and sent home";
    EXPECT_EQ(rig.commander.scout_unit().value, 0U);
}

TEST(TaskGroups, AMemberLooksForWhoHurtItUnlessAWaveIsToSendIt) {
    for (const bool awaited : {false, true}) {
        SCOPED_TRACE(awaited);
        Observation seen = tanks(1);
        seen.fog = true;
        seen.enemy = {human_unit(900)};
        seen.sightings = {Sighting{Sight::Unseen, 0}};
        seen.remembered = {human_unit(900)};
        std::vector<ScriptWave> waves;
        if (awaited) {
            waves.push_back(send("the push", "strike", 9000));
        }
        Rig rig(seen, plan_of({group_of("strike", 1)}, waves));
        EXPECT_EQ(to_ridge(rig.think(0)), Ids{2});
        rig.seen.own.at(1).hp = 50;
        EXPECT_EQ(rig.think(30).size(), awaited ? 0U : 1U);
        rig.seen.sightings.at(0).sight = Sight::Seen; // the search is over
        EXPECT_EQ(to_ridge(rig.think(60)), awaited ? Ids{} : Ids{2}) << "told once more: go home";
    }
}

TEST(TaskGroups, ARootedTurretStaysInTheHoldANewPlanKeeps) {
    Script script = plan_of({});
    script.holds.push_back(ScriptHold{"ridge", {UnitKind::Turret, UnitKind::Turret}, {}});
    Rig rig(view_of({UnitKind::Turret, UnitKind::Turret}), script);
    EXPECT_EQ(rig.think(0).size(), 2U);
    for (const std::size_t i : {1U, 2U}) {
        rig.seen.own.at(i).kind = UnitKind::DeployedTurret;
        rig.seen.own.at(i).x = 169 + static_cast<int>(i); // 170 and 171
        rig.seen.own.at(i).y = 170;
    }
    build(rig.seen, 20, UnitKind::Turret);
    rig.swap(script, 30);
    const std::vector<Order> orders = rig.think(30);
    EXPECT_EQ(rig.commander.plan(rig.seen).holds.at(0).units,
              (std::vector<UnitId>{UnitId{2}, UnitId{3}}));
    EXPECT_TRUE(std::none_of(orders.begin(), orders.end(), [](const Order& order) {
        return std::holds_alternative<orders::Deploy>(order.payload);
    })) << "nobody is taken down, and the spare is not sent to a place that is held";
}

TEST(TaskGroups, AStanceDoesNotKeepAMemberFromItsGroup) {
    Observation seen = tanks(2);
    seen.own.at(1).posture = Posture::Leash;
    seen.own.at(2).posture = Posture::Seek;
    Rig rig(seen, plan_of({group_of("strike", 2)}, {send("the push", "strike", 60)}));
    EXPECT_EQ(to_ridge(rig.think(0)), (Ids{2, 3}));
    EXPECT_TRUE(rig.think(30).empty());
    EXPECT_EQ(to_gate(rig.think(60)), (Ids{2, 3}));
}

TEST(TaskGroups, AGroupNothingCanFillIsSaidInTheTraceOnce) {
    Script script = plan_of({ScriptGroup{"air", {UnitKind::Bomber}, ""}, group_of("strike", 1)});
    script.economy.build = {UnitKind::Tank};
    Rig rig(tanks(0), script);
    for (Tick tick = 0; tick < 300; tick += 30) {
        (void)rig.think(tick);
    }
    const std::string text = rig.trace.str();
    const std::string line = "task group \"air\"  0 of 1, and nothing will ever fill it: bomber";
    ASSERT_NE(text.find(line), std::string::npos) << text;
    EXPECT_EQ(text.find(line), text.rfind(line)) << text;
    EXPECT_TRUE(rig.said("task group \"strike\"  waiting for units: 0 of 1")) << text;

    const std::vector<UnitKind> kinds{UnitKind::HoverTank, UnitKind::Tank, UnitKind::Tank};
    Rig two(tanks(0), plan_of({ScriptGroup{"both", kinds, ""}}));
    (void)two.think(0);
    const std::string names = std::string(spec_of(UnitKind::HoverTank).name) + ", "
                              + std::string(spec_of(UnitKind::Tank).name) + " is in no build list";
    EXPECT_TRUE(two.said(names)) << two.trace.str();
}

// ---------------------------------------------------------------- the file

const std::string kUnits = R"([[group]]
kind = "tank"
count = 6
dx = 8
dy = 2

[[group]]
kind = "scout"
count = 2
dx = 6
dy = 4

[[group]]
kind = "factory"
count = 1
dx = 0
dy = 0

[[group]]
kind = "scavenger"
count = 4
dx = 1
dy = -3

[alien]
bank = 40
)";

const std::string kPoints = R"(
[script.points]
north = [60, 20]
ridge = [70, 30]
)";

const std::string kStrike = R"(
[script.groups.strike]
units = ["tank", "tank", "tank", "scout"]
home  = "ridge"
)";

const std::string kPush = R"(
[[script.waves]]
name  = "the push"
delay = 1800
who   = "strike"
to    = "enemy"
why   = "break the turret line before he mounts more"
)";

TEST(TaskGroupFile, ReadsHisExampleInEitherSpelling) {
    std::string sided = kUnits + kPoints + kStrike + kPush;
    for (std::size_t at = sided.find("[script"); at != std::string::npos;
         at = sided.find("[script", at + 1)) {
        sided.insert(at + 7, ".alien");
    }
    const ScenarioParse plain = load_scenario_data(kUnits + kPoints + kStrike + kPush);
    const ScenarioParse alien = load_scenario_data(sided);
    ASSERT_TRUE(plain.ok) << plain.error;
    ASSERT_TRUE(alien.ok) << alien.error;
    for (const Script& script : {plain.data.script, alien.data.script_alien}) {
        ASSERT_EQ(script.groups.size(), 1U);
        EXPECT_EQ(script.groups.at(0).name, "strike");
        EXPECT_EQ(script.groups.at(0).home, "ridge");
        EXPECT_EQ(script.groups.at(0).units,
                  (std::vector<UnitKind>{UnitKind::Tank, UnitKind::Tank, UnitKind::Tank,
                                         UnitKind::Scout}));
        ASSERT_EQ(script.waves.size(), 1U);
        EXPECT_EQ(script.waves.at(0).who, "strike");
        EXPECT_EQ(script.waves.at(0).why, "break the turret line before he mounts more");
        EXPECT_TRUE(script.waves.at(0).units.empty());
    }
    EXPECT_TRUE(load_plan_data(kPoints + kStrike).ok) << "a plan of one group has work to do";
}

TEST(TaskGroupFile, EachMistakeIsRefusedByNameAndLine) {
    const std::string base = kUnits + kPoints + kStrike;
    const std::string wave = "[[script.waves]]\nname = \"w\"\ndelay = 1\nto = \"north\"\n";
    const auto group = [](const std::string& name, const std::string& keys) {
        return "[script.groups." + name + "]\n" + keys;
    };
    const std::vector<std::pair<std::string, std::vector<std::string>>> bad{
        {wave + "who = \"strike\"\nunits = [\"tank\"]\n", {"\"w\"", "'who'", "'units'"}},
        {wave + "who = \"strike\"\nfrom = \"built\"\n", {"\"w\"", "'who'", "'from'"}},
        {wave + "who = \"strike\"\nfrom = \"start\"\n", {"\"w\"", "'who'", "'from'"}},
        {wave + "who = \"strik\"\n", {"\"w\"", "\"strik\"", "no task group"}},
        {wave + "who = \"\"\n", {"\"w\"", "no task group"}},
        {wave, {"\"w\"", "'units'", "'who'"}},
        {wave + "who = strike\n", {"'who'", "double-quoted"}},
        {wave + "who = \"strike\"\nwho = \"strike\"\n", {"'who' is given twice"}},
        {wave + "why = \"a\"\nwhy = \"b\"\n", {"'why' is given twice"}},
        {group("b", "units = [\"tank\"]\nhome = \"nowhere\"\n"),
         {"'b'", "\"nowhere\"", "no point"}},
        {group("strike", "units = [\"tank\"]\n"), {"'strike'", "given twice", "line"}},
        {group("b", "units = []\n"), {"'b'", "'units' is empty"}},
        {group("b", "home = \"ridge\"\n"), {"'b'", "no 'units'"}},
        {group("b", "units = [\"scavenger\"]\n"), {"'b'", "'scavenger'", "no gun", "economy"}},
        {group("b", "units = [\"gun_tower\"]\n"), {"'b'", "'gun_tower'", "building"}},
        {group("b", "units = [\"tnak\"]\n"), {"'b'", "\"tnak\"", "the kinds are"}},
        {group("b", "units = [\"tank\"]\nunits = [\"tank\"]\n"), {"'units' is given twice"}},
        {group("b", "units = [\"tank\"]\nhomes = \"ridge\"\n"), {"unknown key 'homes'"}},
        {group("b c", "units = [\"tank\"]\n"), {"'b c'", "name"}},
    };
    for (const auto& [text, needles] : bad) {
        SCOPED_TRACE(text);
        const ScenarioParse parse = load_scenario_data(base + text);
        EXPECT_FALSE(parse.ok);
        EXPECT_EQ(parse.error.find("line "), 0U) << parse.error;
        for (const std::string& needle : needles) {
            EXPECT_NE(parse.error.find(needle), std::string::npos)
                << "wanted " << needle << " in: " << parse.error;
        }
    }
    // Nothing makes a bomber here. That is said in the trace, and is no mistake of the file's.
    EXPECT_TRUE(load_scenario_data(base + group("air", "units = [\"bomber\"]\n")).ok);
    EXPECT_TRUE(load_scenario_data(base + wave + "who = \"strike\"\nevery = 300\n").ok);
}

// ---------------------------------------------------------------- a real battle

struct Battle {
    std::vector<std::pair<Tick, Order>> issued;
    std::vector<ScriptVersion> versions;
    std::string error;
    std::string trace;
    std::string report; ///< the situation report at the end
    std::size_t most_owners{0};
    std::set<std::string> owned; ///< every kind of owner some unit had
    std::map<Tick, Ids> strike;  ///< the group called "strike", whenever it changed
    std::map<Tick, Ids> alive;   ///< the side's living tanks, at the same ticks
    Sim sim;
};

/// The enemy commander driven as the game drives it, `reloads` offered at their ticks.
Battle live(const std::string& opening_text, const std::vector<ScriptVersion>& reloads,
            Tick ticks) {
    const ScenarioParse opening = load_scenario_data(opening_text);
    EXPECT_TRUE(opening.ok) << opening.error;
    Battle run{{}, {}, {}, {}, {}, 0, {}, {}, {}, Sim::create(skirmish(kSeed, opening.data))};
    std::ostringstream trace;
    ScriptedCommander enemy;
    enemy.set_trace(&trace);
    Script script = opening.data.script;
    EXPECT_EQ(resolve_wave_sides(script, true, "[script]"), ""); // as `choose_script` does
    enemy.set_script(script, observe(run.sim, Side::Enemy));
    for (Tick t = 0; t < ticks; ++t) {
        if (t % 30 == 0) { // no think between: nothing to ask, nothing to offer
            const Observation seen = observe(run.sim, Side::Enemy);
            for (const ScriptVersion& reload : reloads) {
                if (reload.tick == t) {
                    const ScriptApply applied = apply_script_version(reload.text, enemy, seen,
                                                                     kSeed, kMapTiles, kMapTiles);
                    run.error += applied.error;
                    if (applied.ok) {
                        run.versions.push_back(reload);
                    }
                }
            }
            std::vector<Order> orders;
            enemy.think(seen, orders);
            for (const Order& order : orders) {
                run.issued.emplace_back(t, order);
                run.sim.enqueue(order);
            }
            Ids alive;
            for (const UnitView& unit : seen.own) {
                run.most_owners = std::max(run.most_owners, enemy.owner_count(unit.id));
                switch (enemy.owner_of(unit.id).what) {
                case ScriptedCommander::Owner::What::Reserve:
                    run.owned.insert("reserve");
                    break;
                case ScriptedCommander::Owner::What::Hold:
                    run.owned.insert("hold");
                    break;
                case ScriptedCommander::Owner::What::Group:
                    run.owned.insert("group");
                    break;
                case ScriptedCommander::Owner::What::Wave:
                    run.owned.insert("wave");
                    break;
                }
                if (unit.kind == UnitKind::Tank) {
                    alive.push_back(unit.id.value);
                }
            }
            for (const auto& group : enemy.plan(seen).groups) {
                Ids ids;
                for (const UnitId id : group.units) {
                    ids.push_back(id.value);
                }
                if (group.name == "strike"
                    && (run.strike.empty() || run.strike.rbegin()->second != ids)) {
                    run.strike[t] = ids;
                    run.alive[t] = alive;
                }
            }
        }
        run.sim.step();
    }
    run.trace = trace.str();
    run.report = situation_report(observe(run.sim, Side::Enemy), enemy, kMapTiles, kMapTiles);
    return run;
}

const std::string kEconomy = R"(
[script.economy]
mine  = true
build = ["tank", "scout"]
)";

/// Everything a unit can belong to, at once.
const std::string kAll = kUnits + kPoints + kEconomy + R"(
[[script.holds]]
at    = "north"
units = ["tank"]

[[script.waves]]
name  = "opener"
at    = 600
to    = "ridge"
units = ["tank", "tank"]

[[script.waves]]
name  = "raid"
at    = 900
every = 1500
from  = "built"
to    = "enemy"
units = ["scout"]
)" + kStrike + kPush;

const std::string kSecond = kPoints + R"(
[[script.holds]]
at    = "ridge"
units = ["tank", "tank"]

[script.groups.guard]
units = ["scout", "tank"]

[script.groups.strike]
units = ["tank", "tank"]
home  = "north"

[[script.waves]]
name  = "again"
delay = 900
every = 1200
who   = "strike"
to    = "enemy"
)";

const std::set<std::string> kEveryOwner{"group", "hold", "reserve", "wave"};

TEST(TaskGroupBattle, NoUnitEverHasTwoOwners) {
    PROTEKT_SLOW_TEST();
    const Battle run = live(kAll, {{6000, kSecond}, {13020, kAll}}, 20000);
    ASSERT_EQ(run.error, "");
    ASSERT_EQ(run.versions.size(), 2U);
    EXPECT_EQ(run.most_owners, 1U);
    EXPECT_EQ(run.owned, kEveryOwner) << "a battle without one of the four shows nothing about it";
}

TEST(TaskGroupBattle, TwoSwapsRederiveFromTheDumpToItsHash) {
    // The first while the strike group is out, the second once the new one has gone.
    const Battle run = live(kAll, {{2280, kSecond}, {3300, kAll}}, 3900);
    ASSERT_EQ(run.error, "");
    ASSERT_EQ(run.versions.size(), 2U);
    EXPECT_EQ(run.most_owners, 1U);
    EXPECT_EQ(run.owned, kEveryOwner);
    DumpContext context;
    context.scenario = DumpSource{"/x/groups.toml", kAll};
    context.script_versions = &run.versions;
    std::string error;
    const std::optional<Dump> dump = parse_dump(write_dump(run.sim, context), &error);
    if (!dump.has_value()) {
        FAIL() << error;
    }
    const DumpReplay rederived = rederive_dump(*dump);
    ASSERT_TRUE(rederived.ok) << rederived.error;
    EXPECT_EQ(rederived.hash, dump->hash);
    Dump without = *dump;
    without.script_versions.clear();
    EXPECT_NE(rederive_dump(without).hash, dump->hash) << "the swaps must matter to the battle";
}

TEST(TaskGroupBattle, WhyIsForTheReaderAndChangesNoOrder) {
    const std::string line = "why   = \"break the turret line before he mounts more\"\n";
    const std::string with = kUnits + kPoints + kStrike + kPush;
    std::string without = with;
    without.erase(without.find(line), line.size());
    const Battle said = live(with, {}, 2400);
    const Battle silent = live(without, {}, 2400);
    EXPECT_EQ(said.sim.state_hash(), silent.sim.state_hash());
    EXPECT_NE(said.trace.find("strike goes, 4 of 4: break the turret line before he mounts more"),
              std::string::npos)
        << said.trace;
    EXPECT_NE(said.report.find("name the push why \"break the turret line before he mounts "
                               "more\"\n"),
              std::string::npos)
        << said.report;
    EXPECT_NE(silent.report.find("name the push\n"), std::string::npos) << silent.report;
}

TEST(TaskGroupBattle, HisAcceptanceTheNewPlansGroupIsTheTanksThatLived) {
    const std::string opening = kUnits + kPoints + kStrike + kPush;
    const std::string next = kPoints + R"(
[script.groups.strike]
units = ["tank", "tank", "tank", "tank", "tank", "tank"]
home  = "north"
)";
    constexpr Tick kSwap = 2280; // three of the four live: one more minute and it is lost
    const Battle run = live(opening, {{kSwap, next}}, kSwap + 1800);
    ASSERT_EQ(run.error, "");
    // It formed: three tanks and a scout, sent home once each, to four places.
    ASSERT_FALSE(run.strike.empty());
    EXPECT_EQ(run.strike.begin()->first, 0U);
    const Ids formed = run.strike.begin()->second;
    ASSERT_EQ(formed.size(), 4U);
    std::set<std::pair<std::int32_t, std::int32_t>> seats;
    std::set<Tick> left;
    for (const auto& [tick, order] : run.issued) {
        const bool member
            = std::find(formed.begin(), formed.end(), order.unit.value) != formed.end();
        if (const auto* guard = std::get_if<orders::GuardAt>(&order.payload);
            member && tick == 0 && guard != nullptr) {
            seats.emplace(guard->x.raw, guard->y.raw);
        }
        if (member && tick < kSwap && std::holds_alternative<orders::Attack>(order.payload)) {
            left.insert(tick);
        }
    }
    EXPECT_EQ(seats.size(), 4U) << "seated apart";
    ASSERT_FALSE(left.empty());
    EXPECT_EQ(*left.begin(), 1800U) << "it went as one, at its moment";
    // The swap came while it was out: the new plan's group is every tank the side has left.
    ASSERT_TRUE(run.strike.contains(kSwap));
    Ids now = run.strike.at(kSwap);
    std::sort(now.begin(), now.end());
    EXPECT_EQ(now, run.alive.at(kSwap));
    EXPECT_TRUE(std::any_of(now.begin(), now.end(), [&](std::uint32_t id) {
        return std::find(formed.begin(), formed.end(), id) != formed.end();
    })) << "a tank that had gone out with the old one is in it";
}

} // namespace
