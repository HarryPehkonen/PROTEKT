#include "protekt/app/inspect.hpp"

#include <algorithm>

namespace protekt::app {

bool Inspector::take_key(input::InputFrame& hands, const game::Camera& eye) {
    if (!armed_) {
        return false;
    }
    const auto is_key = [](const input::KeyEvent& key) {
        return key.scancode == input::kKeyI && !key.ctrl && !key.alt;
    };
    bool changed = false;
    for (const input::KeyEvent& key : hands.keys) {
        if (is_key(key) && key.pressed) {
            active_ = !active_;
            changed = true;
            if (active_) {
                flyer_ = FlyCamera{}; // no key held over from the last visit
                flyer_.camera = eye;
                // LEVEL (G138): the hull's lean is the seat's, not the observer's. Place, yaw and
                // pitch are kept (the view direction is theirs alone); only the roll goes, as the
                // editor's `place_camera` does. The seat's camera is derived afresh, so leaving
                // restores it by not having touched it.
                flyer_.camera.up = math::Vec3{0.0F, 1.0F, 0.0F};
            }
        }
    }
    hands.keys.erase(std::remove_if(hands.keys.begin(), hands.keys.end(), is_key),
                     hands.keys.end());
    return changed;
}

void Inspector::fly(const input::InputFrame& hands, float seconds, std::uint64_t seed,
                    int width_tiles, int height_tiles, int view_radius_tiles) {
    if (!active_) {
        return;
    }
    for (const input::KeyEvent& key : hands.keys) {
        (void)flyer_.key(key);
    }
    flyer_.fly(hands, seconds, seed, width_tiles, height_tiles, view_radius_tiles);
}

void Inspector::look(game::SceneOptions& options) const {
    options.camera = flyer_.camera;
    options.see_all = true; // the observer's view: every unit, whatever the knowledge model says
}

std::string Inspector::notice(sim::Tick tick) const {
    if (!armed_) {
        return {};
    }
    return active_ ? "INSPECT  TICK " + std::to_string(tick) + "  FROZEN  I RETURNS" : "I INSPECTS";
}

} // namespace protekt::app
