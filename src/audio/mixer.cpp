#include "protekt/audio/mixer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace protekt::audio {

namespace {

float clamp_gain(float gain) noexcept {
    // `!(gain > 0)` is also true for NaN, which becomes silence rather than poisoning the buffer.
    return !(gain > 0.0F) ? 0.0F : std::min(gain, 1.0F);
}

float clamp_pan(float pan) noexcept { return !(pan > -1.0F) ? -1.0F : std::min(pan, 1.0F); }

/// Every kind, made once. A function-local static: built on first use, safely, and never again.
const std::array<std::vector<float>, kSoundKindCount>& sound_table() {
    static const std::array<std::vector<float>, kSoundKindCount> table = [] {
        std::array<std::vector<float>, kSoundKindCount> made;
        for (std::size_t kind = 0; kind < made.size(); ++kind) {
            made.at(kind) = synthesise(static_cast<SoundKind>(kind), kSampleRate);
        }
        return made;
    }();
    return table;
}

/// Above this a sum is rounded off rather than cut; below it the sample is passed untouched.
constexpr float kKnee = 0.8F;

float soften(float x) noexcept {
    const float magnitude = x < 0.0F ? -x : x;
    if (!(magnitude > kKnee)) {
        return x;
    }
    const float over = (magnitude - kKnee) / (1.0F - kKnee);
    const float rounded = kKnee + ((1.0F - kKnee) * (over / (1.0F + over)));
    return x < 0.0F ? -rounded : rounded;
}

} // namespace

void prepare_sounds() { (void)sound_table(); }

void Timeline::add(std::span<const float> stereo) {
    if (pending_.size() < stereo.size()) {
        pending_.resize(stereo.size(), 0.0F);
    }
    for (std::size_t i = 0; i < stereo.size(); ++i) {
        pending_[i] += stereo[i];
    }
}

std::vector<float> Timeline::take(std::size_t frames) {
    const std::size_t n = std::min(frames * 2, pending_.size());
    std::vector<float> out(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(n));
    pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(n));
    for (float& s : out) {
        s = soften(s);
    }
    return out;
}

std::size_t frames_to_play(std::span<const Voice> voices, int sample_rate) noexcept {
    std::size_t longest = 0;
    for (const Voice& voice : voices) {
        longest = std::max(longest, duration_frames(voice.kind, sample_rate));
    }
    return longest;
}

std::vector<float> mix(std::span<const Voice> voices, std::size_t frames,
                       int sample_rate) noexcept {
    std::vector<float> out(frames * 2, 0.0F);
    // At the default rate every kind is read from the table made once; at any other rate each kind
    // is made once per call however many voices ask for it.
    std::vector<std::vector<float>> cache(sample_rate == kSampleRate ? 0U : kSoundKindCount);
    for (const Voice& voice : voices) {
        const auto slot = static_cast<std::size_t>(voice.kind);
        if (slot >= kSoundKindCount) {
            continue;
        }
        if (sample_rate != kSampleRate && cache[slot].empty()) {
            cache[slot] = synthesise(voice.kind, sample_rate);
        }
        // A quarter turn swept by the pan: 0 turns is hard left (all cosine), 0.25 hard right.
        const float swept = (clamp_pan(voice.pan) + 1.0F) * 0.125F;
        const float gain = clamp_gain(voice.gain);
        const float left = gain * sine_turns(0.25F - swept);
        const float right = gain * sine_turns(swept);
        const std::vector<float>& samples
            = sample_rate == kSampleRate ? sound_table().at(slot) : cache.at(slot);
        const std::size_t n = std::min(samples.size(), frames);
        for (std::size_t i = 0; i < n; ++i) {
            out[2 * i] += samples[i] * left;
            out[(2 * i) + 1] += samples[i] * right;
        }
    }
    float peak = 0.0F;
    for (const float s : out) {
        peak = std::max(peak, std::fabs(s));
    }
    if (peak > 1.0F) {
        for (float& s : out) {
            s /= peak; // division, not multiplication by 1/peak: the peak sample lands on exactly 1
        }
    }
    return out;
}

} // namespace protekt::audio
