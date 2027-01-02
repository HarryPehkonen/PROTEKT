#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "protekt/audio/synth.hpp"

namespace protekt::audio {

/// One sound to play, where in the stereo field, and how loud.
struct Voice {
    SoundKind kind{};
    float gain{1.0F}; ///< 0..1
    float pan{0.0F};  ///< -1 hard left, 0 centre, +1 hard right
};

/// Mixes voices into interleaved stereo: `frames * 2` samples, L,R,L,R... Every voice starts at
/// frame 0 of the buffer; a voice longer than `frames` is cut off, a shorter one is followed by
/// silence. No voices gives an all-zero buffer of the right length.
///
/// PANNING IS EQUAL-POWER: the left and right gains are cos and sin of a quarter turn swept by the
/// pan, so L^2 + R^2 is constant. A linear pan dips 3 dB in the middle, which makes a sound seem
/// to get quieter as it crosses in front of you -- the one position a threat should not sound weak.
/// A centred voice therefore sits at 0.707 on each side, not 1.
///
/// The output NEVER leaves [-1, 1]. If the sum would, the WHOLE buffer is divided by its peak
/// rather than each sample being clipped: clipping flattens the loudest moments (a shot and an
/// explosion landing together) into a buzz of added harmonics, where a single scale keeps every
/// waveform's shape and only turns it down. It is deterministic, and it costs the quiet parts of
/// that buffer some level, which is the right sacrifice when something loud has just happened.
[[nodiscard]] std::vector<float> mix(std::span<const Voice> voices, std::size_t frames,
                                     int sample_rate = kSampleRate) noexcept;

/// Makes every sound once, now, so that the first shot of a battle costs the same as the hundredth.
/// `mix` at the default rate reads these tables and never synthesises: they are 3.84 s of mono at
/// 48 kHz, about 740 KB for all seven kinds (the weld's two seconds are half of it). Safe to call
/// again and from any thread.
void prepare_sounds();

/// THE SOUNDS THAT ARE PLAYING, as one stretch of stereo that the device is fed from.
///
/// A device queue plays what it is given one buffer AFTER another, so handing it every shot as a
/// buffer of its own queues a rapid gun behind itself: a shot every 5 ticks is 0.25 s of sound
/// every 0.17 s, and the sound of the gun falls ever further behind it until a cap refuses it. The
/// cure is not a larger or a smaller cap but not to queue sounds at all: `add` lays a new buffer
/// over what is still playing, starting NOW, and `take` hands the device only the next few
/// milliseconds. What is waiting here is never longer than the longest sound, however many are
/// added.
class Timeline {
public:
    /// Lays `stereo` (interleaved) over the sound still waiting, from its first frame.
    void add(std::span<const float> stereo);
    /// The next `frames` frames (fewer if less is waiting), removed. Where overlapping sounds sum
    /// past 0.8 they are rounded off smoothly toward 1; nothing below 0.8 is touched, and nothing
    /// ever leaves [-1, 1].
    /// While a loop is sounding it is always all `frames`: a loop has no end to run out at.
    [[nodiscard]] std::vector<float> take(std::size_t frames);
    [[nodiscard]] std::size_t pending_frames() const noexcept { return pending_.size() / 2; }

    /// G202: THE LOOP. From the next frame taken, `voices` (all of one kind) go round and round
    /// under everything `add`ed, until the next call says otherwise; none of them ends it. It is a
    /// LEVEL and not an event, so it is safe to say the same thing every frame. Each ear's level
    /// is the sum of the voices' (`mix`'s equal-power pan), at most 1, and moves to a new one over
    /// `kLoopRampSeconds`, so a truck driving past, or a weld that stops, never clicks.
    void loop(std::span<const Voice> voices) noexcept;
    /// Whether `take` still has anything to give: a sound waiting, or a loop not yet faded out.
    [[nodiscard]] bool sounding() const noexcept;

    static constexpr float kLoopRampSeconds = 0.03F;

private:
    void add_loop(std::span<float> stereo);

    std::vector<float> pending_;
    SoundKind loop_kind_{};
    std::size_t loop_at_{0};             ///< the next frame of the loop's own sound
    std::array<float, 2> loop_level_{};  ///< left and right, as they are
    std::array<float, 2> loop_target_{}; ///< and as they are going to be
};

/// The frames needed to hear every voice to its end: the longest of them, 0 for none.
[[nodiscard]] std::size_t frames_to_play(std::span<const Voice> voices,
                                         int sample_rate = kSampleRate) noexcept;

} // namespace protekt::audio
