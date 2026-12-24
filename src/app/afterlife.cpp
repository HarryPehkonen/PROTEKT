#include "protekt/app/afterlife.hpp"

#include <iomanip>
#include <sstream>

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

std::string trace_keys(const input::InputFrame& hands) {
    std::string text = std::to_string(hands.keys.size()) + " keys [";
    for (const input::KeyEvent& key : hands.keys) {
        text += (text.back() == '[' ? "" : " ") + std::to_string(key.scancode)
                + (key.pressed ? "+" : "-");
    }
    return text + "]";
}

std::string Afterlife::trace(const input::InputFrame& hands, float seconds) const {
    const FlyCamera::Held& held = flyer_.held;
    std::string flags;
    flags += held.forward ? 'W' : '-';
    flags += held.left ? 'A' : '-';
    flags += held.back ? 'S' : '-';
    flags += held.right ? 'D' : '-';
    flags += held.down ? 'Q' : '-';
    flags += held.up ? 'E' : '-';
    flags += held.shift ? '^' : '-';
    std::ostringstream line;
    line << std::fixed << "flyer " << trace_keys(hands) << " held " << flags << " flew "
         << std::setprecision(6) << seconds << " s eye " << std::setprecision(3) << flyer_.camera.x
         << ' ' << flyer_.camera.y << ' ' << flyer_.camera.z << " yaw " << flyer_.camera.yaw
         << " pitch " << flyer_.camera.pitch;
    return line.str();
}

} // namespace protekt::app
