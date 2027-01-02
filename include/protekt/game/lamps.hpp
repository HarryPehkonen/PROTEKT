#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "protekt/game/scene_data.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::game {

/// G68: WHICH UNITS' HEADLIGHTS ARE SWITCHED OFF. Every lamp is on by default (G52a); a unit in
/// this set has had its lamp switched off by `L`. It is keyed by the unit's id and belongs to the
/// player's session, not to `sim::Unit`: a lamp is a look, so the sim, its hash and its dumps never
/// hear of it, and the flag survives selecting and deselecting because it was never the
/// selection's. Nothing draws it; the only sign is a lamp the scene does not list.
class DarkLamps {
public:
    [[nodiscard]] bool is_dark(sim::UnitId id) const noexcept {
        return std::find(dark_.begin(), dark_.end(), id.value) != dark_.end();
    }
    void set(sim::UnitId id, bool dark) {
        const auto at = std::find(dark_.begin(), dark_.end(), id.value);
        if (dark && at == dark_.end()) {
            dark_.push_back(id.value);
        } else if (!dark && at != dark_.end()) {
            dark_.erase(at);
        }
    }

private:
    std::vector<std::uint32_t> dark_;
};

/// The 10% of rule 2, as the factor on distance squared.
inline constexpr float kKeptLampScore = 0.81F;

/// G69: HOW MANY OF THE PLACES A FLASH MAY TAKE. A muzzle's or an impact's light (`transient`) is
/// listed beside the lamps and would, being close to the camera, always win the nearest-N: a shot
/// would put out a headlight for its four ticks, and a battle would flicker them all. So flashes
/// have places of their own. THE RULE: at most `kMaxFlashLamps` of the `capacity` go to flashes
/// (the nearest to the eye; ties to the earlier place), and the lamps that stay take every other
/// place by the rules below -- so a transient CAN evict a headlight, but only the farthest of the
/// pick, only while a flash is alight, and never more than three of eight: five headlights are
/// there whatever the guns do. Five shots in one frame light the three nearest barrels. Places a
/// flash leaves empty go back to the lamps, so a frame with no flash is the frame there was.
inline constexpr std::size_t kMaxFlashLamps = 3;

/// G198: HOW MANY OF THE PLACES THE REPAIR BEAMS HAVE. A beam's light (`SceneLamp::beam`) is part
/// of the beam: without it the truck and the patient stand dark beside a bright line, which is what
/// eight parked headlights nearer the eye would do to it at night. So the nearest `kMaxBeamLamps`
/// beams are served before the headlights are ranked. A beam past that takes no place, and a frame
/// with no beam is the frame there was.
inline constexpr std::size_t kMaxBeamLamps = 2;

/// G52a: HOW A FRAME CHOOSES ITS LAMPS. The game may list any number; the shader reads at most
/// `capacity` (`kMaxSceneLights`). The rule, all of it:
///   1. "Nearest" is the straight-line distance from `eye` to the lamp's POSITION, in metres.
///   2. A lamp that was in LAST frame's pick (its id is in `kept`) is measured as if it were 10%
///      nearer (distance squared x 0.81). Two lamps almost level for the last place would otherwise
///      swap in and out on every frame the camera or one of them moved a centimetre -- a flicker.
///      With the margin the pick only changes when a rival is clearly nearer, and a lamp that
///      comes in stays in until it is clearly farther. A lamp with id 0 is anonymous: never kept.
///   3. Ties (equal score) go to the lower id, then to the earlier place in the list, so the
///      pick is a function of the list and nothing else -- no clock, no pointer, no hash order.
///   4. The EXTRAS ARE DROPPED: no lamp is dimmed or merged to make room, and no sim state or
///      gameplay reads this. A convoy of ten at night lights the eight nearest.
/// The result is ordered by id (then list place), not by distance, so the order the shader adds
/// them in does not change when two swap rank.
[[nodiscard]] inline std::vector<SceneLamp> pick_lamps(std::span<const SceneLamp> lamps,
                                                       const std::array<float, 3>& eye,
                                                       std::span<const std::uint32_t> kept,
                                                       std::size_t capacity = kMaxSceneLights) {
    struct Ranked {
        float score;
        std::uint32_t id;
        std::size_t place;
    };
    std::vector<Ranked> ranked;
    ranked.reserve(lamps.size());
    std::vector<Ranked> flashes;
    std::vector<Ranked> beams;
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        const SceneLamp& lamp = lamps[i];
        const float dx = lamp.position[0] - eye[0];
        const float dy = lamp.position[1] - eye[1];
        const float dz = lamp.position[2] - eye[2];
        float score = (dx * dx) + (dy * dy) + (dz * dz);
        if (lamp.id != 0 && std::find(kept.begin(), kept.end(), lamp.id) != kept.end()) {
            score *= kKeptLampScore;
        }
        (lamp.beam ? beams : lamp.transient ? flashes : ranked).push_back({score, lamp.id, i});
    }
    const auto before = [](const Ranked& a, const Ranked& b) {
        if (a.score != b.score) {
            return a.score < b.score;
        }
        if (a.id != b.id) {
            return a.id < b.id;
        }
        return a.place < b.place;
    };
    const auto keep_nearest = [&before](std::vector<Ranked>& lamps_of_a_kind, std::size_t places) {
        if (lamps_of_a_kind.size() > places) {
            std::partial_sort(lamps_of_a_kind.begin(),
                              lamps_of_a_kind.begin() + static_cast<std::ptrdiff_t>(places),
                              lamps_of_a_kind.end(), before);
            lamps_of_a_kind.resize(places);
        }
    };
    keep_nearest(flashes, std::min(kMaxFlashLamps, capacity));
    keep_nearest(beams, std::min(kMaxBeamLamps, capacity - flashes.size()));
    keep_nearest(ranked, capacity - flashes.size() - beams.size());
    ranked.insert(ranked.end(), flashes.begin(), flashes.end());
    ranked.insert(ranked.end(), beams.begin(), beams.end());
    std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        return a.id != b.id ? a.id < b.id : a.place < b.place;
    });
    std::vector<SceneLamp> picked;
    picked.reserve(ranked.size());
    for (const Ranked& entry : ranked) {
        picked.push_back(lamps[entry.place]);
    }
    return picked;
}

} // namespace protekt::game
