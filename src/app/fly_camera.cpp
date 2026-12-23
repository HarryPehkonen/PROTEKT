#include "protekt/app/fly_camera.hpp"

#include <algorithm>
#include <cmath>

#include "protekt/game/player.hpp"
#include "protekt/input/bindings.hpp"

namespace protekt::app {

bool FlyCamera::key(const input::KeyEvent& key) noexcept {
    switch (key.scancode) {
    case input::kKeyW:
        held.forward = key.pressed;
        return true;
    case input::kKeyS:
        if (!key.ctrl) {
            held.back = key.pressed;
            return true;
        }
        return false;
    case input::kKeyA:
        held.left = key.pressed;
        return true;
    case input::kKeyD:
        held.right = key.pressed;
        return true;
    case input::kKeyE:
        held.up = key.pressed;
        return true;
    case input::kKeyQ:
        if (!key.ctrl) {
            held.down = key.pressed;
            return true;
        }
        return false;
    case input::kKeyLShift:
    case input::kKeyRShift:
        held.shift = key.pressed;
        return true;
    case input::kKeyLCtrl:
    case input::kKeyRCtrl:
        held.ctrl = key.pressed;
        return true;
    default:
        return false;
    }
}

void FlyCamera::fly(const input::InputFrame& hands, float seconds, std::uint64_t seed,
                    int width_tiles, int height_tiles, int view_radius_tiles) {
    camera.yaw
        = game::Camera::wrap_angle(camera.yaw + (hands.mouse_dx * game::kLookRadiansPerPixel));
    camera.pitch = std::clamp(camera.pitch - (hands.mouse_dy * game::kLookRadiansPerPixel),
                              -game::kLookPitchLimit, game::kLookPitchLimit);
    const float pace = kEditFlyMetresPerSecond * (held.shift ? kEditFlyFastFactor : 1.0F) * seconds;
    const float ahead = (held.forward ? 1.0F : 0.0F) - (held.back ? 1.0F : 0.0F);
    const float aside = (held.right ? 1.0F : 0.0F) - (held.left ? 1.0F : 0.0F);
    const float rise = (held.up ? 1.0F : 0.0F) - (held.down ? 1.0F : 0.0F);
    // Level along the view, and level across it: forward (sin yaw, cos yaw), right (cos, -sin).
    const float sine = std::sin(camera.yaw);
    const float cosine = std::cos(camera.yaw);
    camera.x += pace * ((ahead * sine) + (aside * cosine));
    camera.z += pace * ((ahead * cosine) - (aside * sine));
    camera.y += pace * rise;
    // Never far off the map, and never into the ground.
    const float margin = static_cast<float>(view_radius_tiles) * game::kMetresPerTile * 0.5F;
    camera.x = std::clamp(camera.x, -margin,
                          (static_cast<float>(width_tiles) * game::kMetresPerTile) + margin);
    camera.z = std::clamp(camera.z, -margin,
                          (static_cast<float>(height_tiles) * game::kMetresPerTile) + margin);
    const float ground = game::ground_metres(seed, camera.x / game::kMetresPerTile,
                                             camera.z / game::kMetresPerTile);
    camera.y = std::min(camera.y, ground + max_clearance); // (G135) no ceiling unless one is set
    camera.y = std::max(camera.y, ground + eye_clearance); // the floor wins over the ceiling
}

} // namespace protekt::app
