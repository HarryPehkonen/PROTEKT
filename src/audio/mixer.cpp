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

/// How loud a voice is in each ear: equal power, a quarter turn swept by the pan. 0 turns is hard
/// left (all cosine), 0.25 hard right.
std::array<float, 2> ears_of(const Voice& voice) noexcept {
    const float swept = (clamp_pan(voice.pan) + 1.0F) * 0.125F;
    const float gain = clamp_gain(voice.gain);
    return {gain * sine_turns(0.25F - swept), gain * sine_turns(swept)};
}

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
    const bool looping = std::max(loop_level_[0], loop_level_[1]) > 0.0F
                         || std::max(loop_target_[0], loop_target_[1]) > 0.0F;
    const std::size_t n = std::min(frames * 2, pending_.size());
    std::vector<float> out(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(n));
    if (looping) {
        out.resize(frames * 2, 0.0F);
        add_loop(out);
    }
    pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(n));
    for (float& s : out) {
        s = soften(s);
    }
    return out;
}

void Timeline::loop(std::span<const Voice> voices) noexcept {
    loop_target_ = {};
    for (const Voice& voice : voices) {
        const std::array<float, 2> ears = ears_of(voice);
        loop_target_[0] = std::min(loop_target_[0] + ears[0], 1.0F);
        loop_target_[1] = std::min(loop_target_[1] + ears[1], 1.0F);
        loop_kind_ = voice.kind;
    }
}

bool Timeline::sounding() const noexcept {
    return !pending_.empty() || std::max(loop_level_[0], loop_level_[1]) > 0.0F
           || std::max(loop_target_[0], loop_target_[1]) > 0.0F;
}

void Timeline::add_loop(std::span<float> stereo) {
    constexpr float kStep = 1.0F / (kLoopRampSeconds * static_cast<float>(kSampleRate));
    const std::vector<float>& sound = sound_table().at(static_cast<std::size_t>(loop_kind_));
    for (std::size_t i = 0; i + 1 < stereo.size(); i += 2) {
        for (std::size_t ear = 0; ear < 2; ++ear) {
            float& level = loop_level_.at(ear);
            level += std::clamp(loop_target_.at(ear) - level, -kStep, kStep);
            stereo[i + ear] += sound[loop_at_] * level;
        }
        loop_at_ = loop_at_ + 1 < sound.size() ? loop_at_ + 1 : 0;
    }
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
        const auto [left, right] = ears_of(voice);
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
