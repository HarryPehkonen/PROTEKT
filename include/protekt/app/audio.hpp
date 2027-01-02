#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "protekt/audio/mixer.hpp"

namespace protekt::app {

/// An audio output that can always fail and never blocks the game loop.
///
/// There is no callback and the game thread is the only mixer, but the device is NOT handed whole
/// sounds to queue (G76): a queue plays one buffer after another, so a gun that fires faster than
/// its sound is long, or any firefight, put seconds of audio between the shot and the ear until a
/// cap refused the rest -- "sometimes it works". Sounds are instead laid over each other in a
/// timeline here, and `pump` feeds the device only the next `kLeadSeconds`. A new sound is
/// therefore heard within the lead, whatever else is playing, and nothing is ever refused.
///
/// A machine with no sound hardware, no SDL, or a driver that falls over yields no AudioOut at all,
/// and the game runs silent.
class AudioOut {
public:
    /// Opens the default output. nullptr means silence, and `error` says why.
    [[nodiscard]] static std::unique_ptr<AudioOut> open(std::string& error);

    /// False once the device has failed; after that `play` does nothing.
    [[nodiscard]] bool ok() const noexcept;

    /// Starts a sound now, over whatever is playing. Interleaved stereo float. Never blocks and
    /// never refuses: what it costs is the lead, not a drop.
    void play(std::span<const float> interleaved_stereo, int sample_rate) noexcept;

    /// G202: what goes round and round from now on (`audio::Timeline::loop`); none ends it. Heard
    /// at the next `pump`.
    void loop(std::span<const audio::Voice> voices) noexcept;

    /// Tops the device up to `kLeadSeconds` from what is playing. Called by `play` and once per
    /// frame by the pipeline: the tail of a sound only reaches the device if somebody calls this.
    void pump() noexcept;

    /// How many times the device ran DRY while a sound was still waiting: the game loop went longer
    /// between calls than the lead covers, and the sound broke up. This, not a refusal, is the one
    /// way left for a sound to be wrong, so it is the count the log reads.
    [[nodiscard]] std::uint32_t starved() const noexcept;

    /// How long the game loop had gone between `pump`s when the device last ran dry.
    [[nodiscard]] float last_stall_seconds() const noexcept;

    /// Seconds of audio waiting in the device. 0 when it has failed.
    [[nodiscard]] float queued_seconds() const noexcept;

    /// How far ahead the device is fed: the longest a sound can wait behind another (the latency),
    /// and the longest the game loop may stall before the device runs dry. Ten frames of a slow
    /// 100 fps, six of a 60 fps, three of a 30.
    static constexpr float kLeadSeconds = 0.1F;

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;
    AudioOut(AudioOut&&) = delete;
    AudioOut& operator=(AudioOut&&) = delete;
    ~AudioOut();

private:
    struct Impl;
    explicit AudioOut(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace protekt::app
