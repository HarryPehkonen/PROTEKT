// The step-and-listen half of a frame: advance the sim N ticks, derive what the player hears from
// the states either side of each one, and hand ONE mix to the device. Sound never touches the
// simulation, so the strongest thing to pin is that stepping through the pipeline is stepping.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include "protekt/app/audio.hpp"
#include "protekt/app/audio_pipeline.hpp"
#include "protekt/audio/mixer.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using protekt::app::AudioFrame;
using protekt::app::AudioPipeline;
using protekt::app::SampleSink;

class FakeSink final : public SampleSink {
public:
    bool healthy{true};
    int plays{0};
    std::size_t last_samples{0};

    [[nodiscard]] bool ok() const noexcept override { return healthy; }
    void play(std::span<const float> samples, int /*sample_rate*/) noexcept override {
        ++plays;
        last_samples = samples.size();
    }
};

protekt::sim::Sim make_sim() { return protekt::sim::Sim::create(protekt::sim::skirmish(7)); }

AudioFrame frame_for(bool shot_fired) {
    return AudioFrame{protekt::game::Listener{}, shot_fired, true, true};
}

TEST(AudioPipeline, StepsExactlyTheTicksAskedFor) {
    protekt::sim::Sim sim = make_sim();
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    AudioPipeline pipeline{nullptr};
    pipeline.advance(sim, 5, frame_for(false), flash, mark, radar);
    EXPECT_EQ(sim.tick(), 5U);
}

TEST(AudioPipeline, ListeningDoesNotMoveTheSimulation) {
    protekt::sim::Sim heard = make_sim();
    protekt::sim::Sim silent = make_sim();
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    FakeSink sink;
    AudioPipeline listening{&sink};
    listening.advance(heard, 40, frame_for(true), flash, mark, radar);
    for (int i = 0; i < 40; ++i) {
        silent.step();
    }
    EXPECT_EQ(heard.state_hash(), silent.state_hash());
}

/// The first player tank, with its gun loaded: a skirmish's tanks start reloading.
protekt::sim::UnitId loaded_tank(protekt::sim::Sim& sim) {
    protekt::sim::UnitId tank{};
    for (const protekt::sim::Unit& unit : sim.units()) {
        if (unit.side == protekt::sim::Side::Player && unit.kind == protekt::sim::UnitKind::Tank) {
            tank = unit.id;
            break;
        }
    }
    for (int i = 0; i < 20; ++i) {
        sim.step();
    }
    return tank;
}

AudioFrame trigger_for(protekt::sim::UnitId player) {
    return AudioFrame{protekt::game::Listener{}, true, true, true, player};
}

// M5 re-record: this was "a shot at the ground is one mix" with NO shot in the sim. The sound now
// plays if and only if the sim launched the shot, so the shot is made for real.
TEST(AudioPipeline, ALaunchedShotIsOneMixHandedToTheDevice) {
    protekt::sim::Sim sim = make_sim();
    const protekt::sim::UnitId tank = loaded_tank(sim);
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    FakeSink sink;
    AudioPipeline pipeline{&sink};
    sim.enqueue(protekt::sim::Order{
        tank, protekt::sim::orders::FireTowards{protekt::sim::Fixed::from_int(1),
                                                protekt::sim::Fixed::zero(), protekt::sim::UnitId{},
                                                protekt::sim::Fixed::zero()}});
    const protekt::app::AdvanceResult result
        = pipeline.advance(sim, 3, trigger_for(tank), flash, mark, radar);
    EXPECT_FALSE(result.trigger_refused);
    EXPECT_EQ(sink.plays, 1);
    EXPECT_GT(sink.last_samples, 0U);
}

TEST(AudioPipeline, ATriggerTheSimDeclinedMakesNoSoundAndIsReported) {
    protekt::sim::Sim sim = make_sim();
    const protekt::sim::UnitId tank = loaded_tank(sim);
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    FakeSink sink;
    AudioPipeline pipeline{&sink};
    const protekt::app::AdvanceResult result
        = pipeline.advance(sim, 3, trigger_for(tank), flash, mark, radar);
    EXPECT_TRUE(result.trigger_refused) << "no order was queued, so no shot was launched";
    EXPECT_EQ(sink.plays, 0);
}

TEST(AudioPipeline, SilenceIsNotPlayed) {
    protekt::sim::Sim sim = make_sim();
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    FakeSink sink;
    AudioPipeline pipeline{&sink};
    pipeline.advance(sim, 1, frame_for(false), flash, mark, radar);
    EXPECT_EQ(sink.plays, 0);
}

TEST(AudioPipeline, AFailedDeviceIsNeverPlayedTo) {
    protekt::sim::Sim sim = make_sim();
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    FakeSink sink;
    sink.healthy = false;
    AudioPipeline pipeline{&sink};
    pipeline.advance(sim, 3, frame_for(true), flash, mark, radar);
    EXPECT_EQ(sink.plays, 0);
    EXPECT_EQ(sim.tick(), 3U);
}

TEST(AudioPipeline, TheRadarBlipsOnTheTickOfASweepAndOnlyThen) {
    protekt::sim::Sim sim = protekt::sim::Sim::create(protekt::sim::Scenario{
        1,
        {{protekt::sim::UnitKind::Tank, protekt::sim::Side::Player, 20, 20},
         {protekt::sim::UnitKind::Tank, protekt::sim::Side::Enemy, 200, 200}}});
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    FakeSink sink;
    AudioPipeline pipeline{&sink};
    const protekt::sim::UnitId player = sim.units().front().id;
    const AudioFrame frame{protekt::game::Listener{}, false, true, true, player};
    pipeline.advance(sim, protekt::game::kRadarSweepIntervalTicks - 1, frame, flash, mark, radar);
    EXPECT_EQ(sink.plays, 0) << "a quiet battle is silent between sweeps";
    pipeline.advance(sim, 1, frame, flash, mark, radar);
    ASSERT_EQ(sim.tick(), protekt::game::kRadarSweepIntervalTicks);
    EXPECT_EQ(sink.plays, 1) << "the sweep is heard";
    pipeline.advance(sim, protekt::game::kRadarSweepIntervalTicks - 1, frame, flash, mark, radar);
    EXPECT_EQ(sink.plays, 1);
    pipeline.advance(sim, 1, frame, flash, mark, radar);
    EXPECT_EQ(sink.plays, 2) << "and the next one, five seconds on";
}

// A real firing: a mounted enemy turret has no velocity and shoots the player's factory, which has
// no gun, so the turret is only ever the SHOOTER here and never a target. The pipeline
// is what feeds the radar's tail, from the sim's own shots; and feeding it changes nothing in the
// sim.
TEST(AudioPipeline, AnEnemyTurretThatFiresIsRememberedByTheRadarAndTheSimIsUntouched) {
    const protekt::sim::Scenario scenario{
        3,
        {{protekt::sim::UnitKind::Factory, protekt::sim::Side::Player, 40, 40},
         {protekt::sim::UnitKind::Turret, protekt::sim::Side::Enemy, 40, 48}}};
    protekt::sim::Sim sim = protekt::sim::Sim::create(scenario);
    protekt::sim::Sim plain = protekt::sim::Sim::create(scenario);
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    AudioPipeline pipeline{nullptr};
    const protekt::sim::UnitId player = sim.units().front().id;
    const protekt::sim::UnitId turret = sim.units().back().id;
    const AudioFrame frame{protekt::game::Listener{}, false, true, true, player};
    bool fired = false;
    for (int step = 0; step < 240; ++step) {
        pipeline.advance(sim, 1, frame, flash, mark, radar);
        plain.step();
        for (const protekt::sim::Sim::Shot& shot : sim.shots()) {
            fired = fired || shot.shooter == turret;
        }
    }
    ASSERT_TRUE(fired) << "the turret shot at the tank";
    EXPECT_EQ(sim.find(turret)->vx.raw, 0) << "and never moved";
    EXPECT_EQ(sim.find(turret)->vy.raw, 0);
    EXPECT_TRUE(radar.recently_active(turret, sim.tick())) << "the radar heard it fire";
    EXPECT_EQ(sim.state_hash(), plain.state_hash()) << "observing is not in the sim";
}

} // namespace

// G67: "firing a weapon quite often makes no sound". The device refuses a buffer once it holds
// 0.75 s, and every sound shared that one queue: a 0.6 s explosion and a radar blip put it over,
// and the player's own shot, offered next, was dropped without a word. This builds exactly that
// state on the real device (SDL's dummy driver) and fires through the real pipeline.
TEST(AudioPipeline, AShotIsHeardWhileTheDeviceIsFullOfOtherSounds) {
    ::setenv("SDL_AUDIODRIVER", "dummy", 1);
    std::string error;
    const std::unique_ptr<protekt::app::AudioOut> out = protekt::app::AudioOut::open(error);
    if (out == nullptr) {
        GTEST_SKIP() << "no audio device here: " << error;
    }
    const std::vector<float> explosion = protekt::audio::mix(
        std::vector<protekt::audio::Voice>{{protekt::audio::SoundKind::Explosion, 1.0F, 0.0F}},
        protekt::audio::duration_frames(protekt::audio::SoundKind::Explosion));
    for (int i = 0; i < 3; ++i) {
        out->play(explosion, protekt::audio::kSampleRate); // 1.2 s accepted, then the cap holds
    }
    ASSERT_GT(out->queued_seconds(), protekt::app::AudioOut::kMaxQueuedSeconds)
        << "the device must be over its cap for this to mean anything";

    protekt::sim::Sim sim = make_sim();
    const protekt::sim::UnitId tank = loaded_tank(sim);
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    protekt::app::AudioOutSink sink{*out};
    AudioPipeline pipeline{&sink};
    sim.enqueue(protekt::sim::Order{
        tank, protekt::sim::orders::FireTowards{protekt::sim::Fixed::from_int(1),
                                                protekt::sim::Fixed::zero(), protekt::sim::UnitId{},
                                                protekt::sim::Fixed::zero()}});
    const float before = out->queued_seconds();
    const protekt::app::AdvanceResult result
        = pipeline.advance(sim, 1, trigger_for(tank), flash, mark, radar);
    ASSERT_FALSE(result.trigger_refused);
    EXPECT_GT(out->queued_seconds(), before + 0.1F)
        << "the shot the player fired was refused by a device full of other sounds";
}

/// Records which lane each buffer went to, and how long it was.
class LaneSink final : public SampleSink {
public:
    std::vector<std::size_t> effects;
    std::vector<std::size_t> own;
    [[nodiscard]] bool ok() const noexcept override { return true; }
    void play(std::span<const float> samples, int /*rate*/) noexcept override {
        effects.push_back(samples.size());
    }
    void play_own(std::span<const float> samples, int /*rate*/) noexcept override {
        own.push_back(samples.size());
    }
};

std::size_t fire_one_lob(bool bouncer_up) {
    protekt::sim::Sim sim = make_sim();
    const protekt::sim::UnitId tank = loaded_tank(sim);
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    LaneSink sink;
    AudioPipeline pipeline{&sink};
    sim.enqueue(protekt::sim::Order{
        tank, protekt::sim::orders::FireLob{
                  protekt::sim::Fixed::from_int(1), protekt::sim::Fixed::zero(),
                  protekt::sim::UnitId{}, protekt::sim::Fixed::zero(),
                  bouncer_up ? protekt::sim::Round::Bounce : protekt::sim::Round::Contact}});
    AudioFrame frame = trigger_for(tank);
    frame.bouncer_up = bouncer_up;
    const protekt::app::AdvanceResult result = pipeline.advance(sim, 1, frame, flash, mark, radar);
    EXPECT_FALSE(result.trigger_refused);
    EXPECT_TRUE(sink.effects.empty() || sink.effects.size() == 1);
    return sink.own.size() == 1 ? sink.own.front() : 0U;
}

TEST(AudioPipeline, TheBouncerBangsAndTheMortarKeepsTheShot) {
    using protekt::audio::SoundKind;
    const std::size_t bang = fire_one_lob(true);
    const std::size_t shot = fire_one_lob(false);
    EXPECT_EQ(bang, protekt::audio::duration_frames(SoundKind::BouncerBang) * 2U);
    EXPECT_EQ(shot, protekt::audio::duration_frames(SoundKind::YourShot) * 2U);
    EXPECT_GT(bang, shot) << "the bang is a heavier, longer report than the shot it is modelled on";
}

/// Keeps what each lane was given, so a buffer can be held against the mix it should be.
class KeepSink final : public SampleSink {
public:
    std::vector<std::vector<float>> own;
    [[nodiscard]] bool ok() const noexcept override { return true; }
    void play(std::span<const float> /*samples*/, int /*rate*/) noexcept override {}
    void play_own(std::span<const float> samples, int /*rate*/) noexcept override {
        own.emplace_back(samples.begin(), samples.end());
    }
};

std::vector<float> shots_mixed(std::size_t count) {
    using protekt::audio::SoundKind;
    const std::vector<protekt::audio::Voice> voices(count,
                                                    protekt::audio::Voice{SoundKind::YourShot});
    return protekt::audio::mix(voices, protekt::audio::frames_to_play(voices));
}

// G71: a shot at a HOSTILE was silent (only a shot with no target was queued as a voice). A manual
// FireTowards is recorded with NO target whatever it aimed at (the bolt flies a line), so the
// targeted shot is the driven unit's own auto-fire at an enemy in reach. (A first draft of this
// test fired a manual shot "at" a hostile: that passed on the old tree, so it pinned nothing.)
TEST(AudioPipeline, AShotAtAHostileIsHeard) {
    protekt::sim::Sim sim = protekt::sim::Sim::create(protekt::sim::Scenario{
        1,
        {{protekt::sim::UnitKind::Tank, protekt::sim::Side::Player, 40, 40},
         {protekt::sim::UnitKind::Tank, protekt::sim::Side::Enemy, 44, 40}}});
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    KeepSink sink;
    AudioPipeline pipeline{&sink};
    const protekt::sim::UnitId player = sim.units().front().id;
    const AudioFrame frame{protekt::game::Listener{}, false, true, true, player};
    protekt::app::AdvanceResult result;
    for (int i = 0; i < 90 && result.fired.empty(); ++i) {
        result = pipeline.advance(sim, 1, frame, flash, mark, radar);
    }
    ASSERT_EQ(result.fired.size(), 1U) << "the tank shot at the enemy in reach";
    ASSERT_TRUE(sim.shots().front().target.valid()) << "and it was a TARGETED shot";
    ASSERT_EQ(sink.own.size(), 1U) << "a shot at a hostile made no sound";
    EXPECT_EQ(sink.own.front(), shots_mixed(1));
}

// G71: every shot of the driven unit is a voice of its own: a tank that auto-fires at an enemy in
// reach shoots several times over one call, and the call hands the mixer that many voices.
TEST(AudioPipeline, EveryShotInAFrameIsAVoiceOfItsOwn) {
    protekt::sim::Sim sim = protekt::sim::Sim::create(protekt::sim::Scenario{
        1,
        {{protekt::sim::UnitKind::Tank, protekt::sim::Side::Player, 40, 40},
         {protekt::sim::UnitKind::Tank, protekt::sim::Side::Enemy, 44, 40}}});
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    KeepSink sink;
    AudioPipeline pipeline{&sink};
    const protekt::sim::UnitId player = sim.units().front().id;
    const AudioFrame frame{protekt::game::Listener{}, false, true, true, player};
    const protekt::app::AdvanceResult result = pipeline.advance(sim, 90, frame, flash, mark, radar);
    ASSERT_GE(result.fired.size(), 2U) << "the tank must have shot twice for this to mean anything";
    ASSERT_EQ(sink.own.size(), 1U) << "one buffer, every shot's voice in it";
    EXPECT_EQ(sink.own.front(), shots_mixed(result.fired.size()));
}

// G71: the drop log is only worth having if it CAN print. A firefight run faster than the device
// plays (no wall clock here, so the lane fills) must be refused at the cap, counted, and said.
TEST(AudioPipeline, AFirefightThatOutrunsTheDeviceIsCountedAndLogged) {
    ::setenv("SDL_AUDIODRIVER", "dummy", 1);
    std::string error;
    const std::unique_ptr<protekt::app::AudioOut> out = protekt::app::AudioOut::open(error);
    if (out == nullptr) {
        GTEST_SKIP() << "no audio device here: " << error;
    }
    protekt::sim::Sim sim = protekt::sim::Sim::create(protekt::sim::Scenario{
        1,
        {{protekt::sim::UnitKind::Tank, protekt::sim::Side::Player, 40, 40},
         {protekt::sim::UnitKind::Tank, protekt::sim::Side::Enemy, 43, 40}}});
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    std::ostringstream log;
    protekt::app::AudioOutSink sink{*out, &log};
    AudioPipeline pipeline{&sink};
    const protekt::sim::UnitId player = sim.units().front().id;
    const AudioFrame frame{protekt::game::Listener{}, false, true, true, player};
    std::size_t shots = 0;
    for (int i = 0; i < 600; ++i) {
        shots += pipeline.advance(sim, 1, frame, flash, mark, radar).fired.size();
    }
    ASSERT_GT(shots, 10U) << "the unit must fire fast for this to mean anything";
    EXPECT_GT(out->dropped(), 0U) << "the lane was filled past its cap and refused nothing";
    EXPECT_NE(log.str().find("audio dropped"), std::string::npos) << "and the log said nothing";
}
