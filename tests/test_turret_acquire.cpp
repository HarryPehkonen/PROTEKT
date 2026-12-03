// G37: THE TURRET WITH NO TARGET. His dump (tests/data/g30, tick 10142): an enemy turret 1.5 tiles
// from him, mounted, armed, cooldown 0 -- and no target. Every candidate was refused by the
// friend probe, because the probe's bolt "hit" the enemy RECYCLER four tiles behind the turret
// whichever way it was aimed: the wheeled recycler's body is a disc of `kRecyclerBodyRadiusTiles`
// (G26), the turret stood exactly on the rim of it (a tile corner, 4.0 from the centre), and a bolt
// that leaves a solid's edge going AWAY from it was counted as having met it at its zero-length
// touch.
#include "protekt/app/dump.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

namespace protekt::sim {
namespace {

namespace fs = std::filesystem;

/// A recycler at (61,48), a turret `gap` tiles south of it, and a Constructor (a dummy that does
/// not shoot) two tiles beyond the turret. Run until the turret has stood still long enough to
/// mount; true when it picked a target at any tick of the next 60.
[[nodiscard]] bool turret_acquires(int gap) {
    Scenario scenario{};
    scenario.seed = 42;
    scenario.spawns.push_back(Spawn{UnitKind::Recycler, Side::Enemy, 61, 48});
    scenario.spawns.push_back(Spawn{UnitKind::Turret, Side::Enemy, 61, 48 + gap});
    scenario.spawns.push_back(Spawn{UnitKind::Constructor, Side::Player, 61, 50 + gap});
    Sim sim = Sim::create(scenario);
    UnitId turret{};
    for (const Unit& unit : sim.units()) {
        if (unit.kind == UnitKind::Turret) {
            turret = unit.id;
        }
    }
    for (int i = 0; i < kMountTicks + 60; ++i) {
        sim.step();
        const auto& units = sim.units();
        const auto it = std::find_if(units.begin(), units.end(),
                                     [&](const Unit& u) { return u.id == turret; });
        if (it != units.end() && it->fire_target.valid()) {
            return true;
        }
    }
    return false;
}

// A turret on the rim of a wheeled recycler's body (4.0 tiles from its centre) is not blinded by
// it.
TEST(TurretAcquire, ATurretOnTheRimOfARecyclersBodyAcquires) {
    EXPECT_TRUE(turret_acquires(kRecyclerBodyRadiusTiles));
}

// The same turret a tile further out was never in doubt: the control that says the setup is sound.
TEST(TurretAcquire, ATurretAwayFromTheRecyclerAcquires) {
    EXPECT_TRUE(turret_acquires(kRecyclerBodyRadiusTiles + 3));
}

// His dump holds exactly the geometry the two tests above recreate: the turret on the rim of the
// recycler's disc, to the raw unit. (The dump cannot be replayed to "u18 fires" any more: the fix
// changes every gun's refusals from tick 0, so the command log no longer reaches his battle --
// the same caveat as G31's. Before the fix it replayed exactly, and u18 held no target: that is
// the red this slice started from.)
TEST(TurretAcquire, HisDumpHasTheTurretOnTheRimOfTheDisc) {
    std::string text;
    const fs::path path = fs::path(PROTEKT_SOURCE_DIR) / "tests" / "data" / "g30"
                          / "protekt-dump-seed42-tick10142.txt";
    ASSERT_TRUE(app::read_file(path, text));
    const std::optional<app::Dump> dump = app::parse_dump(text);
    ASSERT_TRUE(dump.has_value());
    const auto position = [&](const std::string& prefix) {
        const std::size_t at = dump->state.find(prefix);
        EXPECT_NE(at, std::string::npos) << prefix;
        std::istringstream fields(dump->state.substr(at + prefix.size(), 40));
        long long x = 0;
        long long y = 0;
        std::string label;
        fields >> x >> label >> y;
        return std::pair{x, y};
    };
    const auto turret = position("unit 18 turret enemy alive 1 x ");
    const auto recycler = position("unit 22 recycler enemy alive 1 x ");
    EXPECT_EQ(turret.first, recycler.first);
    EXPECT_EQ(turret.second - recycler.second,
              static_cast<long long>(kRecyclerBodyRadiusTiles) * Fixed::kOne);
}

} // namespace
} // namespace protekt::sim
