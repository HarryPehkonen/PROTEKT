#pragma once

#include <chrono>
#include <cstdint>
#include <iosfwd>
#include <string>

#include "protekt/game/scene.hpp"
#include "protekt/render/renderer.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// THE SLOW FRAME LOG (G54). He reported "it freezes in the very beginning, and sometimes in the
/// middle of play", and the game kept no record of how long a frame took, so the report could only
/// be guessed at. This is the record: ONE LINE per slow frame, which says which part of that frame
/// was slow and by how much. A MEASUREMENT ONLY: it reads clocks and prints; nothing in the sim or
/// the picture depends on it, and a frame under the threshold prints nothing.
///
/// The phases are the loop's own (`play`), in the order a frame runs them. The scene build and the
/// renderer are NOT measured a second time: `build` is `game::FrameTimings` and `render` is
/// `render::FrameTimes`, the structs those layers already fill.
struct FrameRecord {
    std::uint32_t frame{}; ///< 0-based, the run's own count
    sim::Tick tick{};
    double total_ms{};      ///< the top of the loop to the end of the present
    double since_last_ms{}; ///< this frame's start less the previous frame's: the frame PERIOD
    double poll_ms{};       ///< the window's events pumped
    double command_ms{};    ///< the hands read into orders and the enemy's reply
    double dump_ms{};       ///< P's dump, when pressed this frame (inside no other phase)
    double step_ms{}; ///< `AudioPipeline::advance`: `Sim::step` for each tick due, and the ear
    double prep_ms{}; ///< `Game::scene` less the build: the menus, the aim, the camera
    /// The whole `present` call. HEADLESS (G64): there is no swapchain, so this is the OFFSCREEN
    /// RESOLVE -- `Renderer::render` (record, submit, wait, and the readback when asked) -- not a
    /// presentation; `resize`, `acq` and `show` stay 0 because that work does not exist there.
    double present_ms{};
    /// What `build_scene` measured, which has to be asked for: `SceneOptions::timings`.
    game::FrameTimings build{};
    /// What the renderer (and the window) measured.
    render::FrameTimes render{};
    /// `TerrainBake::Report` for this frame: a frame that spiked because tiles were rebuilt is not
    /// one that spiked for no reason.
    std::uint32_t tiles_built{};
    std::uint32_t overlay_changes{};
};

/// A threshold and a head count. `threshold_ms == 0` is OFF: the loop then reads no clock at all.
class SlowFrameLog {
public:
    SlowFrameLog(std::uint32_t threshold_ms, std::uint32_t first_frames) noexcept
        : threshold_ms_(threshold_ms), first_frames_(first_frames) {}

    [[nodiscard]] bool enabled() const noexcept { return threshold_ms_ != 0; }

    /// The frame is slow (at or over the threshold), or is one of the first few -- the start of a
    /// game is where he expects the freeze, so those are shown whatever they cost. Two compares:
    /// nothing is built or formatted for a frame that is not logged.
    [[nodiscard]] bool wants(const FrameRecord& record) const noexcept {
        return enabled()
               && (record.total_ms >= static_cast<double>(threshold_ms_)
                   || record.frame < first_frames_);
    }

    /// Prints the frame's line to `out` if `wants` it. Returns whether it did.
    bool note(const FrameRecord& record, std::ostream& out) const;

    /// The line: `protekt-game: slow|first frame N tick T X ms ...`, with no newline.
    [[nodiscard]] std::string format(const FrameRecord& record) const;

private:
    std::uint32_t threshold_ms_;
    std::uint32_t first_frames_;
};

/// How many frames are logged whatever they cost.
inline constexpr std::uint32_t kLoggedFirstFrames = 20;
/// The default threshold of an interactive run, in milliseconds.
inline constexpr std::uint32_t kDefaultSlowFrameMs = 50;

/// A lap timer that reads no clock when it is switched off.
class FrameLap {
public:
    using Clock = std::chrono::steady_clock;
    explicit FrameLap(bool on) noexcept : on_(on), mark_(on ? Clock::now() : Clock::time_point{}) {}
    /// Milliseconds since the last lap (or since the start), and a new lap begins.
    double lap() noexcept {
        if (!on_) {
            return 0.0;
        }
        const Clock::time_point now = Clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - mark_).count();
        mark_ = now;
        return ms;
    }
    /// Starts the next lap from now, throwing the time since the last one away.
    void skip() noexcept {
        if (on_) {
            mark_ = Clock::now();
        }
    }
    [[nodiscard]] Clock::time_point mark() const noexcept { return mark_; }

private:
    bool on_;
    Clock::time_point mark_;
};

} // namespace protekt::app
