#include "protekt/game/time_of_day.hpp"

#include <algorithm>
#include <cmath>

#include "protekt/game/scene.hpp"

namespace protekt::game {

namespace {

using math::Vec3;

constexpr std::array<std::string_view, kTimeOfDayCount> kNames{"dawn",      "morning", "noon",
                                                               "afternoon", "dusk",    "night"};

/// The legacy sun and moon, as the angles they sit at. NOON IS TODAY'S PICTURE EXACTLY: the sun is
/// `kSunDirection` and the moon `kMoonDirection`, and these are their coordinates (degrees, to full
/// precision). A float rebuilt from angles is not always the float it came from -- measured, it is
/// one ulp off in y -- so a look whose angles ARE these returns the legacy vector itself
/// (`direction_of`), which is what keeps an old map's frame byte-identical.
constexpr float kNoonSunElevation = 57.982147018263952F;
constexpr float kNoonSunAzimuth = -138.814074834290352F;
constexpr float kNoonMoonElevation = 28.037347907159926F;
constexpr float kNoonMoonAzimuth = 70.127824180756093F;

// THE TABLE. Indexed by TimeOfDay (dawn, morning, noon, afternoon, dusk, night). The sun's
// azimuth climbs through the day (east, south, west is a bearing that grows) so a blend between two
// rows swings the short way round. The numbers are a first tuning, to be judged by looking
// (docs/time_of_day_*.png); NIGHT IS MEANT TO BE DARK -- Harri: "I think going completely dark is
// fine -- that's when you use headlights" -- so its ambient is not raised to make it playable.
//
//        time   sun el   sun az   sun colour           moon el  moon az  moon   ambient
const std::array<TimeRow, kTimeOfDayCount> kTimeOfDay{{
    // dawn: low sun in the south-east, a warm rose horizon, a deep blue zenith, thick air
    {0.250F,
     5.0F,
     131.19F,
     {1.00F, 0.62F, 0.42F},
     12.0F,
     280.0F,
     0.03F,
     0.30F,
     {1.15F, 0.70F, 0.55F},
     {0.45F, 0.55F, 0.80F},
     0.85F,
     0.90F},
    // morning
    {0.375F,
     32.0F,
     176.0F,
     {1.00F, 0.92F, 0.80F},
     -15.0F,
     300.0F,
     0.0F,
     0.42F,
     {1.00F, 0.97F, 0.93F},
     {1.00F, 1.00F, 1.00F},
     1.00F,
     1.00F},
    // noon: the original look, every gain and scale exactly 1
    {0.500F,
     kNoonSunElevation,
     kNoonSunAzimuth,
     {1.0F, 1.0F, 1.0F},
     kNoonMoonElevation,
     kNoonMoonAzimuth,
     0.0F,
     kShadeFloor,
     {1.0F, 1.0F, 1.0F},
     {1.0F, 1.0F, 1.0F},
     1.0F,
     1.0F},
    // afternoon
    {0.625F,
     32.0F,
     266.0F,
     {1.00F, 0.90F, 0.74F},
     35.0F,
     90.0F,
     0.0F,
     0.42F,
     {1.02F, 0.96F, 0.88F},
     {1.00F, 1.00F, 1.00F},
     0.95F,
     1.00F},
    // dusk: low sun in the west, an orange horizon, a dim blue zenith
    {0.750F,
     5.0F,
     311.19F,
     {1.00F, 0.45F, 0.25F},
     32.0F,
     110.0F,
     0.04F,
     0.28F,
     {1.15F, 0.55F, 0.38F},
     {0.40F, 0.45F, 0.70F},
     0.75F,
     0.85F},
    // night: the sun far below the horizon, the moon high and the only light. DARK.
    {0.000F,
     -45.0F,
     41.19F,
     {0.0F, 0.0F, 0.0F},
     52.0F,
     190.0F,
     0.14F,
     0.06F,
     {0.04F, 0.05F, 0.10F},
     {0.01F, 0.015F, 0.05F},
     0.60F,
     1.00F},
}};

/// The rows in order round the clock, from midnight: night, dawn, morning, noon, afternoon, dusk.
constexpr std::array<TimeOfDay, kTimeOfDayCount> kCycle{TimeOfDay::Night,     TimeOfDay::Dawn,
                                                        TimeOfDay::Morning,   TimeOfDay::Noon,
                                                        TimeOfDay::Afternoon, TimeOfDay::Dusk};

const TimeRow& row_at(std::size_t cycle_index) {
    return kTimeOfDay.at(static_cast<std::size_t>(kCycle.at(cycle_index % kTimeOfDayCount)));
}

/// `to` reached from `from` by the short way round a circle of 360 degrees.
float short_way(float from, float to) {
    float delta = std::fmod(to - from, 360.0F);
    if (delta > 180.0F) {
        delta -= 360.0F;
    } else if (delta < -180.0F) {
        delta += 360.0F;
    }
    return delta;
}

float mix(float a, float b, float t) { return a + ((b - a) * t); }

Vec3 mix(const Vec3& a, const Vec3& b, float t) {
    return Vec3{mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t)};
}

/// A bearing and elevation, in degrees, as a unit vector (x east, y up, z north).
Vec3 direction_of(float elevation, float azimuth, float noon_elevation, float noon_azimuth,
                  const Vec3& legacy) {
    if (elevation == noon_elevation && azimuth == noon_azimuth) {
        return math::normalise(legacy);
    }
    constexpr float kRadians = 3.14159265358979F / 180.0F;
    const float e = elevation * kRadians;
    const float a = azimuth * kRadians;
    return Vec3{std::cos(e) * std::sin(a), std::sin(e), std::cos(e) * std::cos(a)};
}

/// 0 at `from` degrees and below, 1 at `to` and above: the fade of a light as its body sets.
float rise(float elevation, float from, float to) {
    return std::clamp((elevation - from) / (to - from), 0.0F, 1.0F);
}

} // namespace

std::string_view time_of_day_name(TimeOfDay preset) noexcept {
    return kNames.at(static_cast<std::size_t>(preset));
}

std::optional<TimeOfDay> time_of_day_from_name(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (kNames.at(i) == name) {
            return static_cast<TimeOfDay>(i);
        }
    }
    return std::nullopt;
}

const TimeRow& time_row(TimeOfDay preset) noexcept {
    return kTimeOfDay.at(static_cast<std::size_t>(preset));
}

float preset_time(TimeOfDay preset) noexcept { return time_row(preset).time; }

float clock_time(TimeOfDay start, int day_length_minutes, double elapsed_seconds) noexcept {
    const float base = preset_time(start);
    if (day_length_minutes <= 0) {
        return base;
    }
    const double day = static_cast<double>(day_length_minutes) * 60.0;
    const double t = std::fmod(static_cast<double>(base) + (elapsed_seconds / day), 1.0);
    return static_cast<float>(t < 0.0 ? t + 1.0 : t);
}

DayLook day_look(float time) noexcept {
    // Which two rows `time` lies between, round the clock. Row 0 (night) sits at time 0 and again
    // at 1, so the last segment runs from dusk back to night.
    const float t = time - std::floor(time);
    std::size_t at = 0;
    for (std::size_t i = 0; i < kTimeOfDayCount; ++i) {
        if (row_at(i).time <= t) {
            at = i;
        }
    }
    const TimeRow& a = row_at(at);
    const TimeRow& b = row_at(at + 1);
    const float span = (at + 1 == kTimeOfDayCount ? 1.0F : b.time) - a.time;
    const float f = span > 0.0F ? (t - a.time) / span : 0.0F;

    const float sun_elevation = mix(a.sun_elevation, b.sun_elevation, f);
    const float sun_azimuth = a.sun_azimuth + (short_way(a.sun_azimuth, b.sun_azimuth) * f);
    const float moon_elevation = mix(a.moon_elevation, b.moon_elevation, f);
    const float moon_azimuth = a.moon_azimuth + (short_way(a.moon_azimuth, b.moon_azimuth) * f);

    DayLook look;
    look.sun_direction = direction_of(sun_elevation, sun_azimuth, kNoonSunElevation,
                                      kNoonSunAzimuth, kSunDirection);
    const float sun_fade = rise(sun_elevation, -4.0F, 4.0F);
    const Vec3 colour = mix(a.sun_colour, b.sun_colour, f);
    look.sun_colour = Vec3{colour[0] * sun_fade, colour[1] * sun_fade, colour[2] * sun_fade};
    look.sun_up = sun_elevation > -3.5F; // the disc's rim radius is 3.4 degrees
    look.moon_direction = direction_of(moon_elevation, moon_azimuth, kNoonMoonElevation,
                                       kNoonMoonAzimuth, kMoonDirection);
    look.moon_light = mix(a.moon_light, b.moon_light, f) * rise(moon_elevation, -5.0F, 5.0F);
    look.moon_up = moon_elevation > -5.2F; // the moon's rim radius is 5.2 degrees
    look.ambient = mix(a.ambient, b.ambient, f);
    look.exposure = mix(a.exposure, b.exposure, f);
    look.horizon_gain = mix(a.horizon_gain, b.horizon_gain, f);
    look.zenith_gain = mix(a.zenith_gain, b.zenith_gain, f);
    look.fog_far_scale = mix(a.fog_far_scale, b.fog_far_scale, f);
    return look;
}

} // namespace protekt::game
