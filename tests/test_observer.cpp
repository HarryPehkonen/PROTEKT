// The battle log is what a human actually reads, so its grammar is frozen too. A log that drifts
// silently is worse than no log: it makes "the battle looked right" unfalsifiable.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace {

using namespace protekt::sim;
namespace ai = protekt::ai;
namespace world = protekt::world;

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) {
            out.push_back(line);
        }
    }
    return out;
}

std::vector<std::string> tokens(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string token;
    while (in >> token) {
        out.push_back(token);
    }
    return out;
}

/// Recognises exactly the five frozen shapes. Anything else is a failure, which is the point: the
/// test fails on a log line nobody agreed to.
bool matches_grammar(const std::string& line) {
    // Token counts are the frozen grammar, not a guess:
    //   ordered  6:  tick <t> ordered unit <id> <verb>
    //   fired   10:  tick <t> fired unit <a> -> unit <s> hp <hp>
    //   killed   8:  tick <t> killed unit <s> by unit <a>
    //   status  15:  tick <t> status unit <id> <kind> side <side> pos <x> <y> hp <hp> stance <st>
    //   end      9:  end tick <t> seed <seed> units <n> hash <hash>
    const std::vector<std::string> t = tokens(line);
    const auto num = [](const std::string& s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) {
            return std::isdigit(c) != 0;
        });
    };
    const auto dec = [&num](const std::string& s) {
        const std::size_t dot = s.find('.');
        return dot != std::string::npos && num(s.substr(0, dot)) && num(s.substr(dot + 1))
               && s.substr(dot + 1).size() == 1;
    };
    if (t.size() == 6 && t[0] == "tick" && t[2] == "ordered" && t[3] == "unit") {
        return num(t[1]) && num(t[4]);
    }
    if (t.size() == 10 && t[0] == "tick" && t[2] == "fired" && t[3] == "unit" && t[5] == "->"
        && t[6] == "unit" && t[8] == "hp") {
        return num(t[1]) && num(t[4]) && num(t[7]) && num(t[9]);
    }
    if (t.size() == 8 && t[0] == "tick" && t[2] == "killed" && t[3] == "unit" && t[5] == "by"
        && t[6] == "unit") {
        return num(t[1]) && num(t[4]) && num(t[7]);
    }
    if (t.size() == 15 && t[0] == "tick" && t[2] == "status" && t[3] == "unit" && t[6] == "side"
        && t[8] == "pos" && t[11] == "hp" && t[13] == "stance") {
        return num(t[1]) && num(t[4]) && dec(t[9]) && dec(t[10]) && num(t[12]);
    }
    if (t.size() == 9 && t[0] == "end" && t[1] == "tick" && t[3] == "seed" && t[5] == "units"
        && t[7] == "hash") {
        return num(t[2]) && num(t[4]) && num(t[6]) && num(t[8]);
    }
    return false;
}

TEST(Observer, NamesAreTheFrozenLowercaseStrings) {
    EXPECT_STREQ(to_string(UnitKind::Tank), "tank");
    EXPECT_STREQ(to_string(UnitKind::Turret), "turret");
    EXPECT_STREQ(to_string(UnitKind::Factory), "factory");
    EXPECT_STREQ(to_string(Side::Player), "player");
    EXPECT_STREQ(to_string(Side::Enemy), "enemy");
    EXPECT_STREQ(to_string(Stance::Idle), "idle");
    EXPECT_STREQ(to_string(Stance::MoveTo), "move");
    EXPECT_STREQ(to_string(Stance::GuardAt), "guard");
    EXPECT_STREQ(to_string(Stance::Patrol), "patrol");
    EXPECT_STREQ(to_string(Stance::Attack), "attack");
    EXPECT_STREQ(to_string(Stance::Dead), "dead");
    EXPECT_STREQ(to_string(OrderKind::MoveTo), "move");
    EXPECT_STREQ(to_string(OrderKind::Stop), "stop");
}

TEST(Observer, EveryLineMatchesTheFrozenGrammarAndEndsWithTheHash) {
    const Scenario scenario = skirmish(42);
    const BattleLog log = run_battle(scenario, {}, 300, nullptr, nullptr);
    const std::string text = log.to_text(60);
    ASSERT_FALSE(text.empty());
    for (const std::string& line : lines_of(text)) {
        EXPECT_TRUE(matches_grammar(line)) << "unexpected log line: " << line;
    }
    const std::vector<std::string> all = lines_of(text);
    ASSERT_FALSE(all.empty());
    const std::vector<std::string> last = tokens(all.back());
    ASSERT_EQ(last.size(), 9U);
    EXPECT_EQ(last[0], "end");
    EXPECT_EQ(std::stoull(last[8]), log.final_hash) << "the summary must carry the real hash";
}

TEST(Observer, StatusLinesAppearEveryPeriodAndAlwaysAtTickZero) {
    const Scenario scenario = skirmish(42);
    const std::string text = run_battle(scenario, {}, 130, nullptr, nullptr).to_text(60);
    int at_tick_zero = 0;
    int at_tick_sixty = 0;
    for (const std::string& line : lines_of(text)) {
        const std::vector<std::string> t = tokens(line);
        if (t.size() == 15 && t[2] == "status") {
            if (t[1] == "0") {
                ++at_tick_zero;
            }
            if (t[1] == "60") {
                ++at_tick_sixty;
            }
        }
    }
    // Updated (HAULER): 22 units -- eleven a side, the scavenger joining each roster.
    EXPECT_EQ(at_tick_zero, 22) << "one status line per living unit at tick 0";
    EXPECT_EQ(at_tick_sixty, 22);
}

TEST(Observer, PositionsPrintAsTilesWithOneDecimal) {
    const Scenario scenario = skirmish(42);
    const std::string text = run_battle(scenario, {}, 1, nullptr, nullptr).to_text(0);
    // With no commander and no script nothing moves, so the whole map is whole tiles: x.0.
    ASSERT_FALSE(lines_of(text).empty());
    bool saw_decimal = false;
    for (const std::string& line : lines_of(text)) {
        const std::vector<std::string> t = tokens(line);
        if (t.size() == 15 && t[2] == "status") {
            EXPECT_NE(t[9].find('.'), std::string::npos)
                << "position without a decimal point: " << line;
            EXPECT_EQ(t[10].substr(t[10].find('.') + 1).size(), 1U) << "exactly one decimal digit";
            saw_decimal = true;
        }
    }
    EXPECT_TRUE(saw_decimal);
}

TEST(Observer, TheLoggedHashIsTheStateTheBattleActuallyEndedIn) {
    const Scenario scenario = skirmish(42);
    const Tick ticks = 200;
    const BattleLog log = run_battle(scenario, {}, ticks, nullptr, nullptr);
    Sim sim = Sim::create(scenario);
    for (Tick t = 0; t < ticks; ++t) {
        sim.step();
    }
    EXPECT_EQ(log.final_hash, sim.state_hash());
    EXPECT_EQ(log.ticks, ticks);
}

TEST(Observer, EventsAreInNonDecreasingTickOrder) {
    const Scenario scenario = skirmish(42);
    ai::ScriptedCommander player(30);
    ai::ScriptedCommander enemy(30);
    const BattleLog log = run_battle(scenario, {}, 3000, &player, &enemy);
    ASSERT_FALSE(log.events.empty());
    for (std::size_t i = 1; i < log.events.size(); ++i) {
        EXPECT_LE(log.events[i - 1].tick, log.events[i].tick);
    }
}

TEST(Observer, AScriptedBattleActuallyFights) {
    const Scenario scenario = skirmish(42);
    ai::ScriptedCommander player(30);
    ai::ScriptedCommander enemy(30);
    const BattleLog log = run_battle(scenario, {}, 3000, &player, &enemy);
    const auto count = [&log](EventKind kind) {
        return std::count_if(log.events.begin(), log.events.end(),
                             [kind](const BattleEvent& e) { return e.kind == kind; });
    };
    EXPECT_GT(count(EventKind::Fired), 0) << "with both sides commanded, shots must be exchanged";
    EXPECT_GT(count(EventKind::Killed), 0) << "3000 ticks at 6 tiles a second is time enough";
    EXPECT_GT(count(EventKind::Ordered), 0) << "orders are part of the record";
}

TEST(Observer, TheSameBattleLogsIdentically) {
    const Scenario scenario = skirmish(42);
    ai::ScriptedCommander a(30);
    ai::ScriptedCommander b(30);
    EXPECT_EQ(run_battle(scenario, {}, 600, &a, &a).to_text(60),
              run_battle(scenario, {}, 600, &b, &b).to_text(60));
}

/// A reloaded tank whose gun has nothing to shoot, and an unarmed hostile factory just beyond its
/// weapon range. A gun with a target in range fires the moment it reloads, so a shot at nothing is
/// only possible when the hostile comes into range on the SAME tick: the tank is therefore ordered
/// to advance on it, and one tick of that move carries it inside the range.
struct Approach {
    Sim sim;
    UnitId tank{};
    UnitId hostile{};
};

bool in_range(const Sim& sim, UnitId a, UnitId b) {
    const Unit& from = *sim.find(a);
    const Unit& to = *sim.find(b);
    const std::int64_t dx = static_cast<std::int64_t>(from.x.raw) - to.x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(from.y.raw) - to.y.raw;
    const std::int64_t range = profile(from.kind).weapon_range.raw;
    return dx * dx + dy * dy <= range * range;
}

Approach approach_field() {
    Scenario scenario{};
    scenario.seed = 42;
    const auto add = [&scenario](Side side, UnitKind kind, int tile_x, int tile_y) {
        Spawn spawn{};
        spawn.side = side;
        spawn.kind = kind;
        spawn.tile_x = tile_x;
        spawn.tile_y = tile_y;
        scenario.spawns.push_back(spawn);
    };
    // Round 19, L2: the factory is 8 x 8 and the placer can only seat it at (105, 100), centred
    // (109, 104); the tank stands at (97, 103), the same 12.04 tiles off as (100, 100) was from
    // the point at (112, 101).
    add(Side::Player, UnitKind::Tank, 97, 103);
    add(Side::Enemy, UnitKind::Factory, 105, 100);
    Approach out{Sim::create(scenario), {}, {}};
    out.tank = out.sim.units().at(0).id;
    out.hostile = out.sim.units().at(1).id;
    for (int t = 0; t < profile(UnitKind::Tank).cooldown_ticks; ++t) {
        out.sim.step();
    }
    return out;
}

/// Advance on the hostile, enqueue `trigger` on the same tick, step once, and return what the
/// observer called Fired. The premise is asserted: out of range before the step, in range after.
std::vector<BattleEvent> fired_while_closing_in(Approach& field, const Order& trigger) {
    EXPECT_FALSE(in_range(field.sim, field.tank, field.hostile));
    const Unit& hostile = *field.sim.find(field.hostile);
    field.sim.enqueue(Order{field.tank, orders::MoveTo{hostile.x, hostile.y}});
    field.sim.enqueue(trigger);
    const UnitSnapshot before = field.sim.units();
    field.sim.step();
    EXPECT_TRUE(in_range(field.sim, field.tank, field.hostile));
    std::vector<BattleEvent> fired;
    for (const BattleEvent& e : events_between(before, field.sim, field.sim.tick())) {
        if (e.kind == EventKind::Fired) {
            fired.push_back(e);
        }
    }
    return fired;
}

const orders::FireTowards kShotAtNothing{Fixed::from_int(-1), Fixed::zero()};

TEST(Observer, AShotAtNothingEmitsNoFiredEvent) {
    Approach field = approach_field();
    const std::vector<BattleEvent> fired
        = fired_while_closing_in(field, Order{field.tank, kShotAtNothing});
    ASSERT_EQ(field.sim.shots().size(), 1U) << "the shot at nothing really was made";
    ASSERT_EQ(field.sim.projectiles().size(), 1U);
    for (const BattleEvent& e : fired) {
        EXPECT_NE(e.subject, field.hostile) << "a shot at nothing was attributed to a unit";
    }
    EXPECT_TRUE(fired.empty());

    // The control: same field, same move, but the trigger names the hostile. THAT shot is reported.
    Approach control = approach_field();
    const std::vector<BattleEvent> named
        = fired_while_closing_in(control, Order{control.tank, orders::FocusFire{control.hostile}});
    ASSERT_EQ(named.size(), 1U);
    EXPECT_EQ(named[0].actor, control.tank);
    EXPECT_EQ(named[0].subject, control.hostile);
}

TEST(Observer, EveryShotTheSimReportsAppearsAsOneFiredEvent) {
    Approach field = approach_field();
    Sim& sim = field.sim;
    std::size_t valid_shots = 0;
    std::size_t shots_at_nothing = 0;
    std::vector<BattleEvent> fired;
    for (Tick t = 0; t < 200; ++t) {
        if (t == 0) {
            const Unit& hostile = *sim.find(field.hostile);
            sim.enqueue(Order{field.tank, orders::MoveTo{hostile.x, hostile.y}});
            sim.enqueue(Order{field.tank, kShotAtNothing});
        }
        // G100 (reversed by G111; the tests keep their trigger/Attack, which still hold): the
        // trigger (spent by each bolt) is what keeps it shooting on the way in.
        sim.enqueue(Order{field.tank, orders::FocusFire{field.hostile}});
        const UnitSnapshot before = sim.units();
        sim.step();
        const std::size_t first = fired.size();
        for (const BattleEvent& e : events_between(before, sim, t)) {
            if (e.kind == EventKind::Fired) {
                fired.push_back(e);
            }
        }
        for (const Sim::Shot& shot : sim.shots()) {
            if (!shot.target.valid()) {
                ++shots_at_nothing;
                continue;
            }
            ++valid_shots;
            const auto begin = fired.begin() + static_cast<std::ptrdiff_t>(first);
            EXPECT_TRUE(std::any_of(begin, fired.end(),
                                    [&shot](const BattleEvent& e) {
                                        return e.actor == shot.shooter && e.subject == shot.target;
                                    }))
                << "a shot the sim made has no Fired event at tick " << t;
        }
    }
    EXPECT_GT(valid_shots, 1U) << "the tank keeps shooting once it is in range";
    EXPECT_EQ(shots_at_nothing, 1U);
    EXPECT_EQ(fired.size(), valid_shots);
}

TEST(Observer, TheHoverTankPrintsAsHovertank) {
    EXPECT_STREQ(to_string(UnitKind::HoverTank), "hovertank");
    EXPECT_STREQ(to_string(UnitKind::Tank), "tank");
}

TEST(Observer, TheTwoSupportVehiclesPrintAsMortarbikeAndRockettank) {
    // Harri's ruling (2026-10-29): mortar and rocket are WEAPONS; the vehicles that carry them are
    // the mortar bike and the rocket tank. Their slots, 4 and 5, are unchanged.
    EXPECT_STREQ(to_string(UnitKind::MortarBike), "mortarbike");
    EXPECT_STREQ(to_string(UnitKind::RocketTank), "rockettank");
}

TEST(Observer, RenamingTheSupportVehiclesMovedNoRecordedBattle) {
    // Recorded on the code BEFORE the rename, with the scripted commanders on both sides. A kind's
    // index is hashed, so were 4 or 5 to move, this number would move with it.
    // RE-RECORDED 2026-10-30 for the scavenger's thick armour (60 -> 100 hp): the skirmish has
    // scavengers under fire, so their longer lives change the battle. Old value
    // 9673985124876689061 is reproduced exactly by setting `kScavengerHp` back to 60.
    // RE-RECORDED 2026-11-01 for scavenging in place: the skirmish's scavengers no longer drive to
    // scrap and home -- they stand where they are and credit the bank from inside their radar --
    // so their positions, what the guns shoot at, and the hashed `ore_` all change. Old value
    // 17892257750622002389 is the code at 57da47a (the fetch and haul); it is not reproducible by
    // a constant, because the behaviour itself was removed.
    // RE-RECORDED 2026-11-02 for the scavenger's own idle decision and the store's two rates: an
    // idle scavenger that sees a pool and no litter now walks there and deploys itself (both
    // sides), and a deployed scavenger's pool income runs at the fast or the slow beat by the
    // level. The skirmish's scavengers therefore end on pools, the bank and the capacity differ,
    // and the hash moves. Old value 11819047574427730567 is the code at df59cdb; no constant
    // restores it.
    // RE-RECORDED 2026-11-02 for the balanced pool layout: each side's half now gets its share of
    // the pools (`count / 2` a side, the odd one to a seeded side), so the same seed lays its
    // pools elsewhere and the skirmish's scavengers deploy on different ones. Old value
    // 1105521973134294600 is the code at 8c852b4 (pools drawn from the whole map); no constant
    // restores it, because the placement itself changed.
    Scenario scenario = skirmish(42);
    scenario.sight = false; // G116: played with the knowledge model off, as recorded
    ai::ScriptedCommander player(30);
    ai::ScriptedCommander enemy(30);
    const BattleLog log = run_battle(scenario, {}, 600, &player, &enemy);
    // RE-RECORDED 2026-11-03 for the shove (a vehicle is pushed aside, not driven through): the
    // skirmish's columns meet and jostle, so positions and the battle change. Old value
    // 3416926680840922879 is the code at 5cf57ed; no constant restores it, because the behaviour
    // itself changed.
    // RE-RECORDED 2026-11-03 for the vehicle identities (Harri's ruling on speed and armour): the
    // skirmish fields a mortar bike and a rocket tank a side, whose speeds (and the bike's hp)
    // changed, so they arrive and fight differently. Old value 16363647735023481582 is the code at
    // 12f8b42; it is restored exactly by putting the mortar bike's row back to 75 hp and half the
    // tank's speed and the rocket tank's to the tank's speed. Adding the four support kinds on
    // their own moved NO recorded value: that was checked by running the suite before this change.
    // RE-RECORDED 2026-11-03 for the Mortar Bike's shoot-and-scoot: the skirmish fields a bike a
    // side and each now relocates after every shot, so positions and the battle change. Old value
    // 14972474625954707253 is the code at 22e481f; no constant restores it, because the behaviour
    // itself changed.
    // RE-RECORDED 2026-11-04 for hold-fire (everybody tries to avoid friendly fire): a gun whose
    // shot would hurt a friend no longer takes it, and the skirmish's columns stand within a bolt's
    // half-tile of one another, so most of them hold fire from tick ~451. Old value
    // 11108029709689596683 is the code at 39c2fc8; no constant restores it, because the behaviour
    // itself changed.
    // RE-RECORDED 2026-11-04 for the dearer shove (two thirds of the pusher's speed, was a half).
    // Old value 16838413708508611782 is the code at dbb4adb; it is restored exactly by putting
    // the shove back to 1/2.
    // RE-RECORDED 2026-11-08 for the scavenger's trip (AR): the skirmish fields scavengers and its
    // wrecks leave litter, which a scavenger now DRIVES to and takes at the pile instead of taking
    // from where it stood, so positions (and with them the battle) change. Old value
    // 369972452760822632 is the code at bc4592e; no constant restores it, because the behaviour
    // itself changed. No battle without a scavenger moved.
    // RE-RECORDED 2026-11-13 for round 19, L2: the factory and the deployed recycler are 8 x 8, so
    // the skirmish's cluster is seated round them differently. Old value 16859089903070589840 is
    // the code at 1a326d6; restored exactly by taking the 8 x 8 back off them.
    // RE-RECORDED, N5 (what may pass a building is its DRAWN box, not its footprint square, and the
    // box is its hit shape): the skirmish's 8 x 8 factory and recycler are drawn 6 x 6, so units
    // pass on the ring and bolts cross it. Old value 17537682838890731493 is the code at ccd8a52;
    // restored exactly by taking `drawn_box` back to `footprint_around` in `building_stops_units`
    // and in the projectile's building test.
    // RE-RECORDED, N9 (a gun chooses its target on a 15-tick beat and keeps it between beats; the
    // kept target is also part of the hash, while it holds one): old value 4779961287007640719 is
    // the code at d47c427; restored exactly by `kThinkBeatTicks` = 1 together with taking
    // `Unit::fire_target` back out of `Sim::state_hash` (with it left in, beat 1 hashes differently
    // from before although the battle is the same, which is why this moved at all as well).
    // RE-RECORDED, M1 (the slope): the armies cross hill country at graded speeds, route round
    // cliffs and slide off steep ground, so positions and the battle change. Old value
    // 7379383617975902502 is the code at 130ac0d; restored exactly by neutralising the slope
    // (`kClimbLimit` and `kSlideThreshold` out of reach, `kGradeSpan` huge): the hash returned to
    // that number and the 69-shot stream below to its 69 rows.
    // RE-RECORDED, G1 (go around): old value 8803758361435364308 is the code at 20ec749. Two
    // things moved it: the armies take different routes (the fired stream below is the proof), and
    // a unit's route now carries a failure, a stall count and a goal kind in the hash. Restored
    // exactly by reverting the planner and the hash lines to that commit.
    // RE-RECORDED, G5 (the wall at every angle, and one limit): old value 7087612991536747485 is
    // the code at 9d6da50. Two changes move it, each on its own: the CLIMB RULE (a cliff is decided
    // by height at every angle, the limit is 38 -- derived from the slide physics, was a free 40 --
    // and the planner asks the mover's rule instead of its own estimate) gives 5249008759450368054
    // with nothing else changed; THE GROUND OF THE TICK (the slide reads the tile the unit stood on
    // when the tick began, as the grade does) takes it to the value below. Restored exactly by
    // reverting steering.hpp, route.hpp and sim.cpp's `slide` to 9d6da50. Two runs of the new
    // recording give the same value.
    // RE-MEASURED, G6 (the press: one force from the gradient, and the wall falls out of it): old
    // value 10843871789041013380 is the code at 896f2e5, reproduced exactly by running this battle
    // on that tree. A HILL-TRAVEL scenario: the two armies march across the hill country of seed 42
    // to meet, at the speeds the press now sets on every slope, and by the routes its wall allows.
    // So they meet at different ticks and fight a different battle (14 shots in these 600 ticks,
    // was 2). Two runs of the new recording give the same value.
    // RE-MEASURED, G7 (gravity and friction; the drawn triangles): old value 6519910212246504653
    // is the code at 44bcc4a, restored exactly by
    // compiling G6's quad-mean ground and G6's parked drift back in (temporary toggles, removed),
    // which brought every one of this slice's six moved recordings back to its old value. BOTH move
    // it: the triangles alone give 12371405600600352444; the roll -- a unit nobody drives on ground
    // steeper than friction holds (25.6 a tile; seed 42's hill country is 13 percent such ground)
    // now rolls, where G6 held it on all it could climb -- takes it to the value below. Two runs
    // agree.
    // RE-RECORDED, G13 (THE MOVER STEPS ASIDE: a friend in the way is planned round and stepped
    // round, never shoved or passed through; a foe is still shoved): old value 1251546583043449127
    // is the code at 4766738, reproduced exactly by running this battle on that tree's sim.cpp.
    // The skirmish's columns stand a tile apart, so friends meet from the second tick (the player
    // hover tank and its recycler, seed 42). Each of the three parts moves it on its own: stepping
    // aside alone (both plans compiled out) gives 17386435677132346753; without the order-time
    // plan round standing friends 11830973934124801985; without the re-plan at contact
    // 10633725927224067140; all three, the value below. Two runs, in two processes, agree.
    // RE-RECORDED, G24 (THE KNIFE EDGE, `route_detail::drivable_cone`): old value
    // 12391420484396401131 is the code at 93efa19, restored exactly with both of G24's parts
    // compiled out (temporary toggles, removed). The cone alone moves it, to the value below; the
    // detour budget's tiers alone leave it at the old value -- no plan round a friend in this
    // battle runs out of 2048 tiles. Routes are hashed, and the cone changes routes over seed 42's
    // steepest faces. Two runs, in two processes, agree.
    // RE-RECORDED, G26 (THE RECYCLER IS SOLID IN EVERY FORM): old value 512650040893747801 is the
    // code at 80ab5a9, restored exactly with G26's three parts compiled out (temporary toggles,
    // removed). The SPAWN alone (each recycler placed clear of its neighbours) gives
    // 14132989872177757718; the BODY alone (the wheeled recycler solid to the mover and the
    // bolt) gives 13055451973116532093; the HEIGHT alone (`body_height_of(Recycler)` 2.5 m to
    // 7.02 m) leaves the old value; all three, the value below. Two runs agree.
    // RE-RECORDED, G31 (THE PRESS PRICES THE PLAN, `route_detail::press_cost_of`): old value
    // 2588353865928634572 is the code at 0051631, restored exactly with the cost compiled out (a
    // temporary toggle, removed). A hill-travel battle: every route over seed 42's slopes now
    // keeps to the gentler ground where it can, and routes are hashed. Two runs agree.
    // RE-RECORDED 2026-12-18, G104 (the scavenger's armour doubles, 100 -> 200 hp): the skirmish
    // has scavengers under fire, so their longer lives change the battle. Old value
    // 12799220118523215333 is the code at 1288a35; restored exactly by setting `kScavengerHp` back
    // to `kTankHp`.
    // RE-RECORDED, G117 (UNITS TAKE THEIR OWN ROOM, `body_radius`): old value 15490111716457789917
    // is restored exactly with the turret's and the scavenger's radii set back to the tank's (a
    // temporary toggle, removed). The skirmish's scavengers and turrets now keep a tile between
    // their centres, not three quarters of one, so they stand and step aside differently. The
    // turret-only and scavenger-only splits were not run. Two runs agree.
    // RE-RECORDED, G185 (EVERY KIND'S RADIUS COVERS ITS DRAWING): old value 1765036515580362595 is
    // restored exactly with the radii G185 changed set back to the tank's (a temporary toggle,
    // removed); the radii alone give the value below, and the slice's other parts leave it.
    EXPECT_EQ(log.final_hash, 7776756989426652402ULL);
}

TEST(Observer, TheFiredStreamForAScriptedBattleIsUnchanged) {
    // First recorded on the code BEFORE shots() existed, when Fired was still inferred from a
    // cooldown diff; RE-RECORDED for E9a, when the player gained a fourth unit (the hover tank,
    // id 4): every id after it moved up one and the battle itself changed. Columns: tick, actor,
    // subject, subject_hp.
    // RE-RECORDED again for R3a: the enemy gained its own hover tank (id 11), so the battle
    // changed.
    // RE-RECORDED for R3b2: each side gained a mortar bike and a rocket tank (ids 8, 9 and 17, 18),
    // so every enemy id moved up two; the ticks, the pairs and the hp are exactly R3a's -- the four
    // support weapons fire nothing in these 600 ticks. RE-RECORDED for NAV1 (B2 -> B3): units now
    // follow an A* route round craters instead of steering at the goal, so they reach each other
    // earlier and by different paths; the stream is a different battle (first shot 438, 68 shots).
    // RE-RECORDED for F1 (B4 -> B5): the scripted commander now orders its mortar bike and rocket
    // tank (ids 8, 9 and 17, 18) to attack too, so they walk to range and fire; 69 shots.
    // RE-RECORDED for RB1b: each side gained a recycler (ids 10 and 20), appended after the rocket
    // tank, so every enemy id moved up one; the ticks, the pairs and the hp are exactly F1's -- the
    // unarmed recycler fires nothing and is shot at by nobody in these 600 ticks.
    // RE-RECORDED for the shotgun slice: a bolt now hits ANY living unit in its way, its own side
    // included (friendly fire), so a unit standing in a friend's line of fire shields what is
    // behind it and the battle is a different one; 70 shots.
    // RE-RECORDED, G31 (THE PRESS PRICES THE PLAN, `route_detail::press_cost_of`): the stream has
    // 105 shots (was 117). Old stream: the code at 0051631, restored exactly (all 117 rows) with
    // the cost compiled out (a temporary toggle, removed): the columns route over the gentler
    // ground and meet and fight on other ticks. Two runs agree.
    struct Expected {
        Tick tick;
        std::uint32_t actor;
        std::uint32_t subject;
        std::uint16_t hp;
    };
    // REMAPPED for HAULER (not re-recorded): a scavenger joins both rosters -- player id 10, enemy
    // id 21 -- so the player's recycler moves 10 -> 11 and every enemy id moves up one, its
    // recycler 20 -> 22. Every tick, pair and hp below is the shotgun slice's, transformed by
    // exactly that map and then checked row by row against the run: 70 of 70 rows match, so this
    // is the SAME battle with shifted ids -- the unarmed scavenger neither fires nor is hit in
    // these 600 ticks -- and no golden was thrown away.
    // RE-RECORDED 2026-11-03 for the shove: a vehicle can no longer be driven through another, it
    // is pushed aside at the pusher's half speed, so units meeting on the way to the fight arrive
    // at different ticks. The first five shots (ticks 438-453) are unchanged; from the sixth the
    // battle is a different one, and it has 71 shots (was 70). Old stream: the code at 5cf57ed.
    // RE-RECORDED 2026-11-03 for the vehicle identities: the skirmish fields a mortar bike and a
    // rocket tank a side, and the bike is now thin (75 -> 40 hp) and quick (half the tank's speed
    // -> 5/4), the rocket tank slower (the tank's speed -> 3/4), so they reach the fight at
    // different ticks and the whole stream differs from the first shot (tick 430, was 438). It has
    // 71 shots, as before. Old stream: the code at 12f8b42.
    // RE-RECORDED 2026-11-03 for the Mortar Bike's shoot-and-scoot: a bike that fires now drives to
    // another spot while it reloads, so every shot after its first comes from a different place.
    // The first three shots (ticks 430-435) are unchanged -- the enemy bike's first shot is the
    // last thing that happens before the first relocation -- and from the fourth the battle is a
    // different one: 73 shots (was 71). Old stream: the code at 22e481f.
    // RE-RECORDED 2026-11-04 for hold-fire: a gun whose shot would hurt a friend holds fire, and
    // the skirmish's columns stand within a bolt's half-tile of one another, so from tick ~451
    // most of them go quiet. The first three shots (ticks 430-435) are unchanged; it has 21 shots
    // (was 73). Old stream: the code at 39c2fc8.
    // RE-RECORDED 2026-11-04 for the dearer shove (two thirds of the pusher's speed, was a half): a
    // pusher is quicker, so the columns meet earlier and jostle differently. First shot tick 425
    // (was 430); 46 shots (was 21). Old stream: the code at dbb4adb; restored exactly by putting
    // the shove back to 1/2.
    // RE-RECORDED 2026-11-13 for round 19, L2 (the owner: "we also need to scale the factory and
    // recycler, including a deployed recycler"): the skirmish's factory is 8 x 8 now, so the
    // placer seats the cluster round it differently and the two sides meet on different ticks. The
    // stream has 62 shots (was 46) and its first is on tick 426 (was 425). Old stream: the code at
    // 1a326d6 (first row {425, 19, 2, 100}; last {597, 2, 15, 52}); restored exactly by taking the
    // 8 x 8 off the factory and the deployed recycler (`has_footprint(UnitKind::Factory)`,
    // `kDeployedRecyclerFootprint`).
    // RE-RECORDED, N5 (what may pass a building is its DRAWN box, not its footprint square; the box
    // is the hit shape too): the skirmish's factory and deployed recycler are 8 x 8, drawn 6 x 6,
    // so units drive on the ring round them and a bolt crosses it. The stream has 64 shots (was
    // 62). Old stream: the code at ccd8a52 (first row {426, 19, 2, 100}; last {599, 14, 3, 12});
    // restored exactly by taking `drawn_box` back to `footprint_around` in `building_stops_units`
    // and in the projectile's building test.
    // RE-RECORDED, N9 (a gun chooses its target, and proves a line to it, on a 15-tick beat --
    // `kThinkBeatTicks` -- and keeps it between beats; before, every ready gun searched every
    // tick): the first shot is on tick 431 (was 426) because a gun that comes into range finds its
    // target on its next beat rather than that tick, and the battle is a different one from there:
    // 69 shots (was 64). Old stream: the code at d47c427 (first row {426, 19, 2, 100}; last {596,
    // 13, 8, 24}); restored exactly by `kThinkBeatTicks` = 1.
    // RE-RECORDED, M1 (the slope: uphill costs speed, downhill grants it, a cliff is a wall, a
    // steep slope slides what stands on it): the battle is a different one. The armies cross hill
    // country at graded speeds and route round cliffs, so they meet later: NO shot is fired in the
    // first 600 ticks (it was 69 shots, first {431, 19, 2, 100}, last {599, 1, 15, 92} -- the
    // stream of the code at 130ac0d; reproduced EXACTLY, all 69 rows, by neutralising the slope:
    // `kClimbLimit` and `kSlideThreshold` set out of reach and `kGradeSpan` huge). So the horizon
    // moved from 600 to 900 ticks, or this would pin an empty list: the stream has 59 shots now,
    // the first on tick 607.
    // RE-RECORDED, M3 (fire respects the ground: a lob's line is tested against the ARC the shell
    // will fly, so a mortar no longer fires -- or keeps a target -- whose shell would come down in
    // a hill): the stream has 58 shots (was 59). Old stream: the code at 205bfed (first row {607,
    // 8, 15, 100}; last {899, 1, 14, 44}); restored exactly, all 59 rows, by making `has_line_from`
    // answer true for a gravity weapon again. The first row is unchanged; from tick 652 mortar 8
    // aims at a different target (12, not 13) because it has no arc to the old one.
    // RE-RECORDED, G1 (go around: a route the mover can follow -- it keeps clear of the ramp's
    // rim and of ground the slide throws a unit off, and a goal no tile can hold or enter is
    // approached, not pressed on): the armies take different routes across the hill country, so the
    // stream has 50 shots (was 58), the first on tick 502 (was 607) and the last on tick 872 (was
    // 899). Old stream: the code at 20ec749 (first row {607, 8, 15, 100}; last {899, 1, 14, 36});
    // restored exactly, all 58 rows, by reverting the planner (route.hpp, steering.hpp, sim.cpp's
    // `update_route`/`steer`) to that commit.
    // RE-RECORDED, G5 (the wall at every angle, and one limit): the armies climb by a different
    // rule -- a cliff is decided by HEIGHT at every angle, the limit is 38 (derived from the slide
    // physics; it was a free 40), the planner asks the mover's own rule (`climbable`), and the
    // slide reads the ground the unit stood on when the tick began -- so they take other ways over
    // the hill country and the stream has 67 shots (was 50), the first on tick 562 (was 502) and
    // the last on tick 898 (was 872). With the climb rule alone the stream has 65; the slide change
    // moves it the rest. Old stream: the code at 9d6da50 (first row {502, 8, 12, 100}; last
    // {872, 13, 2, 60}); restored exactly by reverting steering.hpp, route.hpp and sim.cpp's
    // `slide` to that commit. Two runs of the new recording printed byte-identical streams.
    // RE-MEASURED, G6 (the press: one force from the gradient, and the wall falls out of it): a
    // HILL-TRAVEL scenario. The armies cross seed 42's hill country to meet, at the speeds the
    // press sets on every slope and by the routes its wall allows, so they meet and fight
    // differently. The stream has 114 shots (was 67); the first is on tick 532 (was 562) and the
    // last on tick 899 (was 898). Old stream: the code at 896f2e5 (first row {562, 8, 15, 100};
    // last {898, 2, 13, 28}), reproduced exactly, all 67 rows, by running this battle on that tree.
    // Two runs of the new recording printed byte-identical streams (md5 c02715e0...).
    // RE-MEASURED, G7 (gravity and friction; the drawn triangles): a HILL-TRAVEL scenario again.
    // The armies press up the drawn triangles, not the quads' mean slopes, and a unit that stops on
    // ground friction does not hold (past 25.6 a tile) rolls down it, so they stand and fight
    // differently: 129 shots (was 114); the first is still on tick 532, at unit 13 (was 15), and
    // the last on tick 899 (was {899, 1, 14, 76}). Old stream: the code at 44bcc4a (first row {532,
    // 8, 15, 100}), restored exactly by
    // compiling G6's quad-mean ground and G6's parked drift back in (temporary toggles, removed),
    // which brought every one of this slice's six moved recordings back to its old value. With the
    // triangles alone the stream also has 129 shots. Two runs of the new recording, in two
    // processes, printed byte-identical streams (md5 53db2ad0810ca361037ee46f74822bab).
    // RE-RECORDED, G13 (THE MOVER STEPS ASIDE): a friend is no longer shoved -- the mover plans
    // round standing friends, re-plans when one is in its way, and steps round it -- so the columns
    // leave their cluster and meet by other ways: 112 shots (was 129); the first is on tick 562
    // (was 532), the last {899, 1, 14, 52}. Old stream: the code at 4766738 (first row {532, 8, 13,
    // 100}), reproduced exactly, all 129 shots, by running this battle on that tree's sim.cpp.
    // Stepping aside alone gives 120 shots, without the order-time plan 111, without the re-plan at
    // contact 117. Two runs of the new recording, in two processes, printed byte-identical streams
    // (md5 aa87cb3a1f56e2be1a9b3d4eb6c1a738).
    // RE-RECORDED, G24 (THE KNIFE EDGE: the planner opens an edge only if the mover drives it at
    // the edge's heading AND turned atan(1/2) either way, `route_detail::drivable_cone`): seed 42's
    // hill country has faces a unit climbs only dead on the grid heading, and routes no longer go
    // over them, so the columns meet by other ways: 117 shots (was 112). The first five shots
    // (to tick 597) are unchanged; from the sixth the battle is a different one (was {598, 2, 13,
    // 84}), the last {899, 1, 14, 100}. Old stream: the code at 93efa19, restored exactly with both
    // of G24's parts compiled out (temporary toggles, removed); the cone alone gives the new
    // stream, the detour budget's tiers alone change nothing here. Two runs of the new recording,
    // in two processes, printed byte-identical streams (md5 287ef9cef21b87c847e64c639d06be27).
    // RE-RECORDED, G107 (A FRIEND IN THE LANE IS A REASON TO MOVE): an attacker whose lane to its
    // named target is blocked by a friend's body now steps aside to a tile with a clear one
    // (`has_open_lane_from`, the one predicate `steer` and `firing_spot` both ask) instead of
    // standing silent behind it: 113 shots (was 105); the first 22 shots (to tick 646) are
    // unchanged, the last is {885, 15, 8, 40} (was {899, 1, 15, 20}). Old stream: the code at
    // 2f7a747, restored exactly, all 105 rows, by putting `steer`'s trigger back to the
    // terrain-only `has_line` (a temporary toggle, removed); with it back, two runs in two
    // processes printed byte-identical streams (md5 of the printed rows 72f1bda5...).
    // RE-RECORDED, G185 (EVERY KIND'S RADIUS COVERS ITS DRAWING): the radii that were short of
    // their drawing are larger, so the columns stand and step aside differently: 122 shots (was
    // 113); the first is still on tick 562, at unit 19 (was 13), the last {898, 2, 14, 60} (was
    // {885, 15, 8, 40}). Old stream restored exactly with the radii set back (a temporary toggle,
    // removed); the slice's other parts change nothing here. Two runs, in two processes, printed
    // identical streams.
    static const std::vector<Expected> kExpected = {
        {562, 8, 19, 40},  {566, 19, 8, 40}, {587, 13, 8, 40},  {588, 12, 8, 40},
        {602, 13, 8, 40},  {603, 12, 8, 40}, {607, 8, 19, 40},  {611, 19, 8, 40},
        {613, 2, 13, 84},  {617, 13, 8, 40}, {618, 12, 8, 40},  {627, 3, 19, 40},
        {628, 2, 13, 84},  {630, 15, 8, 40}, {632, 13, 3, 84},  {633, 12, 8, 40},
        {641, 4, 19, 40},  {642, 3, 19, 40}, {643, 2, 19, 40},  {645, 15, 8, 40},
        {646, 14, 8, 40},  {647, 13, 3, 84}, {652, 8, 19, 32},  {656, 4, 19, 32},
        {656, 19, 8, 40},  {657, 3, 19, 32}, {658, 2, 19, 32},  {659, 1, 12, 100},
        {662, 13, 3, 76},  {663, 12, 3, 76}, {671, 4, 12, 100}, {672, 3, 12, 100},
        {673, 2, 13, 68},  {674, 1, 13, 68}, {675, 15, 3, 68},  {676, 14, 3, 68},
        {677, 13, 3, 68},  {678, 12, 3, 68}, {686, 4, 19, 8},   {687, 3, 19, 8},
        {688, 2, 13, 68},  {689, 1, 13, 68}, {690, 15, 3, 68},  {691, 14, 3, 68},
        {692, 13, 3, 68},  {693, 12, 3, 68}, {697, 8, 15, 84},  {701, 4, 15, 84},
        {701, 19, 3, 44},  {702, 3, 15, 84}, {703, 2, 15, 84},  {704, 1, 15, 84},
        {705, 15, 3, 44},  {706, 14, 3, 44}, {707, 13, 3, 44},  {708, 12, 3, 44},
        {716, 4, 15, 68},  {717, 3, 15, 68}, {718, 2, 15, 68},  {719, 1, 15, 68},
        {720, 15, 3, 28},  {721, 14, 3, 28}, {722, 13, 3, 28},  {723, 12, 3, 28},
        {731, 4, 15, 36},  {732, 3, 15, 36}, {733, 2, 15, 36},  {734, 1, 15, 36},
        {735, 15, 3, 12},  {736, 14, 3, 12}, {737, 13, 4, 68},  {738, 12, 4, 52},
        {746, 4, 15, 4},   {748, 2, 15, 4},  {749, 1, 12, 76},  {751, 14, 4, 36},
        {752, 13, 4, 36},  {753, 12, 4, 36}, {757, 8, 14, 92},  {761, 4, 12, 76},
        {764, 1, 13, 20},  {766, 14, 4, 20}, {767, 13, 4, 20},  {768, 12, 4, 20},
        {778, 2, 13, 20},  {779, 1, 13, 20}, {781, 14, 1, 100}, {782, 13, 1, 100},
        {783, 12, 1, 100}, {793, 2, 13, 12}, {794, 1, 13, 12},  {796, 14, 1, 100},
        {797, 13, 1, 100}, {798, 12, 1, 92}, {802, 8, 14, 76},  {808, 2, 12, 60},
        {809, 1, 12, 60},  {811, 14, 1, 76}, {813, 12, 1, 76},  {823, 2, 12, 60},
        {824, 1, 12, 60},  {826, 14, 1, 52}, {828, 12, 1, 52},  {838, 2, 12, 44},
        {839, 1, 12, 44},  {841, 14, 8, 40}, {843, 12, 1, 36},  {847, 8, 14, 60},
        {853, 2, 12, 28},  {854, 1, 12, 28}, {856, 14, 8, 40},  {858, 12, 1, 20},
        {868, 2, 12, 12},  {869, 1, 12, 12}, {871, 14, 8, 40},  {873, 12, 1, 12},
        {883, 2, 14, 60},  {884, 1, 14, 60}, {886, 14, 1, 4},   {892, 8, 14, 60},
        {895, 20, 8, 40},  {898, 2, 14, 60},
    };
    Scenario scenario = skirmish(42);
    scenario.sight = false; // G116: played with the knowledge model off, as recorded
    ai::ScriptedCommander player(30);
    ai::ScriptedCommander enemy(30);
    const BattleLog log = run_battle(scenario, {}, 900, &player, &enemy);
    std::vector<Expected> got;
    for (const BattleEvent& e : log.events) {
        if (e.kind == EventKind::Fired) {
            got.push_back(Expected{e.tick, e.actor.value, e.subject.value, e.subject_hp});
        }
    }
    ASSERT_EQ(got.size(), std::size(kExpected));
    for (std::size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].tick, kExpected.at(i).tick) << "event " << i;
        EXPECT_EQ(got[i].actor, kExpected.at(i).actor) << "event " << i;
        EXPECT_EQ(got[i].subject, kExpected.at(i).subject) << "event " << i;
        EXPECT_EQ(got[i].hp, kExpected.at(i).hp) << "event " << i;
    }
}

TEST(ObserverPacking, KindIsSixBitsSideTwoStanceEight) {
    EXPECT_EQ(pack_unit_attrs(UnitKind::HoverTank, Side::Enemy, Stance::Follow),
              3U | (1U << 6) | (6U << 8));
    EXPECT_EQ(pack_unit_attrs(UnitKind::Tank, Side::Player, Stance::Idle), 0U);
}

TEST(ObserverPacking, EveryRealKindSideAndStanceRoundTrips) {
    for (int k = 0; k < kUnitKindCount; ++k) {
        for (const Side side : {Side::Player, Side::Enemy}) {
            for (int st = 0; st <= static_cast<int>(Stance::Follow); ++st) {
                const auto kind = static_cast<UnitKind>(k);
                const auto stance = static_cast<Stance>(st);
                const std::uint16_t packed = pack_unit_attrs(kind, side, stance);
                EXPECT_EQ(unpack_unit_kind(packed), kind);
                EXPECT_EQ(unpack_unit_side(packed), side);
                EXPECT_EQ(unpack_unit_stance(packed), stance);
            }
        }
    }
}

TEST(ObserverPacking, SyntheticKindsUpToSixtyThreeRoundTripWithoutBleedingIntoSide) {
    for (unsigned k = 0; k < 64; ++k) {
        const std::uint16_t packed
            = pack_unit_attrs(static_cast<UnitKind>(k), Side::Enemy, Stance::Dead);
        EXPECT_EQ(static_cast<unsigned>(unpack_unit_kind(packed)), k);
        EXPECT_EQ(unpack_unit_side(packed), Side::Enemy);
        EXPECT_EQ(unpack_unit_stance(packed), Stance::Dead);
    }
}

TEST(ObserverPacking, AKindPastTheTableIsPrintedUnknownNotCrashed) {
    EXPECT_STREQ(to_string(static_cast<UnitKind>(63)), "unknown");
}

/// A BUILD GROWS THE UNIT TABLE (C4). `events_between` returned NOTHING whenever the two sizes
/// disagreed, on the written assumption that the sim never resizes its table -- an assumption C4's
/// build made false the moment a factory started appending tanks, so every shot and kill of a build
/// tick was silently dropped out of the replay log and out of the sound. A table that GREW is the
/// same battle with one more unit on the END; only a table that SHRANK is a snapshot of something
/// else.
TEST(Observer, AGrownTableIsStillTheSameBattleAndItsEventsAreReported) {
    // A tank firing at a hostile factory, with an unarmed hauler parked far away and spawned LAST:
    // the last entry of the unit table is then a unit no shot or impact of the fight mentions,
    // which is what makes a shorter snapshot safe to diff -- dropping the last entry shortens the
    // table exactly the way a build lengthens it, without moving any other unit's index.
    protekt::sim::Scenario scenario;
    scenario.seed = 7;
    scenario.spawns.push_back(Spawn{UnitKind::Tank, Side::Player, 108, 100});
    scenario.spawns.push_back(Spawn{UnitKind::Factory, Side::Enemy, 112, 101});
    scenario.spawns.push_back(Spawn{UnitKind::Scavenger, Side::Player, 20, 20});
    Sim sim = Sim::create(scenario);
    const UnitId shooter = sim.units().at(0).id;
    const UnitId mark = sim.units().at(1).id;
    const UnitId parked = sim.units().back().id;

    bool checked = false;
    for (int i = 0; i < 900 && !checked; ++i) {
        const UnitSnapshot before = sim.units();
        // The tank is ordered onto the factory every tick: in range, the order arms a shot, which
        // is how this rig gets a tick with something to report.
        const Unit* target = sim.find(mark);
        ASSERT_NE(target, nullptr);
        sim.enqueue(Order{shooter, orders::FireTowards{target->x, target->y}});
        sim.step();
        const std::vector<BattleEvent> events = events_between(before, sim, sim.tick());
        if (events.empty()) {
            continue;
        }
        bool mentions_parked = false;
        for (const BattleEvent& e : events) {
            if (e.actor == parked || e.subject == parked) {
                mentions_parked = true;
            }
        }
        if (mentions_parked) {
            continue;
        }
        UnitSnapshot grown = before;
        grown.pop_back();
        // The same events, not none: the guard must not swallow a tick just because a build added a
        // unit to the end of the table on it.
        const std::vector<BattleEvent> after_the_build = events_between(grown, sim, sim.tick());
        EXPECT_FALSE(after_the_build.empty())
            << "a tick whose table grew (a build) must still report its events";
        EXPECT_EQ(after_the_build.size(), events.size());
        checked = true;
    }
    ASSERT_TRUE(checked) << "the rig must produce a tick with events that ignore the parked hauler";
}

} // namespace
