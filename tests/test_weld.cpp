// G202, THE WELD. Harri, 2027-01-01: "I like that there's light, but I feel like something is
// missing." The beam gets a source you can see (a nozzle at the truck's skin, a bloom at the
// patient's), the flicker of an arc, and the sound of one -- and the sound is only the sound.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "protekt/app/audio.hpp"
#include "protekt/app/audio_pipeline.hpp"
#include "protekt/audio/mixer.hpp"
#include "protekt/audio/synth.hpp"
#include "protekt/game/radar.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/sounds.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/spec.hpp"

namespace {

namespace app = protekt::app;
namespace audio = protekt::audio;
namespace game = protekt::game;
namespace sim = protekt::sim;

using game::SceneVertex;
using Place = std::array<float, 3>;

constexpr int kRowY = 60;
constexpr int kPatientX = 60;
constexpr int kTruckX = 64;

sim::Spawn spawn(sim::UnitKind kind, sim::Side side, int x, int y, std::uint16_t hp = 0) {
    sim::Spawn s{};
    s.kind = kind;
    s.side = side;
    s.tile_x = x;
    s.tile_y = y;
    s.hp = hp;
    return s;
}

/// A tank on `hp` hit points (0: whole) and a friendly truck four tiles east that points at it.
sim::Scenario one_weld(std::uint16_t hp, std::uint64_t seed = 42) {
    sim::Scenario s;
    s.seed = seed;
    s.spawns = {spawn(sim::UnitKind::Tank, sim::Side::Player, kPatientX, kRowY, hp),
                spawn(sim::UnitKind::ServiceTruck, sim::Side::Player, kTruckX, kRowY),
                spawn(sim::UnitKind::Factory, sim::Side::Enemy, 200, 200)};
    s.spawns.at(1).face_x = -1;
    return s;
}

sim::Sim rig(std::uint16_t hp, std::uint64_t seed = 42) {
    return sim::Sim::create(one_weld(hp, seed));
}

game::SceneOptions view(std::uint64_t seed = 42) {
    game::SceneOptions o;
    o.seed = seed;
    o.radius_tiles = 14;
    o.camera.x = static_cast<float>(kPatientX + 2) * game::kMetresPerTile;
    o.camera.z = static_cast<float>(kRowY - 8) * game::kMetresPerTile;
    o.camera.y = 9.0F;
    o.show_ship_gauge = false;
    o.show_ledger = false;
    return o;
}

/// Every vertex of the frame in one of the emitters' two inks (none of the beam's palette is).
std::vector<SceneVertex> inked(const game::Scene& scene, const Place& ink) {
    std::vector<SceneVertex> found;
    for (const SceneVertex& v : scene.vertices) {
        if (v.colour == ink) {
            found.push_back(v);
        }
    }
    return found;
}
std::vector<SceneVertex> cores(const game::Scene& scene) {
    return inked(scene, game::kRepairEmitterCoreInk);
}
std::vector<SceneVertex> halos(const game::Scene& scene) {
    return inked(scene, game::kRepairEmitterHaloInk);
}

/// The middle of ball number `n` of `balls`.
Place middle(const std::vector<SceneVertex>& balls, std::size_t n) {
    Place centre{};
    for (std::size_t i = 0; i < game::kSphereVertices; ++i) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            centre.at(axis) += balls.at((n * game::kSphereVertices) + i).position.at(axis)
                               / static_cast<float>(game::kSphereVertices);
        }
    }
    return centre;
}

/// What the sink was told to keep sounding, frame by frame.
class LoopSink final : public app::SampleSink {
public:
    std::vector<std::vector<audio::Voice>> said{};
    int plays{0};
    bool healthy{true};

    [[nodiscard]] bool ok() const noexcept override { return healthy; }
    void play(std::span<const float> /*stereo*/, int /*rate*/) noexcept override { ++plays; }
    void loop(std::span<const audio::Voice> voices) noexcept override {
        said.emplace_back(voices.begin(), voices.end());
    }
    [[nodiscard]] bool sounding() const { return !said.empty() && !said.back().empty(); }
};

/// What a frame steps through, with an ear beside the truck.
struct Ears {
    game::HitFlash flash;
    game::HitMark mark;
    game::RadarActivity radar;
    app::AudioFrame frame{.listener
                          = game::Listener{static_cast<float>(kTruckX) * game::kMetresPerTile,
                                           static_cast<float>(kRowY - 4) * game::kMetresPerTile},
                          .player_alive_before = true,
                          .player_alive_now = true};

    void step(const app::AudioPipeline& pipeline, sim::Sim& battle, std::uint32_t steps = 1) {
        pipeline.advance(battle, steps, frame, flash, mark, radar);
    }
};

double rms(std::span<const float> samples) {
    double sum = 0.0;
    for (const float s : samples) {
        sum += static_cast<double>(s) * static_cast<double>(s);
    }
    return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
}

// ---- the source
// ---------------------

TEST(WeldEmitter, IsDrawnWhileTheBeamIsAndNeverWithoutOne) {
    EXPECT_TRUE(cores(game::build_scene(rig(0), view())).empty()) << "a whole patient: no beam";
    EXPECT_TRUE(halos(game::build_scene(rig(0), view())).empty());
    // Through a whole repair and past its end: the source is there exactly when the link is.
    sim::Sim battle = rig(1);
    bool ended = false;
    for (int t = 0; t < 4000 && !ended; t += 10) {
        const bool linked = !game::repair_links(battle).empty();
        const game::Scene scene = game::build_scene(battle, view());
        ASSERT_EQ(cores(scene).size(), linked ? 2 * game::kSphereVertices : 0U) << "tick " << t;
        ASSERT_EQ(halos(scene).size(), linked ? 2 * game::kSphereVertices : 0U) << "tick " << t;
        ended = !linked;
        for (int i = 0; i < 10; ++i) {
            battle.step();
        }
    }
    EXPECT_TRUE(ended) << "the repair never ended, so its end was never seen";
}

TEST(WeldEmitter, IsPartOfTheBeamsOwnRunOfLight) {
    const game::Scene scene = game::build_scene(rig(1), view());
    ASSERT_EQ(scene.glows.size(), 1U);
    const game::GlowRun run = scene.glows.at(0);
    std::size_t inside = 0;
    for (std::size_t i = run.first; i < run.first + run.count; ++i) {
        const auto& ink = scene.vertices.at(i).colour;
        inside += ink == game::kRepairEmitterCoreInk || ink == game::kRepairEmitterHaloInk ? 1 : 0;
    }
    EXPECT_EQ(inside, game::kRepairEmitterVertices);
}

TEST(WeldEmitter, StandsJustOutsideEachHullWhereTheBeamCrossesItsSkin) {
    // The beam runs centre to centre, so a ball at its end is INSIDE the truck and never seen. The
    // truck is drawn pointing at the patient (nose 1.4 m from its middle); the tank stands side on,
    // and a metre up it is its turret the beam meets, over the deck.
    const sim::Sim battle = rig(1);
    const game::Headings headings; // a standing truck is drawn as the sim says it points
    game::SceneOptions options = view();
    options.headings = &headings;
    const std::vector<SceneVertex> balls = cores(game::build_scene(battle, options));
    ASSERT_EQ(balls.size(), 2 * game::kSphereVertices);
    const float truck_x = static_cast<float>(battle.units().at(1).x.raw) / 65536.0F * 2.0F;
    const float tank_x = static_cast<float>(battle.units().at(0).x.raw) / 65536.0F * 2.0F;
    const Place nozzle = middle(balls, 0);
    const Place bloom = middle(balls, 1);
    EXPECT_GT(truck_x - nozzle.at(0), 1.3F) << "inside the truck";
    EXPECT_LT(truck_x - nozzle.at(0), 1.9F) << "adrift in front of it";
    EXPECT_GT(bloom.at(0) - tank_x, 0.3F) << "inside the tank";
    EXPECT_LT(bloom.at(0) - tank_x, 1.2F) << "adrift beside it";
}

TEST(WeldEmitter, IsBrighterThanTheBeamAtEveryTick) {
    sim::Sim battle = rig(1);
    for (int t = 0; t < 60; ++t) {
        const game::Scene scene = game::build_scene(battle, view());
        const std::vector<SceneVertex> balls = cores(scene);
        ASSERT_FALSE(balls.empty());
        for (const auto& ink : game::kRepairBeamPalette) {
            const std::vector<SceneVertex> beads = inked(scene, ink);
            ASSERT_FALSE(beads.empty());
            ASSERT_GT(balls.front().alpha, beads.front().alpha) << "tick " << t;
        }
        battle.step();
    }
}

// ---- the flicker
// ---------------------

TEST(WeldFlicker, IsAFunctionOfTheSeedAndTheTickAlone) {
    // A second weld elsewhere, between other units with other ids: at one tick of one seed every
    // emitter in the battle is exactly as bright, and it is the number the function gives.
    sim::Scenario two = one_weld(1);
    two.spawns.insert(two.spawns.begin(),
                      spawn(sim::UnitKind::Scout, sim::Side::Player, 50, 50)); // shifts every id
    two.spawns.push_back(spawn(sim::UnitKind::Tank, sim::Side::Player, 60, 66, 1));
    two.spawns.push_back(spawn(sim::UnitKind::ServiceTruck, sim::Side::Player, 64, 66));
    two.spawns.back().face_x = -1;
    sim::Sim one = rig(1);
    sim::Sim pair = sim::Sim::create(two);
    for (sim::Tick t = 0; t < 40; ++t) {
        const float level = game::repair_flicker(42, t, game::kRepairEmitterFlicker);
        const std::vector<SceneVertex> alone = cores(game::build_scene(one, view()));
        const std::vector<SceneVertex> both = cores(game::build_scene(pair, view()));
        ASSERT_EQ(alone.size(), 2 * game::kSphereVertices);
        ASSERT_GE(both.size(), 4 * game::kSphereVertices);
        for (const SceneVertex& v : alone) {
            ASSERT_EQ(v.alpha, level * game::kRepairNozzle.core_alpha) << "tick " << t;
        }
        for (const SceneVertex& v : both) {
            ASSERT_EQ(v.alpha, alone.front().alpha) << "tick " << t;
        }
        one.step();
        pair.step();
    }
}

TEST(WeldFlicker, MovesAFewTimesASecondAndDeepEnoughToSee) {
    std::set<float> levels;
    int changes = 0;
    constexpr sim::Tick kSeconds = 10;
    for (sim::Tick t = 0; t < kSeconds * sim::kTicksPerSecond; ++t) {
        const float level = game::repair_flicker(42, t, 0.5F);
        ASSERT_GT(level, 0.5F - 1e-6F);
        ASSERT_LE(level, 1.0F);
        levels.insert(level);
        changes += t > 0 && level != game::repair_flicker(42, t - 1, 0.5F) ? 1 : 0;
    }
    ASSERT_FALSE(levels.empty());
    EXPECT_LT(*levels.begin(), 0.6F);
    EXPECT_GT(*levels.rbegin(), 0.9F);
    EXPECT_GE(changes, 3 * static_cast<int>(kSeconds)) << "a lamp, not an arc";
    EXPECT_LE(changes, 10 * static_cast<int>(kSeconds)) << "a buzz no eye can follow";
    EXPECT_NE(game::repair_flicker(42, 8, 0.5F), game::repair_flicker(43, 8, 0.5F)) << "the seed";
}

TEST(WeldFlicker, TakesTheBeamsAlphaWithIt) {
    sim::Sim battle = rig(1);
    std::set<float> alphas;
    for (sim::Tick t = 0; t < 40; ++t) {
        const std::vector<SceneVertex> beads
            = inked(game::build_scene(battle, view()), game::kRepairBeamPalette.front());
        ASSERT_FALSE(beads.empty());
        for (const SceneVertex& v : beads) {
            ASSERT_EQ(v.alpha, game::kRepairBeamAlpha
                                   * game::repair_flicker(42, t, game::kRepairBeamFlicker));
        }
        alphas.insert(beads.front().alpha);
        battle.step();
    }
    EXPECT_GE(alphas.size(), 5U);
}

TEST(WeldFlicker, TheSameBattleTwiceHasTheSameEmitterVertices) {
    sim::Sim first = rig(1);
    sim::Sim second = rig(1);
    for (int t = 0; t < 40; ++t) {
        for (const Place& ink : {game::kRepairEmitterCoreInk, game::kRepairEmitterHaloInk}) {
            const std::vector<SceneVertex> a = inked(game::build_scene(first, view()), ink);
            const std::vector<SceneVertex> b = inked(game::build_scene(second, view()), ink);
            ASSERT_EQ(a.size(), 2 * game::kSphereVertices);
            ASSERT_EQ(a.size(), b.size());
            for (std::size_t i = 0; i < a.size(); ++i) {
                ASSERT_EQ(a.at(i).position, b.at(i).position) << "tick " << t;
                ASSERT_EQ(a.at(i).alpha, b.at(i).alpha) << "tick " << t;
            }
        }
        first.step();
        second.step();
    }
}

// ---- the sound
// ---------------------

TEST(WeldSound, StartsWhenALinkAppearsAndStopsWhenItGoes) {
    LoopSink sink;
    const app::AudioPipeline pipeline{&sink};
    Ears ears;
    sim::Sim whole = rig(0);
    ears.step(pipeline, whole);
    EXPECT_FALSE(sink.sounding()) << "nothing is mended";

    sim::Sim battle = rig(1);
    int heard = 0;
    bool ended = false;
    for (int t = 0; t < 4000 && !ended; ++t) {
        ears.step(pipeline, battle);
        const bool linked = !game::repair_links(battle).empty();
        ASSERT_EQ(sink.sounding(), linked) << "tick " << battle.tick();
        heard += sink.sounding() ? 1 : 0;
        ended = !linked;
    }
    EXPECT_GT(heard, 100);
    EXPECT_TRUE(ended);
}

TEST(WeldSound, GoesOnThroughAFrameThatStepsNothingAndStopsForAPauseOrADeadPlayer) {
    LoopSink sink;
    const app::AudioPipeline pipeline{&sink};
    Ears ears;
    sim::Sim battle = rig(1);
    ears.step(pipeline, battle);
    ASSERT_TRUE(sink.sounding());
    ears.step(pipeline, battle, 0); // a fast screen: no tick was due
    EXPECT_TRUE(sink.sounding()) << "a 60 Hz screen over a 30 Hz sim would stutter";
    ears.frame.paused = true;
    const game::Scene before = game::build_scene(battle, view());
    ears.step(pipeline, battle, 3);
    EXPECT_FALSE(sink.sounding()) << "paused";
    const game::Scene after = game::build_scene(battle, view());
    ASSERT_EQ(cores(before).size(), 2 * game::kSphereVertices);
    EXPECT_EQ(cores(before).front().alpha, cores(after).front().alpha) << "a paused arc is still";
    ears.frame.paused = false;
    ears.step(pipeline, battle);
    EXPECT_TRUE(sink.sounding()) << "and back";
    ears.frame.player_alive_now = false;
    ears.step(pipeline, battle);
    EXPECT_FALSE(sink.sounding()) << "a dead player listens from nowhere";
}

TEST(WeldSound, FadesWithDistanceAndComesFromTheTrucksSide) {
    const sim::Sim battle = rig(1);
    const float truck_x = static_cast<float>(kTruckX) * game::kMetresPerTile;
    const float row = static_cast<float>(kRowY) * game::kMetresPerTile;
    const auto from = [&](float dx, float dz) {
        return game::weld_voices(battle, game::Listener{truck_x + dx, row + dz});
    };
    ASSERT_EQ(from(0.0F, -6.0F).size(), 1U);
    EXPECT_EQ(from(0.0F, -6.0F).front().kind, audio::SoundKind::Weld);
    EXPECT_NEAR(from(0.0F, -6.0F).front().pan, 0.0F, 0.2F) << "dead ahead";
    // Yaw 0 looks along +Z with -X on the right hand (the camera's own frame, as the guns' pan).
    ASSERT_EQ(from(10.0F, 0.0F).size(), 1U);
    EXPECT_GT(from(10.0F, 0.0F).front().pan, 0.9F);
    EXPECT_LT(from(-10.0F, 0.0F).front().pan, -0.9F);
    EXPECT_GT(from(0.0F, -6.0F).front().gain, from(0.0F, -20.0F).front().gain);
    EXPECT_GT(from(0.0F, -20.0F).front().gain, from(0.0F, -40.0F).front().gain);
    const float beyond = (game::kWeldEarshotTiles + 1.0F) * game::kMetresPerTile;
    EXPECT_TRUE(from(0.0F, -beyond).empty()) << "beyond earshot, nothing";
}

TEST(WeldSound, ATruckMendingTwoHasOneTorch) {
    sim::Scenario s = one_weld(1);
    s.spawns.push_back(spawn(sim::UnitKind::Tank, sim::Side::Player, kPatientX, kRowY + 1, 1));
    const sim::Sim battle = sim::Sim::create(s);
    ASSERT_EQ(game::repair_links(battle).size(), 2U);
    EXPECT_EQ(game::weld_voices(battle, game::Listener{120.0F, 110.0F}).size(), 1U);
}

TEST(WeldSound, NoSoundLeavesTheLoopSilentAndTheBeamUnchanged) {
    // `--no-sound` is a pipeline with no sink (`game.cpp`); a device that failed is the other way
    // to be silent. Neither may move the battle or one vertex of the picture.
    LoopSink sink;
    LoopSink broken;
    broken.healthy = false;
    const app::AudioPipeline loud{&sink};
    const app::AudioPipeline silent{nullptr};
    const app::AudioPipeline failed{&broken};
    Ears ears;
    sim::Sim heard = rig(1);
    sim::Sim unheard = rig(1);
    sim::Sim dead = rig(1);
    for (int t = 0; t < 40; ++t) {
        ears.step(loud, heard);
        ears.step(silent, unheard);
        ears.step(failed, dead);
        ASSERT_TRUE(sink.sounding());
        ASSERT_EQ(heard.state_hash(), unheard.state_hash());
        ASSERT_EQ(heard.state_hash(), dead.state_hash());
        const game::Scene a = game::build_scene(heard, view());
        const game::Scene b = game::build_scene(unheard, view());
        ASSERT_EQ(cores(b).size(), 2 * game::kSphereVertices);
        ASSERT_EQ(a.vertices.size(), b.vertices.size());
        for (std::size_t i = 0; i < a.vertices.size(); ++i) {
            ASSERT_EQ(a.vertices.at(i).position, b.vertices.at(i).position);
            ASSERT_EQ(a.vertices.at(i).alpha, b.vertices.at(i).alpha);
        }
    }
    EXPECT_TRUE(broken.said.empty()) << "a failed device is told nothing";
}

TEST(WeldSound, GoesRoundWithoutAClickOrAGap) {
    const std::vector<float> once = audio::synthesise(audio::SoundKind::Weld);
    ASSERT_GT(once.size(), static_cast<std::size_t>(audio::kSampleRate));
    const double whole = rms(once);
    ASSERT_GT(whole, 0.02);
    // The 20 ms either side of the seam, end then start, as the ear gets them.
    const std::size_t edge = static_cast<std::size_t>(audio::kSampleRate) / 50;
    std::vector<float> seam(once.end() - static_cast<std::ptrdiff_t>(edge), once.end());
    seam.insert(seam.end(), once.begin(), once.begin() + static_cast<std::ptrdiff_t>(edge));
    EXPECT_GT(rms(seam), 0.5 * whole) << "the loop breathes at its seam";
    EXPECT_LT(rms(seam), 2.0 * whole);
}

TEST(WeldSound, TheTimelineLoopsItUnderEverythingElseAndRampsItsEdges) {
    audio::Timeline line;
    EXPECT_FALSE(line.sounding());
    const std::vector<audio::Voice> left{{audio::SoundKind::Weld, 1.0F, -1.0F}};
    line.loop(left);
    ASSERT_TRUE(line.sounding());
    EXPECT_EQ(line.pending_frames(), 0U) << "a loop is not a sound that waits";
    const std::vector<float> start = line.take(480);
    ASSERT_EQ(start.size(), 960U) << "all it is asked for";
    EXPECT_LT(std::abs(start.at(2)), 0.01F) << "it comes up from nothing";
    // Five seconds: past the sound's own end more than twice, and never a silent tenth.
    double heard = 0.0;
    for (int i = 0; i < 50; ++i) {
        line.loop(left); // said again every frame: it must not start over
        const std::vector<float> tenth = line.take(4800);
        ASSERT_EQ(tenth.size(), 9600U);
        ASSERT_GT(rms(tenth), 0.01) << "tenth " << i;
        for (std::size_t f = 0; f < 4800; ++f) {
            heard = std::max(heard, static_cast<double>(std::abs(tenth.at((2 * f) + 1))));
        }
    }
    EXPECT_LT(heard, 1e-3) << "hard left is not on the right";
    // A shot over it is heard whole, over it.
    const std::vector<float> shot(200, 0.25F);
    audio::Timeline plain;
    audio::Timeline over;
    plain.loop(left);
    over.loop(left);
    over.add(shot);
    const std::vector<float> without = plain.take(100);
    const std::vector<float> with = over.take(100);
    for (std::size_t i = 0; i < with.size(); ++i) {
        ASSERT_NEAR(with.at(i) - without.at(i), 0.25F, 1e-5F);
    }
    // And it goes: down over the ramp, then nothing at all.
    line.loop({});
    (void)line.take(static_cast<std::size_t>(audio::Timeline::kLoopRampSeconds
                                             * static_cast<float>(audio::kSampleRate))
                    + 2);
    EXPECT_FALSE(line.sounding());
    EXPECT_TRUE(line.take(480).empty());
}

TEST(WeldSound, ReachesARealDeviceAndLeavesItWhenTheWeldEnds) {
    ::setenv("SDL_AUDIODRIVER", "dummy", 1);
    std::string error;
    const std::unique_ptr<app::AudioOut> out = app::AudioOut::open(error);
    if (out == nullptr) {
        GTEST_SKIP() << "no audio device here: " << error;
    }
    app::AudioOutSink sink{*out};
    const app::AudioPipeline pipeline{&sink};
    Ears ears;
    sim::Sim whole = rig(0);
    ears.step(pipeline, whole);
    EXPECT_EQ(out->queued_seconds(), 0.0F);
    sim::Sim battle = rig(1);
    ears.step(pipeline, battle);
    EXPECT_GT(out->queued_seconds(), 0.0F);
    EXPECT_LE(out->queued_seconds(), app::AudioOut::kLeadSeconds + 0.02F);
}

} // namespace
