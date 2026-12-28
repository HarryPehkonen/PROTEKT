#include "protekt/app/think_along.hpp"

#include <string_view>
#include <utility>

#include "protekt/app/map_file.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/observer.hpp"

namespace protekt::app {

sim::Side ThinkingAlong::side_of(std::size_t people) const noexcept {
    // In a watch the humans are the Player side; from the alien's chair they are the Enemy.
    return (people == 0) != dump_->alien ? sim::Side::Player : sim::Side::Enemy;
}

std::string ThinkingAlong::open(const sim::ScenarioData& data, const sim::Sim& battle) {
    bases = sim::base_tiles(dump_->seed, data);
    ground_ = BattleGround{.seed = dump_->seed, .layout = dump_->layout, .bases = bases};
    // The map's own text, not the header's `map-size`: an older dump has no such line.
    if (!dump_->map.path.empty()) {
        if (const MapParse map = parse_map(dump_->map.text); map.ok) {
            ground_.width = map.map.width;
            ground_.height = map.map.height;
        }
    }
    const auto bind
        = [&](sim::Script script, ai::ScriptedCommander& commander, sim::Side side) -> std::string {
        // G93: relative points become tiles before the layout (G85: the seed's pick, or the one
        // `--layout` forced) folds them in, as in the battle.
        if (std::string refusal = sim::resolve_points(script, bases, ground_.width, ground_.height);
            !refusal.empty()) {
            return refusal;
        }
        const sim::ResolvedScript resolved
            = sim::resolve_layout(script, dump_->seed, dump_->layout);
        if (resolved.error.empty()) {
            commander.set_script(resolved.script, sim::observe(battle, side));
        }
        return resolved.error;
    };
    if (dump_->watch) {
        if (std::string refusal = bind(data.player_script, player, sim::Side::Player);
            !refusal.empty()) {
            return refusal;
        }
    }
    if (std::string refusal = bind(data.script, enemy, sim::Side::Enemy); !refusal.empty()) {
        return refusal;
    }
    for (std::size_t people = 0; people < managers.size(); ++people) {
        if (dump_->managed.doctrines.at(people).has_value() && scripted(side_of(people))) {
            managers.at(people).emplace(dump_->managed, people, ground_);
        }
    }
    return {};
}

void ThinkingAlong::apply(std::size_t version, const sim::Observation& player_view,
                          const sim::Observation& enemy_view,
                          std::vector<Difference>& differences) {
    const ScriptVersion& saved = dump_->script_versions.at(version);
    const ScriptApply applied
        = dump_->watch
              ? apply_watched_scripts(saved.text, player, player_view, enemy, enemy_view,
                                      ground_.seed, ground_.width, ground_.height, ground_.layout,
                                      bases)
              : apply_script_version(saved.text, enemy, enemy_view, ground_.seed, ground_.width,
                                     ground_.height, ground_.layout, &bases, dump_->alien);
    if (!applied.ok) {
        differences.push_back(Difference{version + 2, saved.tick, applied.error});
    }
}

std::vector<ThinkingAlong::Difference> ThinkingAlong::think(const sim::Sim& battle,
                                                            std::vector<sim::Order>& orders) {
    std::vector<Difference> differences;
    const sim::Tick tick = battle.tick();
    const std::vector<ScriptVersion>& versions = dump_->script_versions;
    const auto due = [&] {
        return next_version_ < versions.size() && versions.at(next_version_).tick <= tick;
    };
    if (!due() && !enemy.thinks_at(tick) && !player.thinks_at(tick)) {
        return differences; // an observation is the dear part, and nobody would read this one
    }
    const sim::Observation enemy_view = sim::observe(battle, sim::Side::Enemy);
    const sim::Observation player_view
        = dump_->watch ? sim::observe(battle, sim::Side::Player) : sim::Observation{};
    std::array<const ScriptVersion*, 2> recorded{}; // the managers', by people
    for (; due(); ++next_version_) {
        const ScriptVersion& version = versions.at(next_version_);
        if (version.people.has_value()) {
            recorded.at(*version.people) = &version;
        } else {
            apply(next_version_, player_view, enemy_view, differences);
        }
    }
    for (std::size_t people = 0; people < managers.size(); ++people) {
        std::optional<SideManager>& manager = managers.at(people);
        if (!manager.has_value()) {
            continue;
        }
        const bool his = side_of(people) == sim::Side::Player;
        std::string why = manager->follow(his ? player_view : enemy_view, his ? player : enemy,
                                          recorded.at(people));
        if (!why.empty() && !std::exchange(differed_.at(people), true)) {
            differences.push_back(Difference{
                0, tick, "the " + std::string(kPeoples.at(people)) + " side's manager " + why});
        }
    }
    if (dump_->watch) {
        player.think(player_view, orders);
    }
    enemy.think(enemy_view, orders);
    return differences;
}

} // namespace protekt::app
