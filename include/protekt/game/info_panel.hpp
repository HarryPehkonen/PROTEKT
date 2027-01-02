#pragma once

#include <span>
#include <string>
#include <vector>

#include "protekt/game/faction.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::game {

/// How long the panel outlives the last frame its unit was under the crosshair: five seconds.
inline constexpr sim::Tick kInfoLingerTicks = 5 * sim::kTicksPerSecond;

/// What the panel says of `unit`, one short line a fact, in letters the HUD font has: its name,
/// whose it is (`own`), its hull, its weapon, damage and reload, a fixed gun's reach, its top
/// speed, its price, and a building's build time. Every number is read off the sim's own tables,
/// and a fact the kind has not got (a gun, a price) is a line left out, never a zero. G190: a
/// producer of his with a finished unit and nowhere to put it says `WAITING FOR ROOM`. G199: the
/// weapon, its numbers and the price are those of the gun ON THIS UNIT (`sim::gun_of`), and a
/// turret of his told to deploy says `WILL RAISE ROCKET` until the gun is up.
[[nodiscard]] std::vector<std::string> unit_facts(const sim::Unit& unit, Faction faction, bool own);

/// THE INFO PANEL (G183). Harri, 2026-12-28: "in BZ2, I can point at something, hit the i key, and
/// get information on it! [...] It would disappear when I either hit i again, hit any other key, or
/// if I stop pointing at it and about five seconds pass."
///
/// It is opened for the unit the crosshair is pointing at (`pointed_asset`, the readout's and `T`'s
/// own answer) and stays on THAT unit until it closes, in those three ways and no other: pointing
/// at another unit does not move it, and a mouse button is not a key. While the unit can be seen
/// its lines are kept up to date; once it cannot (it left the radar's reach, or it is gone) they
/// stay as last seen, so the panel tells him nothing the fog hides.
///
/// A view: the clock is the sim's tick, and nothing here is in the sim, its hash or a dump.
class InfoPanel {
public:
    /// One frame's keys, BEFORE any other reader takes some out: `I` closes an open panel or asks
    /// for one, and any other key pressed closes it (and still does what it does). The keyboard's
    /// auto-repeat of a held key is not a press. Plain `I` is taken out of `hands`, so it cancels
    /// no prompt; `Ctrl+I` is another key and stays.
    void hear(input::InputFrame& hands);
    /// Opens the panel `hear` was asked for, on the unit under `options`' crosshair; on nothing,
    /// nothing opens. True when it opened.
    bool answer(const sim::Sim& sim, const SceneOptions& options);
    /// The drawn frame: re-arms the clock while its unit is under the crosshair, closes the panel
    /// when the clock has run out, and refreshes its lines.
    void look(const sim::Sim& sim, const SceneOptions& options);

    [[nodiscard]] bool open() const noexcept { return unit_.valid(); }
    [[nodiscard]] sim::UnitId unit() const noexcept { return unit_; }
    [[nodiscard]] bool own() const noexcept { return own_; }
    [[nodiscard]] std::span<const std::string> lines() const noexcept { return lines_; }

private:
    void close();
    void refresh(const sim::Sim& sim, const SceneOptions& options);

    sim::UnitId unit_{};     ///< the unit it was opened for; none: closed
    sim::Tick pointed_at_{}; ///< the last tick that unit was under the crosshair
    bool asked_{false};      ///< `I` was pressed this frame with no panel up
    bool own_{false};
    std::vector<std::string> lines_;
};

} // namespace protekt::game
