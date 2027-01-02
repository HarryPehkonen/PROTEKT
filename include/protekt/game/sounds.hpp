#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "protekt/audio/mixer.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/units.hpp"

/// What the player hears: a PURE RULE from the battle's events to a list of voices. It makes no
/// sound and holds no device; `audio::mix` turns the voices into samples and `app::AudioOut` plays
/// them. The simulation never learns that any of this exists -- the events it reads are the same
/// ones the replay log is built from, derived by diffing states after the fact.
///
/// BEYOND EARSHOT, NOTHING. Not quiet: not there. It is the promise the radar makes about what is
/// out of range, and for the same reason -- a file of enemy assets the player cannot perceive must
/// not be audible either, or the radius is decoration and the ears are a map.
namespace protekt::sim {
class Sim;
} // namespace protekt::sim

namespace protekt::game {

/// Where the player is listening from. Metres, because that is what the camera is in.
struct Listener {
    float x{}; ///< world metres
    float z{};
    float yaw{}; ///< radians, as the camera's yaw
    sim::Side side{sim::Side::Player};
};

/// What a unit's hit points were BEFORE the tick being reported. A hit is a shot that took hit
/// points off someone on the listener's side; the event alone says what the target has left, not
/// whether the shot cost it anything.
struct Health {
    sim::UnitId id{};
    std::uint16_t hp{};
};

inline constexpr float kEarshotTiles = 60.0F; ///< a shot you cannot hear is not audible
/// Explosions carry further: they are loud.
inline constexpr float kExplosionEarshotTiles = 90.0F;

/// The voices for one tick's events.
///
/// `units` is the table the events are ABOUT, so the unit that died this tick must still be in it:
/// pass the units as they stood before the tick. A unit that is dead in that table, or absent from
/// it, contributes nothing -- no position to hear it from.
[[nodiscard]] std::vector<audio::Voice> sounds_for(std::span<const sim::BattleEvent> events,
                                                   const Listener& listener,
                                                   std::span<const sim::Unit> units,
                                                   std::span<const Health> health_before) noexcept;

/// G69: THE BANG OF A SHELL THAT CAME DOWN at the middle of tile (`tile_x`, `tile_y`): an
/// `Explosion`, attenuated and panned from that point like a wreck's (`kExplosionEarshotTiles`),
/// absent beyond earshot. A shell on bare ground makes no event, so nothing else would sound it.
/// It is the WORLD's voice, mixed with the rest -- never the player's own lane, which belongs to
/// his own shot alone.
[[nodiscard]] std::optional<audio::Voice>
impact_voice(const Listener& listener, std::int32_t tile_x, std::int32_t tile_y,
             audio::SoundKind kind = audio::SoundKind::Explosion) noexcept;

/// G202: the weld carries a good deal less far than a gun: it is a tool, not a report.
inline constexpr float kWeldEarshotTiles = 25.0F;
inline constexpr float kWeldGain = 0.8F; ///< beside the truck; it goes on, so it sits under a shot

/// G202: THE WELDS that can be heard as the battle stands: one `Weld` per TRUCK in `repair_links`
/// (a truck mending three has one torch), fading with distance and panned to the truck like any
/// other sound of the world, absent beyond `kWeldEarshotTiles`. Meant to be LOOPED while they last.
[[nodiscard]] std::vector<audio::Voice> weld_voices(const sim::Sim& sim, const Listener& listener);

/// The radar's sweep: one soft ping, dead centre -- it is your own instrument, with no place in
/// the world to come from. Made on the tick the radar sweeps (`radar_sweeping`), by the pipeline.
[[nodiscard]] audio::Voice radar_blip_voice() noexcept;

} // namespace protekt::game
