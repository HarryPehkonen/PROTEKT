#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/side_manager.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// THE SCRIPTED SIDES OF A DUMP, THINKING AT ITS REPLAY'S SIDE: the Enemy's commander, a watch's
/// Player's too (G176), and their managers -- bound as the battle bound them, asked at every tick
/// it asked them, and given each recorded script version at its tick. What is done with their
/// orders is the caller's: a load drops them (the log has the real ones), `rederive_dump` plays
/// them.
class ThinkingAlong {
public:
    /// `dump` outlives it.
    explicit ThinkingAlong(const Dump& dump) : dump_(&dump) {}

    /// At tick zero, with the map's ground installed and `data` as the battle was built from. The
    /// refusal when a side's script does not bind in this build, or empty.
    [[nodiscard]] std::string open(const sim::ScenarioData& data, const sim::Sim& battle);

    /// Something of the record that did not come out as recorded.
    struct Difference {
        std::size_t version{}; ///< the version that does not apply (2, 3, ...); 0: a manager's
        sim::Tick tick{};
        std::string why{};
    };
    /// The top of a tick: the versions due, the managers, then each side's think, its orders into
    /// `orders`. A manager's difference is said once a side.
    [[nodiscard]] std::vector<Difference> think(const sim::Sim& battle,
                                                std::vector<sim::Order>& orders);

    /// Whether `side`'s orders are a commander's of these.
    [[nodiscard]] bool scripted(sim::Side side) const noexcept {
        return side == sim::Side::Enemy || dump_->watch;
    }

    ai::ScriptedCommander player{}; ///< a watch's; otherwise nobody's
    ai::ScriptedCommander enemy{};
    std::array<std::optional<SideManager>, 2> managers{}; ///< humans first
    sim::Bases bases{};                                   ///< humans first

private:
    /// The side a people plays on in this dump's battle.
    [[nodiscard]] sim::Side side_of(std::size_t people) const noexcept;
    void apply(std::size_t version, const sim::Observation& player_view,
               const sim::Observation& enemy_view, std::vector<Difference>& differences);

    const Dump* dump_;
    BattleGround ground_{};
    std::size_t next_version_{0};
    std::array<bool, 2> differed_{};
};

} // namespace protekt::app
