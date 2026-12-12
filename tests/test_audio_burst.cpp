// G76: "the sound comes and goes". Two candidates were measured against each other:
//   1. the synthesis is done on demand (one `synthesise` is ~0.26 ms at -O2, a shot per frame);
//   2. the device QUEUES every sound after the last, so a firefight puts seconds of audio between a
//      shot and the ear, and the cap then refuses what is left.
// The second is the cause (before the change: 1.2-1.9 s queued in a tank's firefight at 60 fps,
// refused buffers on every unit tried). These tests hold the fix to what he hears, in REAL time on
// the real device (SDL's dummy driver), which the earlier drop test never did: it ran with no
// clock.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "protekt/app/audio.hpp"
#include "protekt/app/audio_pipeline.hpp"
#include "protekt/audio/mixer.hpp"
#include "protekt/audio/synth.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using protekt::app::AudioOut;
using protekt::audio::SoundKind;

double micros(Clock::duration d) {
    return static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count())
           / 1000.0;
}

template <typename F> double median_micros(int runs, const F& f) {
    std::vector<double> t;
    for (int i = 0; i < runs; ++i) {
        const auto start = Clock::now();
        f();
        t.push_back(micros(Clock::now() - start));
    }
    std::sort(t.begin(), t.end());
    return t[t.size() / 2];
}

std::unique_ptr<AudioOut> dummy_device() {
    ::setenv("SDL_AUDIODRIVER", "dummy", 1);
    std::string error;
    return AudioOut::open(error);
}

// Candidate 1, measured: what one shot costs to make, and what a mix of it costs once the sounds
// are made. The mix of a burst of ten shots is one call, so it is the second number that is paid.
TEST(AudioBurst, AMixReadsTheSoundsAlreadyMadeAndDoesNotSynthesiseThem) {
    protekt::audio::prepare_sounds();
    auto make = [] { (void)protekt::audio::synthesise(SoundKind::Explosion); };
    const double made = median_micros(100, make);
    const std::vector<protekt::audio::Voice> burst(
        10, protekt::audio::Voice{SoundKind::Explosion, 1.0F, 0.0F});
    // One frame of the mix: the summing is then nothing, so what is left is whatever the mix does
    // to GET the sounds. Making one of them costs `made`; reading the table must cost a tenth.
    const double mixed = median_micros(100, [&] { (void)protekt::audio::mix(burst, 1); });
    std::cout << "[G76] synthesise(Explosion) " << made
              << " us; the mix's own cost for ten of them, sounds already made: " << mixed
              << " us\n";
    EXPECT_LT(mixed * 10.0, made);
}

// Candidate 2, in real time: sixty frames a second, a tick every other frame (30 a second), a gun
// that fires faster than its sound is long, and an enemy firing back so the effects are busy too.
// Before: the device held 1.2-1.9 s and refused buffers. Now it is never given more than the lead.
void fire_for_four_seconds(protekt::sim::UnitKind kind, std::size_t min_shots) {
    const std::unique_ptr<AudioOut> out = dummy_device();
    if (out == nullptr) {
        GTEST_SKIP() << "no audio device here";
    }
    protekt::sim::Sim sim = protekt::sim::Sim::create(protekt::sim::Scenario{
        1,
        {{kind, protekt::sim::Side::Player, 40, 40},
         {protekt::sim::UnitKind::Turret, protekt::sim::Side::Enemy, 44, 40}}});
    protekt::game::HitFlash flash;
    protekt::game::HitMark mark;
    protekt::game::RadarActivity radar;
    std::ostringstream log;
    protekt::app::AudioOutSink sink{*out, &log};
    protekt::app::AudioPipeline pipeline{&sink};
    const protekt::sim::UnitId player = sim.units().front().id;
    const protekt::app::AudioFrame frame{protekt::game::Listener{}, false, true, true, player};
    std::size_t shots = 0;
    float worst_queue = 0.0F;
    const auto start = Clock::now();
    for (int i = 0; i < 60 * 4; ++i) {
        shots += pipeline
                     .advance(sim, static_cast<std::uint32_t>(i % 2 == 0 ? 1 : 0), frame, flash,
                              mark, radar)
                     .fired.size();
        worst_queue = std::max(worst_queue, out->queued_seconds());
        std::this_thread::sleep_until(start + std::chrono::microseconds((i + 1) * 16667));
    }
    std::cout << "[G76] unit " << static_cast<int>(kind) << ": " << shots << " shots, worst queue "
              << worst_queue << " s (lead " << AudioOut::kLeadSeconds << " s), ran dry "
              << out->starved() << " times\n";
    ASSERT_GE(shots, min_shots) << "the unit must fire for this to mean anything";
    EXPECT_LE(worst_queue, AudioOut::kLeadSeconds + 0.02F)
        << "a sound waited behind others: the gun and its sound drift apart";
}

TEST(AudioBurst, AScoutThatFiresSixASecondIsNeverHeardLate) {
    fire_for_four_seconds(protekt::sim::UnitKind::Scout, 8);
}

TEST(AudioBurst, ATankInAFirefightIsNeverHeardLate) {
    fire_for_four_seconds(protekt::sim::UnitKind::Tank, 4);
}

// The log, in the failure he can actually have: the game loop away longer than the device holds.
// (The old log spoke only of a REFUSED buffer, which is not what he heard -- a sound heard a second
// late was never refused -- so he never saw it.) Nothing is mocked: a real device, a real sound,
// and a real wall-clock gap.
TEST(AudioBurst, ALoopThatStallsPastTheLeadIsCountedAndLogged) {
    const std::unique_ptr<AudioOut> out = dummy_device();
    if (out == nullptr) {
        GTEST_SKIP() << "no audio device here";
    }
    std::ostringstream log;
    protekt::app::AudioOutSink sink{*out, &log};
    const std::vector<float> explosion = protekt::audio::mix(
        std::vector<protekt::audio::Voice>{{SoundKind::Explosion, 1.0F, 0.0F}},
        protekt::audio::duration_frames(SoundKind::Explosion));
    sink.play(explosion, protekt::audio::kSampleRate); // 0.6 s of sound, 0.1 s of it handed over
    EXPECT_EQ(out->starved(), 0U);
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the game loop is away
    sink.pump();
    EXPECT_EQ(out->starved(), 1U);
    EXPECT_NE(log.str().find("audio ran dry"), std::string::npos) << log.str();
    EXPECT_NE(log.str().find("ms between audio updates"), std::string::npos) << log.str();
}

TEST(AudioBurst, AFrameLoopThatKeepsUpNeverRunsDry) {
    const std::unique_ptr<AudioOut> out = dummy_device();
    if (out == nullptr) {
        GTEST_SKIP() << "no audio device here";
    }
    const std::vector<float> explosion = protekt::audio::mix(
        std::vector<protekt::audio::Voice>{{SoundKind::Explosion, 1.0F, 0.0F}},
        protekt::audio::duration_frames(SoundKind::Explosion));
    out->play(explosion, protekt::audio::kSampleRate);
    for (int i = 0; i < 45; ++i) { // 0.75 s at 60 fps: the whole sound and its end
        out->pump();
        std::this_thread::sleep_for(std::chrono::microseconds(16667));
    }
    EXPECT_EQ(out->starved(), 0U);
    EXPECT_NEAR(out->queued_seconds(), 0.0F, 0.12F);
}

} // namespace
