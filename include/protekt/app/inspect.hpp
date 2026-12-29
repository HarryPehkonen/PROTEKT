#pragma once

#include <cstdint>
#include <string>

#include "protekt/app/fly_camera.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::app {

/// THE INSPECT MODE (G118). Harri, 2026-12-20: "Can I have a cheat mode? I would like to suddenly
/// pause the game, move the camera around just like I was in editing mode, and then return back
/// to the game like nothing ever happened. [...] I would be able to see the enemy assets and
/// everything, suspended in time. No editing, no movement, just looking around."
///
/// IT IS NOT A CHEAT: it changes no rule and grants no resource, it freezes the clock and moves
/// the eye -- hence the name. `--inspect` ARMS it; the key (Ctrl+I since G183: plain I is the info
/// panel's) TOGGLES it, and with the flag absent the key is nobody's: it stays in the frame,
/// untouched, for whatever read it before.
///
/// While `active()` the owner steps no tick, takes no order and records no hands; the camera is a
/// `FlyCamera` (the edit mode's and the watch's own), and the picture is told to be THE OBSERVER's
/// (`SceneOptions::see_all`, G98): every unit of both sides, whatever the knowledge model says.
/// The game's own camera is never touched -- it is derived from the sim and the session, which
/// are not touched either -- so leaving "restores" it by not having moved it.
///
/// A view: no sim state, and nothing here is hashed.
class Inspector {
public:
    explicit Inspector(bool armed = false) noexcept : armed_(armed) {}

    [[nodiscard]] bool armed() const noexcept { return armed_; }
    [[nodiscard]] bool active() const noexcept { return active_; }

    /// Takes the toggle key out of `hands` and flips the mode, once per press. Entering starts
    /// the free camera at `eye`, the camera he has now. Unarmed: touches nothing and says false.
    /// True when the mode changed.
    bool take_key(input::InputFrame& hands, const game::Camera& eye);

    /// One frame of look and flight while active: the same keys and pace as the edit mode.
    void fly(const input::InputFrame& hands, float seconds, std::uint64_t seed, int width_tiles,
             int height_tiles, int view_radius_tiles);

    [[nodiscard]] const game::Camera& camera() const noexcept { return flyer_.camera; }

    /// Tells `options` to draw what he is looking at: the free camera and every unit.
    void look(game::SceneOptions& options) const;

    /// The line the HUD carries while the battle is FROZEN: that it is, and which key returns.
    /// Empty otherwise, armed or not (Harri, 2026-12-28: 'Can you take the "I INSPECTS" away from
    /// the screen, please?'). Words and digits the HUD font has (no colon, no comma).
    [[nodiscard]] std::string notice(sim::Tick tick) const;

private:
    bool armed_{false};
    bool active_{false};
    FlyCamera flyer_{};
};

} // namespace protekt::app
