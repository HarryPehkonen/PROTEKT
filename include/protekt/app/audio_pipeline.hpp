#pragma once

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <span>
#include <vector>

#include "protekt/app/audio.hpp"
#include "protekt/game/kick.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/sounds.hpp"
#include "protekt/game/stats.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// Where finished stereo samples go. `AudioOut` is the real one; the seam exists so the pipeline
/// can be tested without a sound card.
class SampleSink {
public:
    SampleSink() = default;
    SampleSink(const SampleSink&) = delete;
    SampleSink& operator=(const SampleSink&) = delete;
    SampleSink(SampleSink&&) = delete;
    SampleSink& operator=(SampleSink&&) = delete;
    virtual ~SampleSink() = default;
    [[nodiscard]] virtual bool ok() const noexcept = 0;
    virtual void play(std::span<const float> interleaved_stereo, int sample_rate) noexcept = 0;
    /// The player's own shot. It is heard as soon as any sound is (a sink that lays sounds over
    /// each other has no lane to put it in), so the default is to play it.
    virtual void play_own(std::span<const float> interleaved_stereo, int sample_rate) noexcept {
        play(interleaved_stereo, sample_rate);
    }
    /// G202: the sounds that go on for as long as something in the battle does (the welds), said
    /// afresh on every frame; none of them is silence.
    virtual void loop(std::span<const audio::Voice> /*voices*/) noexcept {}
    /// Once per frame, whether or not anything was played: feeds the tail of the sounds playing.
    virtual void pump() noexcept {}
};

/// A `SampleSink` that is an `AudioOut`. Does not own it; `out` must outlive the sink.
class AudioOutSink final : public SampleSink {
public:
    /// `log`, when given, hears one line each time the device ran dry with a sound still waiting
    /// (the first ten, then every hundredth), saying how long the game loop had been away.
    explicit AudioOutSink(AudioOut& out, std::ostream* log = nullptr) noexcept
        : out_(&out), log_(log) {}
    [[nodiscard]] bool ok() const noexcept override { return out_->ok(); }
    void play(std::span<const float> interleaved_stereo, int sample_rate) noexcept override {
        out_->play(interleaved_stereo, sample_rate);
        note_starved();
    }
    void loop(std::span<const audio::Voice> voices) noexcept override { out_->loop(voices); }
    void pump() noexcept override {
        out_->pump();
        note_starved();
    }

private:
    void note_starved();
    AudioOut* out_;
    std::ostream* log_;
    std::uint32_t seen_{0};
};

/// What the pipeline needs to know about the frame it is stepping.
struct AudioFrame {
    game::Listener listener;
    /// The player pulled the trigger this frame. It does NOT mean a shot was made: the sound plays
    /// if and only if the sim launched one, which the pipeline reads from the sim's own `shots()`.
    bool trigger_pulled{false};
    /// Whether the player was alive before this frame's orders, which decides if the hit flash
    /// needs the per-tick copy of the units.
    bool player_alive_before{false};
    /// Whether the player is alive now: a dead player is listening from nowhere.
    bool player_alive_now{false};
    /// The tank being driven THIS frame, whose hits flash the screen. Read from the session each
    /// frame, never kept: a swap changes it.
    sim::UnitId player{};
    /// The game is PAUSED (AF): nothing is stepped, so nothing is heard -- the radar's ping, the
    /// guns and the rest all come out of a stepped tick, and this is the ONE place they are gated.
    /// View state, not sim state: it is never given to the sim, and the tick count is the only
    /// thing a pause leaves behind.
    bool paused{false};
    /// Where to count each stepped tick for the statistics screen (AF), or null to count nothing.
    /// Not owned.
    game::BattleStats* stats{nullptr};
    /// The bouncer is the weapon up. The sim records a bouncer's shot as the mortar's (same
    /// weapon row), so the weapon the player holds is what says which bang to make.
    bool bouncer_up{false};
    /// G176: called before each step, with the sim as it stands: whoever is asked once a TICK, and
    /// not once a frame, gives its orders here. Empty is nobody.
    std::function<void()> before_step{};
};

/// What a call to `advance` learned that the caller must act on.
struct AdvanceResult {
    /// The trigger was pulled and the sim launched no shot for the driven unit on the step that
    /// applied it: the gun was reloading, or the turret not yet mounted.
    bool trigger_refused{false};
    /// Every landing of the PLAYER's own lob during the call, with the tick it came down on.
    struct Touchdown {
        sim::Tick tick{};
        sim::Landing landing{};
    };
    std::vector<Touchdown> touchdowns{};
    /// A3: every shot the DRIVEN unit made during the call, as the cue it carries -- its weapon,
    /// its kickback class and its sound (`game::cue_of`). The app kicks the view with these; the
    /// trigger's own shot is heard by the sound its cue names.
    std::vector<game::FireCue> fired{};
    /// G69: EVERY shot of anybody's during the call, with the tick it was made on, and every shell
    /// that came down (any shooter's lob), for the flashes the scene lights. Presentation only.
    struct Muzzle {
        sim::Tick tick{};
        sim::UnitId shooter{};
        sim::Kick kick{};
        sim::WeaponId weapon{}; ///< G201: whose row names the flash
        float yaw{};            ///< the line it left along, in the `Headings` yaw
    };
    std::vector<Muzzle> muzzles{};
    std::vector<Touchdown> blasts{};
    /// G201: every shell of anybody's that ENDED on something, flat or lobbed, for its burst. (One
    /// that bounced and went on is not here, nor one that ran out of travel in the air.)
    std::vector<Touchdown> impacts{};
};

/// Advances the sim and derives sound from it.
///
/// Sound is derived AFTER each step from the states either side of it, the way the replay log is:
/// the sim is not told, and the copy is only taken when someone is listening -- or when the player
/// is alive to be hit, for the flash. One mix covers every tick stepped in a call.
class AudioPipeline {
public:
    /// `sink` may be null (a headless or silent run); it is not owned.
    explicit AudioPipeline(SampleSink* sink) noexcept : sink_(sink) {}

    AdvanceResult advance(sim::Sim& sim, std::uint32_t steps, const AudioFrame& frame,
                          game::HitFlash& hit_flash, game::HitMark& hit_mark,
                          game::RadarActivity& radar_activity) const;

private:
    SampleSink* sink_;
};

} // namespace protekt::app
