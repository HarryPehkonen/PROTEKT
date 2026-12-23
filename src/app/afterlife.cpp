#include "protekt/app/afterlife.hpp"

namespace protekt::app {

void Afterlife::update(bool seat_dead, const game::Camera& living_eye) {
    const bool now = armed_ && seat_dead;
    if (now && !active_) {
        flyer_ = FlyCamera{}; // no key held over from the cockpit
        flyer_.max_clearance = kAfterlifeCeilingMetres;
        flyer_.camera = living_eye;
    }
    active_ = now;
}

void Afterlife::fly(const input::InputFrame& hands, float seconds, std::uint64_t seed,
                    int width_tiles, int height_tiles) {
    if (!active_) {
        return;
    }
    for (const input::KeyEvent& key : hands.keys) {
        (void)flyer_.key(key);
    }
    // A view radius of zero: no margin off the map's edge, the eye stays over the map.
    flyer_.fly(hands, seconds, seed, width_tiles, height_tiles, 0);
}

std::string Afterlife::notice() const {
    return active_
               ? "YOU ARE DEAD  SPECTATING  WASD Q E SHIFT FLY  X HOPS INTO A VEHICLE YOU AIM AT"
               : std::string{};
}

} // namespace protekt::app
