#include "kiln/audio/audio.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/core/spsc_queue.hpp"
#include "kiln/platform/platform.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <numbers>
#include <optional>
#include <utility>

namespace kiln {
namespace {

// Samples mixed per pass of the callback's loop (SDL may ask for more; it loops). 21 ms at 48 kHz.
constexpr std::size_t kMixChunk = 1024;

constexpr SDL_AudioSpec kMixSpec{.format = SDL_AUDIO_F32, .channels = 1, .freq = kAudioSampleRate};

} // namespace

std::expected<Sound, std::string> Sound::load_wav(const std::filesystem::path& path)
{
    SDL_AudioSpec spec{};
    Uint8* wav = nullptr;
    Uint32 wav_bytes = 0;
    if (!SDL_LoadWAV(to_utf8(path).c_str(), &spec, &wav, &wav_bytes)) {
        return std::unexpected(std::format("Loading '{}' failed: {}", path.string(), SDL_GetError()));
    }
    const std::unique_ptr<Uint8, decltype(&SDL_free)> wav_owner{wav, &SDL_free};

    Uint8* converted = nullptr;
    int converted_bytes = 0;
    if (!SDL_ConvertAudioSamples(&spec, wav, static_cast<int>(wav_bytes), &kMixSpec, &converted, &converted_bytes)) {
        return std::unexpected(std::format("Converting '{}' failed: {}", path.string(), SDL_GetError()));
    }
    const std::unique_ptr<Uint8, decltype(&SDL_free)> converted_owner{converted, &SDL_free};

    std::vector<float> samples(static_cast<std::size_t>(converted_bytes) / sizeof(float));
    std::memcpy(samples.data(), converted, samples.size() * sizeof(float));
    if (samples.empty()) {
        return std::unexpected(std::format("'{}' has no samples", path.string()));
    }
    return from_samples(std::move(samples));
}

Sound Sound::from_samples(std::vector<float> samples) noexcept
{
    Sound sound;
    sound.samples_ = std::move(samples);
    return sound;
}

Sound prepare_loop(const Sound& clip, const LoopPreparation& prep)
{
    std::vector<float> samples(clip.samples().begin(), clip.samples().end());
    if (samples.empty()) {
        return Sound::from_samples(std::move(samples));
    }
    double sum_squares = 0.0;
    for (const float s : samples) {
        const auto value = static_cast<double>(s);
        sum_squares += value * value;
    }
    const double rms = std::sqrt(sum_squares / static_cast<double>(samples.size()));
    const auto target_rms = static_cast<double>(prep.rms);
    const double scale = rms > 0.0 ? target_rms / rms : 1.0;
    // tanh is linear for small values, so only samples near and beyond the limit change.
    const double limit = static_cast<double>(prep.peak_limit) * target_rms;
    for (float& s : samples) {
        s = static_cast<float>(limit * std::tanh(static_cast<double>(s) * scale / limit));
    }

    const auto seam = static_cast<std::size_t>(prep.seam_seconds * kAudioSampleRate);
    if (seam == 0 || samples.size() < 2 * seam) {
        return Sound::from_samples(std::move(samples));
    }
    const std::size_t length = samples.size() - seam;
    for (std::size_t i = 0; i < seam; ++i) {
        const double u = (static_cast<double>(i) + 0.5) / static_cast<double>(seam);
        const double head = std::sin(0.5 * std::numbers::pi * u);
        const double tail = std::cos(0.5 * std::numbers::pi * u);
        samples[i] = static_cast<float>(head * static_cast<double>(samples[i]) +
                                        tail * static_cast<double>(samples[length + i]));
    }
    samples.resize(length);
    return Sound::from_samples(std::move(samples));
}

Sound damp(const Sound& clip, float time_constant)
{
    KILN_ASSERT(time_constant > 0.0f, "a damping time constant is positive");
    std::vector<float> samples(clip.samples().begin(), clip.samples().end());
    const double step = std::exp(-1.0 / (static_cast<double>(time_constant) * kAudioSampleRate));
    double gain = 1.0;
    for (float& sample : samples) {
        sample = static_cast<float>(static_cast<double>(sample) * gain);
        gain *= step;
    }
    return Sound::from_samples(std::move(samples));
}

LoopVoice::LoopVoice(Sound loop) noexcept
    : loop_{std::move(loop)},
      smoothing_{static_cast<float>(
          1.0 - std::exp(-1.0 / (static_cast<double>(kGainSmoothingSeconds) * kAudioSampleRate)))}
{
}

void LoopVoice::set_cutoff(float hz) noexcept
{
    const float open = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::max(hz, 0.0f) / static_cast<float>(kAudioSampleRate));
    target_open_.store(open, std::memory_order_relaxed);
}

void LoopVoice::mix(std::span<float> out) noexcept
{
    const std::span<const float> loop = loop_.samples();
    if (loop.empty()) {
        return;
    }
    const float target_gain = target_gain_.load(std::memory_order_relaxed);
    const float target_rate = std::max(target_rate_.load(std::memory_order_relaxed), 0.0f);
    const float target_open = target_open_.load(std::memory_order_relaxed);
    const auto length = static_cast<double>(loop.size());
    for (float& sample : out) {
        gain_ += (target_gain - gain_) * smoothing_;
        rate_ += (target_rate - rate_) * smoothing_;
        open_ += (target_open - open_) * smoothing_;
        const auto index = static_cast<std::size_t>(position_);
        const auto next = index + 1 == loop.size() ? 0 : index + 1;
        const auto t = static_cast<float>(position_ - static_cast<double>(index));
        float value = loop[index] + ((loop[next] - loop[index]) * t);
        for (float& pole : poles_) {
            pole += (value - pole) * open_;
            value = pole;
        }
        sample += value * gain_;
        position_ += static_cast<double>(rate_);
        while (position_ >= length) {
            position_ -= length;
        }
    }
}

void OneShotPlayer::start(const Sound& sound, float gain, float rate) noexcept
{
    if (sound.samples().empty()) {
        return;
    }
    if (playing() >= kMaxPlaying) {
        Voice* oldest = nullptr;
        for (Voice& v : voices_) {
            if (v.sound != nullptr && v.fade_step == 0.0f && (oldest == nullptr || v.order < oldest->order)) {
                oldest = &v;
            }
        }
        if (oldest != nullptr) {
            oldest->fade_step = 1.0f / (kStealFadeSeconds * kAudioSampleRate);
        }
    }
    for (Voice& v : voices_) {
        if (v.sound == nullptr) {
            v = Voice{.sound = &sound,
                      .position = 0.0,
                      .rate = std::clamp(rate, kMinRate, kMaxRate),
                      .gain = gain,
                      .fade = 1.0f,
                      .fade_step = 0.0f,
                      .order = starts_++};
            return;
        }
    }
    // Every voice busy, the spares still fading: drop it (needs many starts within a few milliseconds).
}

void OneShotPlayer::mix(std::span<float> out) noexcept
{
    for (Voice& v : voices_) {
        if (v.sound == nullptr) {
            continue;
        }
        const std::span<const float> samples = v.sound->samples();
        const auto length = static_cast<double>(samples.size());
        for (float& sample : out) {
            // Linear interpolation; past the last sample the sound has ended, so the next one is silence.
            const auto index = static_cast<std::size_t>(v.position);
            const auto frac = static_cast<float>(v.position - static_cast<double>(index));
            const float next = index + 1 < samples.size() ? samples[index + 1] : 0.0f;
            sample += (samples[index] + ((next - samples[index]) * frac)) * v.gain * v.fade;
            v.fade -= v.fade_step;
            v.position += static_cast<double>(v.rate);
            if (v.position >= length || v.fade <= 0.0f) {
                v.sound = nullptr;
                break;
            }
        }
    }
}

std::size_t OneShotPlayer::playing() const noexcept
{
    return static_cast<std::size_t>(std::ranges::count_if(
        voices_, [](const Voice& v) { return v.sound != nullptr && v.fade_step == 0.0f; }));
}

namespace {

struct PlayTrigger {
    std::uint32_t sound = 0;
    float gain = 0.0f;
    float rate = 1.0f;
};

} // namespace

struct AudioDevice::State {
    SDL_AudioStream* stream = nullptr;
    std::vector<std::unique_ptr<LoopVoice>> voices;
    struct OneShot {
        Sound sound;
        SoundGroup group = SoundGroup::Main;
    };
    std::vector<OneShot> sounds; // fixed after start(): one-shots point into it
    std::array<OneShotPlayer, 2> one_shots; // per SoundGroup
    SpscQueue<PlayTrigger, AudioDevice::kMaxPendingPlays> triggers;
    std::vector<float> buffer = std::vector<float>(kMixChunk);
    std::atomic<std::uint64_t> samples_mixed{0};
    bool started = false;
};

namespace {

// SDL's audio thread asks for `additional_amount` more bytes: mix that much in chunks, into the preallocated buffer.
void SDLCALL feed_stream(void* userdata, SDL_AudioStream* stream, int additional_amount, int /*total_amount*/)
{
    auto& state = *static_cast<AudioDevice::State*>(userdata);
    while (const std::optional<PlayTrigger> trigger = state.triggers.pop()) {
        const AudioDevice::State::OneShot& shot = state.sounds[trigger->sound];
        state.one_shots[static_cast<std::size_t>(shot.group)].start(shot.sound, trigger->gain, trigger->rate);
    }
    auto remaining = static_cast<std::size_t>(std::max(additional_amount, 0)) / sizeof(float);
    while (remaining > 0) {
        const std::span<float> chunk{state.buffer.data(), std::min(remaining, state.buffer.size())};
        std::ranges::fill(chunk, 0.0f);
        for (const auto& voice : state.voices) {
            voice->mix(chunk);
        }
        for (OneShotPlayer& player : state.one_shots) {
            player.mix(chunk);
        }
        for (float& s : chunk) {
            s = std::clamp(s, -1.0f, 1.0f);
        }
        if (!SDL_PutAudioStreamData(stream, chunk.data(), static_cast<int>(chunk.size_bytes()))) {
            return; // nothing to report from the audio thread; the device plays silence
        }
        remaining -= chunk.size();
        state.samples_mixed.fetch_add(chunk.size(), std::memory_order_relaxed);
    }
}

} // namespace

std::expected<AudioDevice, std::string> AudioDevice::open()
{
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return std::unexpected(std::format("SDL audio init failed: {}", SDL_GetError()));
    }
    auto state = std::make_unique<State>();
    state->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &kMixSpec, &feed_stream, state.get());
    if (state->stream == nullptr) {
        std::string error = std::format("Opening the audio device failed: {}", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return std::unexpected(std::move(error));
    }
    return AudioDevice{std::move(state)};
}

AudioDevice::AudioDevice(std::unique_ptr<State> state) noexcept : state_{std::move(state)} {}

AudioDevice::AudioDevice(AudioDevice&& other) noexcept = default;

AudioDevice& AudioDevice::operator=(AudioDevice&& other) noexcept
{
    if (this != &other) {
        close();
        state_ = std::move(other.state_);
    }
    return *this;
}

AudioDevice::~AudioDevice()
{
    close();
}

void AudioDevice::close() noexcept
{
    if (!state_) {
        return;
    }
    // Destroying the stream closes the device it opened; the callback doesn't run afterwards.
    SDL_DestroyAudioStream(state_->stream);
    state_.reset();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

LoopVoice& AudioDevice::add_loop(Sound loop)
{
    KILN_ASSERT(state_ && !state_->started, "voices are added before start()");
    return *state_->voices.emplace_back(std::make_unique<LoopVoice>(std::move(loop)));
}

SoundId AudioDevice::add_sound(Sound sound, SoundGroup group)
{
    KILN_ASSERT(state_ && !state_->started, "sounds are added before start()");
    state_->sounds.push_back({.sound = std::move(sound), .group = group});
    return SoundId{static_cast<std::uint32_t>(state_->sounds.size() - 1)};
}

bool AudioDevice::play(SoundId sound, float gain, float rate) noexcept
{
    KILN_ASSERT(state_ && sound.index < state_->sounds.size(), "play() of a sound this device doesn't have");
    return state_->triggers.push(PlayTrigger{.sound = sound.index, .gain = gain, .rate = rate});
}

std::expected<void, std::string> AudioDevice::start()
{
    KILN_ASSERT(state_, "start() on a moved-from AudioDevice");
    if (!SDL_ResumeAudioStreamDevice(state_->stream)) {
        return std::unexpected(std::format("Starting audio playback failed: {}", SDL_GetError()));
    }
    state_->started = true;
    return {};
}

std::string_view AudioDevice::driver() const noexcept
{
    const char* driver = SDL_GetCurrentAudioDriver();
    return driver != nullptr ? driver : "none";
}

std::uint64_t AudioDevice::samples_mixed() const noexcept
{
    return state_ ? state_->samples_mixed.load(std::memory_order_relaxed) : 0;
}

} // namespace kiln
