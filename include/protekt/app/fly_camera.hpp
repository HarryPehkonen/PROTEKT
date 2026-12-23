#pragma once

#include <cstdint>
#include <limits>

#include "protekt/game/scene.hpp"
#include "protekt/input/input.hpp"

namespace protekt::app {

/// The free camera's pace, level, in metres a second; Shift multiplies it.
inline constexpr float kEditFlyMetresPerSecond = 16.0F;
inline constexpr float kEditFlyFastFactor = 3.0F;
/// The least height of the eye over the ground under it.
inline constexpr float kEditEyeClearanceMetres = 2.0F;

/// THE FREE FLYER (G21, shared with the watch mode by G98): the camera the edit mode flies and the
/// keys that fly it, in ONE place so a watcher and an editor cannot come to fly differently. The
/// mouse looks, W/A/S/D fly level along the view, E rises and Q sinks (Ctrl+S and Ctrl+Q are not
/// flight), Shift held flies `kEditFlyFastFactor` times as fast. It never goes below
/// `eye_clearance` over the ground under it nor far off the map. A view: no sim state.
struct FlyCamera {
    game::Camera camera{};
    /// The least height of the eye over the ground under it, now (G73).
    float eye_clearance{kEditEyeClearanceMetres};
    /// The most height of the eye over the ground under it (G135). Unbounded for the editor and the
    /// watch, as they always were; the afterlife sets it so a look straight down stays on drawn
    /// ground.
    float max_clearance{std::numeric_limits<float>::infinity()};
    struct Held {
        bool forward{};
        bool back{};
        bool left{};
        bool right{};
        bool up{};
        bool down{};
        bool shift{};
        bool ctrl{};
    } held{};

    /// Takes the flight keys; true when `key` was one (and is spent), false for any other.
    bool key(const input::KeyEvent& key) noexcept;

    /// One frame of look and flight: `seconds` of it, over the world `seed` and a map of
    /// `width_tiles` x `height_tiles`; the eye may go `view_radius_tiles / 2` tiles off its edge.
    void fly(const input::InputFrame& hands, float seconds, std::uint64_t seed, int width_tiles,
             int height_tiles, int view_radius_tiles);
};

} // namespace protekt::app
