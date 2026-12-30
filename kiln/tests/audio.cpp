#include "topics.hpp"

#include "kiln/audio/audio.hpp"
#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/spsc_queue.hpp"
#include "kiln/core/log.hpp"
#include "kiln/render/test_support.hpp"

#include <SDL3/SDL_hints.h>

#include <algorithm>
#include <utility>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace kiln {
namespace {

using testing::Checker;

// A loop made from a tone that doesn't fit the clip a whole number of times (so the raw wrap jumps) and one click
// far above the rest: prepared, it has the target level, no sample beyond the limit, and a wrap no steeper than the
// tone itself.
void test_prepare_loop(Checker& c)
{
    log::info("Self test: audio, preparing a seamless loop");
    std::vector<float> samples(kAudioSampleRate); // 1 s
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 441.3 * static_cast<double>(i) /
                                                        kAudioSampleRate));
    }
    samples[1000] = 6.0f;
    const LoopPreparation prep{.rms = 0.08f, .peak_limit = 5.0f, .seam_seconds = 0.2f};
    const Sound loop = prepare_loop(Sound::from_samples(std::move(samples)), prep);
    const std::span<const float> s = loop.samples();

    const auto expected_length = static_cast<std::size_t>(kAudioSampleRate - prep.seam_seconds * kAudioSampleRate);
    c.check(s.size() == expected_length, std::format("the seam is cut off ({} samples, {} expected)", s.size(),
                                                     expected_length));
    if (s.size() < 2) {
        return;
    }
    double sum_squares = 0.0;
    float peak = 0.0f;
    float steepest = 0.0f; // the largest step between neighbouring samples inside the loop
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto value = static_cast<double>(s[i]);
        sum_squares += value * value;
        peak = std::max(peak, std::abs(s[i]));
        if (i > 0 && i != 1000 && i != 1001) { // the clipped click is allowed its own step
            steepest = std::max(steepest, std::abs(s[i] - s[i - 1]));
        }
    }
    const double rms = std::sqrt(sum_squares / static_cast<double>(s.size()));
    const auto wanted = static_cast<double>(prep.rms);
    c.check(std::abs(rms - wanted) < 0.1 * wanted, std::format("level {:.4f} RMS, {:.4f} wanted", rms, wanted));
    c.check(peak <= prep.peak_limit * prep.rms, std::format("the click is soft-clipped (peak {:.3f}, limit {:.3f})",
                                                            peak, prep.peak_limit * prep.rms));
    const float wrap = std::abs(s.front() - s.back());
    c.check(wrap <= 1.5f * steepest,
            std::format("the wrap is continuous (step {:.4f}, steepest inside {:.4f})", wrap, steepest));
}

// Damping a constant clip leaves its start and decays it by e every time constant.
void test_damp(Checker& c)
{
    log::info("Self test: audio, damping a one-shot");
    const Sound damped = damp(Sound::from_samples(std::vector<float>(kAudioSampleRate / 2, 0.5f)), 0.1f);
    const std::span<const float> s = damped.samples();
    const float at_tau = s[kAudioSampleRate / 10] / 0.5f;
    const float at_3tau = s[(3 * kAudioSampleRate) / 10] / 0.5f;
    c.check(s.size() == kAudioSampleRate / 2 && s.front() == 0.5f && std::abs(at_tau - std::exp(-1.0f)) < 1e-4f &&
                std::abs(at_3tau - std::exp(-3.0f)) < 1e-4f,
            std::format("damping keeps the attack and decays by e per time constant ({:.4f}, {:.4f})", at_tau,
                        at_3tau));
}

// A voice's gain glides to its target (no jump on a change), fades out when set to 0, and mixing doesn't allocate.
void test_voice_gain(Checker& c)
{
    log::info("Self test: audio, a looping voice's gain");
    LoopVoice voice{Sound::from_samples(std::vector<float>(4800, 1.0f))};
    std::vector<float> out(kAudioSampleRate / 10); // 0.1 s, longer than the loop: it wraps
    // What a one-pole glide leaves of a step after 0.1 s (under 0.001 % for 8 ms), plus float rounding.
    const auto residual = static_cast<float>(std::exp(-0.1 / static_cast<double>(LoopVoice::kGainSmoothingSeconds))) +
                          1e-4f;

    voice.set_gain(1.0f);
    const std::uint64_t allocations = heap_allocation_count();
    voice.mix(out);
    c.check(heap_allocation_count() == allocations, "mixing makes no heap allocations");
    c.check(out.front() < 0.01f, std::format("the gain glides up from 0 (first sample {:.4f})", out.front()));
    c.check(std::abs(out.back() - 1.0f) < residual, std::format("and reaches its target (last {:.4f})", out.back()));

    voice.set_gain(0.0f);
    std::ranges::fill(out, 0.0f);
    voice.mix(out);
    c.check(out.front() > 0.99f, std::format("setting 0 doesn't cut off (first sample {:.4f})", out.front()));
    c.check(out.back() < residual, std::format("it fades out within 0.1 s (last {:.5f})", out.back()));
}

// The playback rate: on a ramp (each sample one step above the last), rate 2 reads two steps per output sample and
// 0.5 half a step (interpolated), once the rate has glided there.
void test_voice_rate(Checker& c)
{
    log::info("Self test: audio, a looping voice's playback rate");
    std::vector<float> ramp(static_cast<std::size_t>(kAudioSampleRate) * 2);
    for (std::size_t i = 0; i < ramp.size(); ++i) {
        ramp[i] = static_cast<float>(i) * 1e-5f;
    }
    for (const float rate : {2.0f, 0.5f}) {
        LoopVoice voice{Sound::from_samples(ramp)};
        voice.set_gain(1.0f);
        voice.set_rate(rate);
        std::vector<float> out(kAudioSampleRate / 5); // 0.2 s to settle: the glides are 8 ms
        voice.mix(out);
        std::ranges::fill(out, 0.0f);
        voice.mix(std::span{out}.first(100));
        const float step = (out[99] - out[0]) / 99.0f;
        c.check(std::abs(step - rate * 1e-5f) < 0.01f * rate * 1e-5f,
                std::format("rate {} reads {:.3f} samples per output sample", rate, step / 1e-5f));
    }
}

// The cutoff: a tone well above it all but goes, one well below stays, and without one both do.
void test_voice_cutoff(Checker& c)
{
    log::info("Self test: audio, a looping voice's cutoff");
    const auto level = [](float tone, std::optional<float> cutoff) {
        std::vector<float> wave(static_cast<std::size_t>(kAudioSampleRate)); // whole periods: it loops cleanly
        for (std::size_t i = 0; i < wave.size(); ++i) {
            wave[i] = static_cast<float>(std::sin(2.0 * std::numbers::pi * static_cast<double>(tone) * static_cast<double>(i) /
                                                  static_cast<double>(kAudioSampleRate)));
        }
        LoopVoice voice{Sound::from_samples(std::move(wave))};
        voice.set_gain(1.0f);
        if (cutoff) {
            voice.set_cutoff(*cutoff);
        }
        std::vector<float> out(kAudioSampleRate / 5);
        voice.mix(out); // settles
        std::ranges::fill(out, 0.0f);
        voice.mix(out);
        return std::ranges::max(out);
    };
    const float high = level(6000.0f, 1000.0f);
    const float low = level(100.0f, 1000.0f);
    const float plain = level(6000.0f, std::nullopt);
    c.check(high < 0.05f && low > 0.97f && std::abs(plain - 1.0f) < 0.01f,
            std::format("a cutoff at 1 kHz leaves {:.3f} of 6 kHz and {:.3f} of 100 Hz; none leaves {:.3f}", high, low, plain));
}

// The trigger queue: values come out in order, a full queue refuses more (and takes them again once drained).
void test_spsc_queue(Checker& c)
{
    log::info("Self test: audio, the trigger queue");
    SpscQueue<int, 4> queue;
    bool pushed = true;
    for (int i = 0; i < 4; ++i) {
        pushed = pushed && queue.push(i);
    }
    c.check(pushed && !queue.push(4), "four fit in a queue of four, a fifth is refused");
    bool ordered = true;
    for (int i = 0; i < 4; ++i) {
        ordered = ordered && queue.pop() == i;
    }
    c.check(ordered && !queue.pop(), "they come out in order, then it is empty");
    for (int round = 0; round < 10; ++round) { // the counters run past the capacity many times
        pushed = pushed && queue.push(round);
        ordered = ordered && queue.pop() == round;
    }
    c.check(pushed && ordered, "it keeps working as its counters wrap round the slots");
}

// One-shots: a sound plays once at its gain and goes silent; a fifth start fades out the oldest (no click: its
// level falls over a few milliseconds), and the new one plays.
void test_one_shots(Checker& c)
{
    log::info("Self test: audio, one-shot sounds");
    const Sound knock = Sound::from_samples(std::vector<float>(480, 1.0f)); // 10 ms at 1.0
    OneShotPlayer player;
    player.start(knock, 0.5f);
    std::vector<float> out(960);
    const std::uint64_t allocations = heap_allocation_count();
    player.mix(out);
    c.check(heap_allocation_count() == allocations, "mixing one-shots makes no heap allocations");
    c.check(out[0] == 0.5f && out[479] == 0.5f && out[480] == 0.0f && player.playing() == 0,
            "a sound plays once at its gain, then the voice is free");

    const Sound hum = Sound::from_samples(std::vector<float>(kAudioSampleRate, 0.25f)); // 1 s
    for (std::size_t i = 0; i < OneShotPlayer::kMaxPlaying; ++i) {
        player.start(hum, 1.0f);
        std::vector<float> step(10);
        player.mix(step); // each starts a little after the last
    }
    player.start(hum, 4.0f); // all busy: the oldest fades out
    std::vector<float> mixed(480);
    player.mix(mixed);
    constexpr auto kHums = static_cast<float>(OneShotPlayer::kMaxPlaying);
    const float expected_start = (kHums * 0.25f) + 1.0f; // the hums (one fading from 1) plus the new, at 4 × 0.25
    const float settled = ((kHums - 1.0f) * 0.25f) + 1.0f; // the oldest hum gone after 5 ms
    c.check(std::abs(mixed[0] - expected_start) < 0.01f && std::abs(mixed[479] - settled) < 1e-6f &&
                player.playing() == OneShotPlayer::kMaxPlaying,
            std::format("one sound too many fades out the oldest over 5 ms ({:.3f} → {:.3f}) and plays", mixed[0],
                        mixed[479]));
    bool smooth = true;
    for (std::size_t i = 1; i < mixed.size(); ++i) {
        smooth = smooth && std::abs(mixed[i] - mixed[i - 1]) < 0.01f;
    }
    c.check(smooth, "the stolen sound fades without a step");
}

// A one-shot's playback rate: a ramp played at rate 2 lasts half as long and reads every other sample; at 0.5 it
// lasts twice as long and reads halfway between samples.
void test_one_shot_rate(Checker& c)
{
    log::info("Self test: audio, one-shot playback rate");
    std::vector<float> ramp(480);
    for (std::size_t i = 0; i < ramp.size(); ++i) {
        ramp[i] = static_cast<float>(i) / 480.0f;
    }
    const Sound sound = Sound::from_samples(std::move(ramp));
    const auto played = [&](float rate) {
        OneShotPlayer player;
        player.start(sound, 1.0f, rate);
        std::vector<float> out(1200, 0.0f);
        player.mix(out);
        const auto length = static_cast<std::size_t>(std::ranges::find_if(out.begin() + 1, out.end(), [](float s) {
                                                         return s == 0.0f;
                                                     }) -
                                                     out.begin());
        return std::pair{out, length};
    };
    const auto [fast, fast_length] = played(2.0f);
    const auto [slow, slow_length] = played(0.5f);
    c.check(fast_length == 240 && std::abs(fast[1] - (2.0f / 480.0f)) < 1e-6f && slow_length == 960 &&
                std::abs(slow[1] - (0.5f / 480.0f)) < 1e-6f,
            std::format("rate 2 plays half as long ({} samples), 0.5 twice as long ({}), interpolated", fast_length,
                        slow_length));
}

// With an audio backend that doesn't exist, opening fails with a message (the game then runs silent); with SDL's
// dummy backend (no sound card needed), the callback mixes.
void test_device(Checker& c)
{
    log::info("Self test: audio, opening the device");
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "kiln-no-such-driver", SDL_HINT_OVERRIDE);
    {
        const auto missing = AudioDevice::open();
        c.check(!missing.has_value(), std::format("a missing audio backend fails cleanly ({})",
                                                  missing ? "it opened" : missing.error()));
    }
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    {
        auto device = AudioDevice::open();
        if (c.expect(device, "the dummy audio device opens")) {
            LoopVoice& voice = device->add_loop(Sound::from_samples(std::vector<float>(480, 0.25f)));
            const SoundId knock = device->add_sound(Sound::from_samples(std::vector<float>(480, 0.5f)));
            voice.set_gain(1.0f);
            c.expect(device->start(), "playback starts");
            c.check(device->play(knock, 1.0f), "a sound is queued to play");
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
            while (device->samples_mixed() < kAudioSampleRate / 20 && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
            }
            c.check(device->samples_mixed() >= kAudioSampleRate / 20,
                    std::format("the callback mixes ({} samples on '{}')", device->samples_mixed(), device->driver()));
        }
    }
    SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
}

} // namespace

bool run_audio_self_test()
{
    Checker checker;
    test_prepare_loop(checker);
    test_damp(checker);
    test_voice_gain(checker);
    test_voice_rate(checker);
    test_voice_cutoff(checker);
    test_spsc_queue(checker);
    test_one_shots(checker);
    test_one_shot_rate(checker);
    test_device(checker);
    if (checker.failures() == 0) {
        log::info("Audio self test: all checks passed");
        return true;
    }
    log::error("Audio self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace kiln
