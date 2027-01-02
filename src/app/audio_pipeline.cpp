#include "protekt/app/audio_pipeline.hpp"

#include <cmath>
#include <optional>
#include <ostream>
#include <vector>

#include "protekt/audio/mixer.hpp"
#include "protekt/game/interaction.hpp"
#include "protekt/game/kick.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/sounds.hpp"
#include "protekt/sim/observer.hpp"

namespace protekt::app {

void AudioOutSink::note_starved() {
    const std::uint32_t now = out_->starved();
    if (now == seen_) {
        return;
    }
    seen_ = now;
    if (log_ != nullptr && (now <= 10U || now % 100U == 0U)) {
        *log_ << "protekt-game: audio ran dry (" << now << " so far): the game loop went "
              << static_cast<int>(out_->last_stall_seconds() * 1000.0F)
              << " ms between audio updates, and the device is fed only "
              << static_cast<int>(AudioOut::kLeadSeconds * 1000.0F) << " ms ahead\n";
    }
}

namespace {

/// What the player's hit points were before a tick: the living units' `{id, hp}`. Taken from the
/// snapshot the events are diffed against, so the two cannot describe different moments.
std::vector<game::Health> health_of(const sim::UnitSnapshot& snapshot) {
    std::vector<game::Health> health;
    health.reserve(snapshot.size());
    for (const sim::Unit& unit : snapshot) {
        if (unit.alive) {
            health.push_back(game::Health{unit.id, unit.hp});
        }
    }
    return health;
}

} // namespace

AdvanceResult AudioPipeline::advance(sim::Sim& sim, std::uint32_t steps, const AudioFrame& frame,
                                     game::HitFlash& hit_flash, game::HitMark& hit_mark,
                                     game::RadarActivity& radar_activity) const {
    AdvanceResult result;
    std::vector<audio::Voice> voices;
    std::vector<audio::Voice> own; ///< every shot the player's unit made: its own lane
    // The trigger is judged on the first step: that is the one that applies the order it queued.
    bool judged = !frame.trigger_pulled;
    const bool listening = sink_ != nullptr && sink_->ok() && frame.player_alive_now;
    // A paused game steps nothing, and a sound is only ever derived from a stepped tick: gating the
    // step count here silences the radar's ping and every other voice at once.
    const std::uint32_t ticks = frame.paused ? 0U : steps;
    for (std::uint32_t tick = 0; tick < ticks; ++tick) {
        const bool observing = listening || frame.player_alive_before;
        sim::UnitSnapshot before;
        sim::Tick tick_number = 0;
        if (observing) {
            before = sim.units();
            tick_number = sim.tick();
        }
        if (frame.before_step) {
            frame.before_step();
        }
        sim.step();
        if (frame.stats != nullptr) {
            frame.stats->observe(sim);
        }
        // Presentation only: who moved or fired this step, for the radar's tail. Read from the sim,
        // never written to it.
        radar_activity.observe(sim.units(), sim.shots(), sim.tick());
        // G122: and where the driven side's bouncers came to rest on this step, for the radar's
        // yellow dots. The sim reports no rest event; `resting && rested == 0` is that step.
        if (const sim::Unit* driven = sim.find(frame.player); driven != nullptr) {
            radar_activity.observe_rests(sim.projectiles(), driven->side, sim.tick());
        }
        // A3: every shot of the driven unit's goes back to the app as its cue, for the view's kick.
        // G71: and every one of them is heard, by the sound ITS cue carries -- the weapon's, from
        // `game::kFireSounds` -- whether or not it had a target and however many came this frame.
        // What is refused is the mixer's say (its cap), not an `if` here. The bouncer's bang is
        // which BANG a mortar shot makes, so it is chosen here, per shot.
        bool player_shot_now = false;
        for (const sim::Sim::Shot& shot : sim.shots()) {
            result.muzzles.push_back(AdvanceResult::Muzzle{
                sim.tick(), shot.shooter, sim::weapon_spec(shot.weapon).kick, shot.weapon,
                std::atan2(static_cast<float>(shot.line_x), static_cast<float>(shot.line_y))});
            if (shot.shooter != frame.player) {
                continue;
            }
            player_shot_now = true;
            const game::FireCue& cue = result.fired.emplace_back(game::cue_of(shot));
            if (cue.sound.has_value()) {
                const bool bounced = frame.bouncer_up && cue.weapon == sim::WeaponId::Mortar;
                own.push_back(
                    audio::Voice{bounced ? audio::SoundKind::BouncerBang : *cue.sound, 1.0F, 0.0F});
            }
        }
        // The trigger is judged on the first step, the one that applies the order it queued: the
        // sim launched nothing for the driven unit then, and the gun was reloading or unmounted.
        // This says nothing about WHAT was shot at; the view's kick reads `fired`, not this.
        if (!judged) {
            judged = true;
            result.trigger_refused = !player_shot_now;
        }
        std::vector<sim::Landing> bangs; ///< G69: every lob that came down, to be heard below
        for (const sim::Landing& landing : sim.landings()) {
            if (landing.bounced) { // G200: a contact, not an end: heard, and lights nothing
                bangs.push_back(landing);
            } else {
                result.impacts.push_back(AdvanceResult::Touchdown{sim.tick(), landing});
            }
            if (landing.lob) {
                result.blasts.push_back(AdvanceResult::Touchdown{sim.tick(), landing});
                bangs.push_back(landing);
            }
            if (landing.shooter == frame.player && landing.lob) {
                result.touchdowns.push_back(AdvanceResult::Touchdown{sim.tick(), landing});
            }
        }
        if (!observing) {
            continue;
        }
        const std::vector<sim::BattleEvent> events = sim::events_between(before, sim, tick_number);
        if (game::unit_was_hit(events, frame.player)) {
            hit_flash.hit(sim.tick());
        }
        if (game::shooter_connected(events, frame.player, before)) {
            hit_mark.hit(sim.tick());
        }
        if (!listening) {
            continue;
        }
        if (game::radar_sweeping(sim.tick())) {
            voices.push_back(game::radar_blip_voice());
        }
        for (const sim::Landing& landing : bangs) {
            if (const std::optional<audio::Voice> bang = game::impact_voice(
                    frame.listener, landing.tile_x, landing.tile_y,
                    landing.bounced ? audio::SoundKind::Bounce : audio::SoundKind::Explosion)) {
                voices.push_back(*bang);
            }
        }
        const std::vector<game::Health> health = health_of(before);
        const std::vector<audio::Voice> heard
            = game::sounds_for(events, frame.listener, before, health);
        voices.insert(voices.end(), heard.begin(), heard.end());
    }
    // G202: the welds are a STATE of the battle and not an event in it, so they are read off the
    // sim as it stands, on every frame: a frame that stepped nothing does not stop them, a pause
    // does.
    if (sink_ != nullptr && sink_->ok()) {
        sink_->loop(listening && !frame.paused ? game::weld_voices(sim, frame.listener)
                                               : std::vector<audio::Voice>{});
    }
    if (!own.empty() && sink_ != nullptr && sink_->ok()) {
        sink_->play_own(audio::mix(own, audio::frames_to_play(own), audio::kSampleRate),
                        audio::kSampleRate);
    }
    if (!voices.empty() && sink_ != nullptr && sink_->ok()) {
        const std::vector<float> samples
            = audio::mix(voices, audio::frames_to_play(voices), audio::kSampleRate);
        sink_->play(samples, audio::kSampleRate);
    }
    if (sink_ != nullptr && sink_->ok()) {
        sink_->pump(); // the tail of what is playing reaches the device on every frame
    }
    return result;
}

} // namespace protekt::app
