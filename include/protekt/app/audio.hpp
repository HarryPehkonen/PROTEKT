#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace protekt::app {

/// An audio output that can always fail and never blocks the game loop.
///
/// There is no mixing in here and no callback: the game thread hands over finished stereo samples
/// and the device drains them. A machine with no sound hardware, no SDL, or a driver that falls
/// over yields no AudioOut at all, and the game runs silent.
class AudioOut {
public:
    /// Opens the default output. nullptr means silence, and `error` says why.
    [[nodiscard]] static std::unique_ptr<AudioOut> open(std::string& error);

    /// False once the device has failed; after that `play` does nothing.
    [[nodiscard]] bool ok() const noexcept;

    /// Queues interleaved stereo float samples. Never blocks. If the device already has about
    /// `kMaxQueuedSeconds` waiting the buffer is DROPPED: a late sound is worse than a missing one,
    /// and an unbounded queue would turn one slow frame into seconds of stale gunfire.
    void play(std::span<const float> interleaved_stereo, int sample_rate) noexcept;

    /// The same, on the PLAYER'S OWN LANE: a second stream on the same device, which the device
    /// mixes with the first. A buffer here neither waits behind the first lane's queue nor is
    /// refused because of it, so the shot the player just made is heard now whatever else is
    /// playing.
    void play_own(std::span<const float> interleaved_stereo, int sample_rate) noexcept;

    /// How many buffers `play`/`play_own` have refused at the cap since the device opened. A
    /// silent drop is how "it's quiet again" went unexplained; this is the count the log reads.
    [[nodiscard]] std::uint32_t dropped() const noexcept;

    /// Seconds of audio waiting in the device, both lanes. 0 when it has failed.
    [[nodiscard]] float queued_seconds() const noexcept;

    /// How much the device may be holding before `play` starts dropping.
    static constexpr float kMaxQueuedSeconds = 0.75F;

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
