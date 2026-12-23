// G136: ONE NAME FOR ONE THING. A deployed turret is a turret in every count. The pairing of a
// kind with the form it deploys into is ONE table (`kDeployPairs`, units.hpp); the sim's own
// deploy transitions and the situation report's counts both read it, so they cannot drift.
#include <gtest/gtest.h>

#include <string>

#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace {

using namespace protekt::sim;

TEST(DeployPairs, EveryKindThatHasADeployedFormAnswersWithIt) {
    EXPECT_EQ(deployed_form(UnitKind::Turret), UnitKind::DeployedTurret);
    EXPECT_EQ(deployed_form(UnitKind::Scavenger), UnitKind::DeployedScavenger);
    EXPECT_EQ(deployed_form(UnitKind::Recycler), UnitKind::DeployedRecycler);
    EXPECT_TRUE(has_deployed_form(UnitKind::Turret));
    EXPECT_TRUE(has_deployed_form(UnitKind::Scavenger));
    EXPECT_TRUE(has_deployed_form(UnitKind::Recycler));
}

TEST(DeployPairs, TheDeployedFormsNameTheirPlainKind) {
    EXPECT_EQ(plain_form(UnitKind::DeployedTurret), UnitKind::Turret);
    EXPECT_EQ(plain_form(UnitKind::DeployedScavenger), UnitKind::Scavenger);
    EXPECT_EQ(plain_form(UnitKind::DeployedRecycler), UnitKind::Recycler);
    EXPECT_EQ(asset_kind(UnitKind::DeployedTurret), UnitKind::Turret);
    EXPECT_EQ(asset_kind(UnitKind::Turret), UnitKind::Turret);
    EXPECT_TRUE(is_deployed_form(UnitKind::DeployedTurret));
    EXPECT_FALSE(is_deployed_form(UnitKind::Turret));
}

TEST(DeployPairs, EveryKindAnswersAndOnlyTheThreePairsMove) {
    int pairs = 0;
    for (int i = 0; i < kUnitKindCount; ++i) {
        const auto kind = static_cast<UnitKind>(i);
        const std::string name = to_string(kind);
        if (has_deployed_form(kind)) {
            ++pairs;
            EXPECT_NE(deployed_form(kind), kind) << name;
            EXPECT_EQ(plain_form(deployed_form(kind)), kind) << name;
            EXPECT_EQ(asset_kind(deployed_form(kind)), kind) << name;
            EXPECT_FALSE(is_deployed_form(kind)) << name;
        } else {
            EXPECT_EQ(deployed_form(kind), kind) << name; // no form: itself
            EXPECT_EQ(asset_kind(kind), is_deployed_form(kind) ? plain_form(kind) : kind) << name;
        }
        EXPECT_EQ(asset_kind(asset_kind(kind)), asset_kind(kind)) << name; // idempotent
    }
    EXPECT_EQ(pairs, 3);
    // a kind with no deployed form answers itself, whatever it is
    EXPECT_EQ(deployed_form(UnitKind::Tank), UnitKind::Tank);
    EXPECT_EQ(asset_kind(UnitKind::Factory), UnitKind::Factory);
}

// The sim's own transition IS the table: a scenario turret that deploys becomes what the table
// says, and takes down to what the table says.
TEST(DeployPairs, TheSimsDeployTransitionReadsTheTable) {
    ScenarioData data;
    data.groups.push_back(Group{UnitKind::Turret, 1, 0, 0});
    Sim sim = Sim::create(skirmish(42, data));
    UnitId id{};
    for (const Unit& u : sim.units()) {
        if (u.kind == UnitKind::Turret) {
            id = u.id;
        }
    }
    ASSERT_NE(id.value, 0U);
    const Unit* turret = nullptr;
    for (const Unit& u : sim.units()) {
        if (u.id == id) {
            turret = &u;
        }
    }
    sim.enqueue(Order{id, orders::Deploy{turret->x.floor_int(), turret->y.floor_int()}});
    for (int t = 0; t < kTurretDeployTicks + 5; ++t) {
        sim.step();
    }
    for (const Unit& u : sim.units()) {
        if (u.id == id) {
            EXPECT_EQ(u.kind, deployed_form(UnitKind::Turret));
        }
    }
    sim.enqueue(Order{id, orders::Undeploy{}});
    for (int t = 0; t < kTurretUndeployTicks + 5; ++t) {
        sim.step();
    }
    for (const Unit& u : sim.units()) {
        if (u.id == id) {
            EXPECT_EQ(u.kind, plain_form(UnitKind::DeployedTurret));
        }
    }
}

} // namespace
