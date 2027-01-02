#include "protekt/game/info_panel.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string_view>

#include "protekt/game/attack_aim.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/row.hpp"

namespace protekt::game {

namespace {

/// `value` with at most two decimals and no trailing zeros: `12`, `0.5`, `36.67`.
std::string decimal(double value) {
    const long long hundredths = std::llround(value * 100.0);
    std::string text = std::to_string(hundredths / 100);
    if (const long long rest = hundredths % 100; rest != 0) {
        text += '.';
        text += static_cast<char>('0' + (rest / 10));
        if (rest % 10 != 0) {
            text += static_cast<char>('0' + (rest % 10));
        }
    }
    return text;
}

/// `15 TICKS  0.5 S`: a wait in the sim's own count and in his.
std::string ticks_and_seconds(std::uint16_t ticks) {
    return std::to_string(ticks) + " TICKS  "
           + decimal(static_cast<double>(ticks) / static_cast<double>(sim::kTicksPerSecond)) + " S";
}

double metres(sim::Fixed tiles) {
    return static_cast<double>(tiles.raw) / static_cast<double>(sim::Fixed::kOne)
           * static_cast<double>(kMetresPerTile);
}

std::string capitals(std::string_view word) {
    std::string out{word};
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

/// The unit the crosshair is pointing at, as the readout and `T` have it.
sim::UnitId under_crosshair(const sim::Sim& sim, const SceneOptions& options) {
    return options.aim.has_value()
               ? pointed_asset(sim, options, pick(sim, options, options.aim->x, options.aim->y))
               : sim::UnitId{};
}

} // namespace

std::vector<std::string> unit_facts(const sim::Unit& unit, Faction faction, bool own) {
    const sim::UnitSpec& spec = sim::spec_of(unit.kind);
    const sim::WeaponSpec& gun
        = sim::gun_of(unit); // G199: the one on it, which may not be its kind's
    const int price = sim::price_of(unit.kind, unit.weapon);
    const bool building = spec.max_speed.raw == 0;
    std::vector<std::string> lines{
        std::string{kind_label(unit.kind, faction)}, own ? "YOURS" : "THEIRS",
        "HULL " + std::to_string(std::min(unit.hp, spec.hp)) + "/" + std::to_string(spec.hp)};
    if (sim::is_armed(unit.kind)) {
        lines.push_back("WEAPON " + capitals(gun.name));
        lines.push_back("DAMAGE " + std::to_string(gun.damage));
        lines.push_back("RELOAD " + ticks_and_seconds(gun.cooldown));
        if (building || sim::is_turret(unit.kind)) {
            lines.push_back("REACH " + decimal(metres(gun.range)) + " M");
        }
    }
    if (!building) {
        // To a tenth: the table's speeds are fixed-point fractions of a tile a tick.
        const double speed = metres(spec.max_speed) * static_cast<double>(sim::kTicksPerSecond);
        lines.push_back("TOP SPEED " + decimal(std::round(speed * 10.0) / 10.0) + " M/S");
    }
    if (price > 0) {
        lines.push_back("COST " + std::to_string(price) + " SCRAP");
    }
    if (building && spec.build_ticks > 0) {
        lines.push_back("BUILD TIME " + ticks_and_seconds(spec.build_ticks));
    }
    if (own && unit.kind == sim::UnitKind::Turret
        && (unit.stance == sim::Stance::Deploy || unit.stance == sim::Stance::Defend)) {
        lines.push_back("WILL RAISE " + capitals(gun.name)); // G199: told to deploy, not up yet
    }
    if (own && unit.queue.waits) {
        lines.emplace_back("WAITING FOR ROOM"); // G190: a unit is built and has nowhere to stand
    }
    return lines;
}

void InfoPanel::hear(input::InputFrame& hands) {
    asked_ = false;
    const auto is_info = [](const input::KeyEvent& key) {
        return key.scancode == input::kKeyI && !key.ctrl && !key.alt;
    };
    for (const input::KeyEvent& key : hands.keys) {
        if (!key.pressed || key.repeat) {
            continue;
        }
        asked_ = is_info(key) && !open() && !asked_;
        close();
    }
    std::erase_if(hands.keys, is_info);
}

bool InfoPanel::answer(const sim::Sim& sim, const SceneOptions& options) {
    if (!asked_) {
        return false;
    }
    asked_ = false;
    unit_ = under_crosshair(sim, options);
    if (!open()) {
        return false;
    }
    pointed_at_ = sim.tick();
    refresh(sim, options);
    return true;
}

void InfoPanel::look(const sim::Sim& sim, const SceneOptions& options) {
    if (!open()) {
        return;
    }
    if (under_crosshair(sim, options) == unit_) {
        pointed_at_ = sim.tick();
    } else if (sim.tick() - pointed_at_ >= kInfoLingerTicks) {
        close();
        return;
    }
    refresh(sim, options);
}

void InfoPanel::close() {
    unit_ = sim::UnitId{};
    lines_.clear();
}

void InfoPanel::refresh(const sim::Sim& sim, const SceneOptions& options) {
    const sim::Unit* unit = sim.find(unit_);
    if (unit == nullptr || !available_to_viewer(sim, options, *unit)) {
        return; // out of sight, or gone: what he last saw stands
    }
    own_ = unit->side == options.viewer_side;
    lines_ = unit_facts(*unit, faction_of(options.factions, unit->side), own_);
}

} // namespace protekt::game
