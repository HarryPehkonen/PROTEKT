#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "protekt/math/math.hpp"

namespace protekt::game {

/// A MAP'S TIME OF DAY: when in its day the map is lit. It is read from the map's header
/// (`time_of_day = "dusk"` under `[map]`) and from nowhere else, so a map sent to somebody looks
/// the same dusk to them. Harri: "having all the options in a map file is optimal.  That way
/// sharing is easy."  A command-line switch may override it for LOOKING (never saved; see
/// docs/CLI.md).
///
/// THIS IS A LOOK AND ONLY A LOOK. Nothing here changes what a unit can see, hit or do: the sim
/// never reads these types, and the AI is not blinded by a night. A darkness that hid things would
/// be a proposal, not a change.
///
/// ONE CLOCK. The day is a `time` in [0, 1): 0 is midnight, 0.5 is noon. The six presets are six
/// rows of `kTimeOfDay`, each exact at its own `time`; a time between two rows is a blend of the
/// two. A FIXED time of day is a clock that does not run (`day_length_minutes = 0`), not a second
/// code path: the picture is always `day_look(time)`.
enum class TimeOfDay : std::uint8_t { Dawn, Morning, Noon, Afternoon, Dusk, Night };
inline constexpr std::size_t kTimeOfDayCount = 6;

/// The name a map file spells it with: "dawn", "morning", "noon", "afternoon", "dusk", "night".
[[nodiscard]] std::string_view time_of_day_name(TimeOfDay preset) noexcept;

/// The preset a name spells, or nothing. STRICT: no case folding, no aliases, no fallback.
[[nodiscard]] std::optional<TimeOfDay> time_of_day_from_name(std::string_view name) noexcept;

/// THE ONE TABLE. Every number that says what a time of day looks like, one row per preset, in one
/// place, so "dusk" means the same on every map and is tuned once.
struct TimeRow {
    /// Where on the clock (0..1, midnight to midnight) this row is exactly itself.
    float time{};
    /// The sun, in degrees: elevation above the horizon and azimuth as a bearing (0 is +z, positive
    /// toward +x, like the moon's). The sun's light AND the sun's disc both come from these.
    float sun_elevation{};
    float sun_azimuth{};
    /// The sun's light colour; black when it has set.
    math::Vec3 sun_colour{};
    /// The moon: where it is and how much light it throws on a lit surface (0 is none).
    float moon_elevation{};
    float moon_azimuth{};
    float moon_light{};
    /// THE AMBIENT/SHADE FLOOR: the light of a surface square away from the sun, before the moon.
    /// It is the LIT surface's floor only; `kShadeFloor` (the noon value) is the same number.
    float ambient{};
    /// The fog colour, as a gain on the climate's horizon colour, and the sky's, as a gain on the
    /// climate's zenith colour. A gain rather than a colour so a climate and a time of day compose:
    /// a sand dusk is an amber dusk. All ones is the climate's own sky.
    math::Vec3 horizon_gain{};
    math::Vec3 zenith_gain{};
    /// Scales the climate's fog distance (1 is the climate's own).
    float fog_far_scale{};
    /// A gain on the light of every lit surface.
    float exposure{};
};

/// The six presets, indexed by `TimeOfDay`.
[[nodiscard]] const TimeRow& time_row(TimeOfDay preset) noexcept;

/// What a time on the clock looks like: the rows resolved to what the renderer and the sky use.
struct DayLook {
    math::Vec3 sun_direction{}; ///< unit vector TOWARD the sun: feeds the light AND the disc
    math::Vec3 sun_colour{};    ///< light colour, already faded as the sun nears the horizon
    bool sun_up{false};         ///< whether the disc is above the horizon, so it is drawn
    math::Vec3 moon_direction{};
    float moon_light{}; ///< already faded as the moon nears the horizon
    bool moon_up{false};
    float ambient{};
    float exposure{};
    math::Vec3 horizon_gain{};
    math::Vec3 zenith_gain{};
    float fog_far_scale{};
};

/// The look at `time` (any real; the day wraps). Exactly a row's look at that row's time.
[[nodiscard]] DayLook day_look(float time) noexcept;

/// The clock value a preset names.
[[nodiscard]] float preset_time(TimeOfDay preset) noexcept;

/// THE CLOCK: the time `elapsed_seconds` of game time after the map's start, for a map that starts
/// at `start` and has a full day of `day_length_minutes` (0 never moves: the result is the preset's
/// time and `elapsed_seconds` is ignored).
[[nodiscard]] float clock_time(TimeOfDay start, int day_length_minutes,
                               double elapsed_seconds) noexcept;

/// The longest day a map may ask for, in minutes (a day, which is the longest that means anything).
inline constexpr int kMaxDayLengthMinutes = 1440;

} // namespace protekt::game
