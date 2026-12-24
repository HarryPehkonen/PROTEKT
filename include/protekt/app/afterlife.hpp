#pragma once

#include <cstdint>
#include <string>

#include "protekt/app/fly_camera.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"

namespace protekt::app {

/// The most height the afterlife eye may have over the ground under it, in metres: the drawn world
/// is a disc of `kWorldViewRadiusTiles` (40 tiles, 80 m), and from much higher a look straight down
/// shows the void around that disc.
inline constexpr float kAfterlifeCeilingMetres = 40.0F;

/// THE AFTERLIFE (G135), `--afterlife`. Harri, 2026-12-22: "When I die, the camera controls start
/// to work. For example, q and e lower and raise the camera, wasd move left, right, forward,
/// backward. I would still be able to use x to hop into another vehicle of mine."
///
/// While the flag is on and the seat he drives is dead, the view is the free camera of the edit
/// mode and the watch (`FlyCamera`: not a second one), starting where the living eye last was. The
/// battle does not notice: nothing here steps, pauses or orders anything. What the hands may still
/// do is decided by `Session::spectate` (only X); what the picture shows by the game (the side's
/// own knowledge, no menu, and a notice that says he is a spectator).
///
/// A view: no sim state, nothing hashed, nothing dumped.
class Afterlife {
public:
    explicit Afterlife(bool armed = false) noexcept : armed_(armed) {}

    [[nodiscard]] bool armed() const noexcept { return armed_; }
    /// True while the free camera is his eye: armed, and the seat is dead.
    [[nodiscard]] bool active() const noexcept { return active_; }

    /// Once a frame, before anything reads the camera. `seat_dead`: the unit he drives is dead.
    /// `living_eye`: the eye the battle had on the last frame the seat lived; the flight starts
    /// there, with no key held over from before. Dying again after a hop starts it afresh.
    void update(bool seat_dead, const game::Camera& living_eye);

    /// One frame of look and flight while active (the keys and pace of the edit mode); the eye
    /// stays over the map, above the ground, and under `kAfterlifeCeilingMetres`.
    void fly(const input::InputFrame& hands, float seconds, std::uint64_t seed, int width_tiles,
             int height_tiles);

    [[nodiscard]] const game::Camera& camera() const noexcept { return flyer_.camera; }

    /// G150 THE INSTRUMENT, the flyer's half of one frame's trace line: how many key events `hands`
    /// carried and which (a scancode, `+` pressed or `-` let go), the flags the flyer holds after
    /// them, the seconds it flew by and where the eye is. Reads only.
    [[nodiscard]] std::string trace(const input::InputFrame& hands, float seconds) const;

    /// The HUD line while armed and dead: that he is a spectator, and what the keys do. Words and
    /// digits the HUD font has. Empty when it is not active.
    [[nodiscard]] std::string notice() const;

private:
    bool armed_{false};
    bool active_{false};
    FlyCamera flyer_{};
};

/// The key events of a frame as the trace prints them: `2 keys [26+ 8-]`.
[[nodiscard]] std::string trace_keys(const input::InputFrame& hands);

} // namespace protekt::app
