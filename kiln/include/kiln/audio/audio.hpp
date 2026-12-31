#pragma once

// Audio output: mono clips, looping voices and the device that mixes them.
//
// The game thread only sets each voice's gain (an atomic); the audio thread (SDL's callback) mixes every voice into a
// preallocated buffer. Nothing on the audio thread locks or allocates. Voices are added before start() and live as
// long as the device, so the callback never sees the voice list change.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kiln {

// Every clip and the mix run at this rate; SDL converts to the device's format.
inline constexpr int kAudioSampleRate = 48000;

// A mono clip of float samples at kAudioSampleRate.
class Sound {
public:
    // Loads a WAV file of any format SDL reads and converts it (mono, kAudioSampleRate, float).
    [[nodiscard]] static std::expected<Sound, std::string> load_wav(const std::filesystem::path& path);
    [[nodiscard]] static Sound from_samples(std::vector<float> samples) noexcept;

    [[nodiscard]] std::span<const float> samples() const noexcept { return samples_; }

private:
    std::vector<float> samples_;
};

struct LoopPreparation {
    float rms = 0.08f;          // the loop's level: its RMS after preparation
    float peak_limit = 5.0f;    // samples beyond this many times the RMS are soft-clipped (stray clicks)
    float seam_seconds = 0.2f;  // the end blended into the start
};

// `clip` made into a seamless loop: normalised to `prep.rms`, outliers soft-clipped, and its last `prep.seam_seconds`
// crossfaded (equal power: the texture is uncorrelated noise) into its start and dropped, so the wrap is continuous.
// A clip shorter than twice the seam is only normalised and clipped.
[[nodiscard]] Sound prepare_loop(const Sound& clip, const LoopPreparation& prep);

// `clip` damped: multiplied by exp(-t / time_constant), so a ringing one-shot (a struck bar) dies away sooner while
// its attack, at t ≈ 0, keeps its level. `time_constant` is in seconds, > 0.
[[nodiscard]] Sound damp(const Sound& clip, float time_constant);

// A sound played as an endless loop at a gain and playback rate set from any thread (rate 2 plays it twice as fast,
// an octave up; linear interpolation between samples), and muffled above a cutoff. The mix smooths them per sample (one pole,
// kGainSmoothingSeconds), so the game's 240 Hz updates don't zipper and a jump to 0 fades out.
class LoopVoice {
public:
    static constexpr float kGainSmoothingSeconds = 0.008f;

    explicit LoopVoice(Sound loop) noexcept;

    void set_gain(float gain) noexcept { target_gain_.store(gain, std::memory_order_relaxed); }
    void set_rate(float rate) noexcept { target_rate_.store(rate, std::memory_order_relaxed); }
    // Muffles what lies above `hz` (12 dB less per octave), so a sound can brighten without changing its pitch; infinity, as
    // it starts: nothing.
    void set_cutoff(float hz) noexcept;

    // Adds the voice's next `out.size()` samples to `out`. Audio thread only (or a test with no device).
    void mix(std::span<float> out) noexcept;

private:
    Sound loop_;
    double position_ = 0.0; // in samples, fractional
    float gain_ = 0.0f;
    float rate_ = 1.0f;
    float smoothing_ = 0.0f; // per-sample step towards the targets
    float open_ = 1.0f;      // of the low pass: the share of a change each of its two poles follows in a sample
    std::array<float, 2> poles_{};
    std::atomic<float> target_gain_{0.0f};
    std::atomic<float> target_rate_{1.0f};
    std::atomic<float> target_open_{1.0f};
    static_assert(std::atomic<float>::is_always_lock_free);
};

// Sounds played once each (impacts): up to kMaxPlaying at a time, each at its own gain and playback rate (rate 2 plays
// it twice as fast, an octave up and half as long; linear interpolation between samples, clamped to
// kMinRate..kMaxRate). Starting one more when all play fades out the oldest in kStealFadeSeconds (a cut would click);
// a start with no free voice at all is dropped. Audio thread only (or a test with no device): the device starts them
// from its trigger queue.
class OneShotPlayer {
public:
    static constexpr std::size_t kMaxPlaying = 16;
    static constexpr float kStealFadeSeconds = 0.005f;
    static constexpr float kMinRate = 0.25f;
    static constexpr float kMaxRate = 4.0f;

    // `sound` must outlive its playing (the device keeps its sounds for its whole life).
    void start(const Sound& sound, float gain, float rate = 1.0f) noexcept;
    // Adds the playing sounds' next `out.size()` samples to `out`.
    void mix(std::span<float> out) noexcept;
    // Sounds playing and not fading out.
    [[nodiscard]] std::size_t playing() const noexcept;

private:
    struct Voice {
        const Sound* sound = nullptr; // none: the voice is free
        double position = 0.0; // in samples, fractional
        float rate = 1.0f;     // samples advanced per output sample
        float gain = 0.0f;
        float fade = 1.0f;      // stealing fades this to 0
        float fade_step = 0.0f; // per sample; 0 while not fading
        std::uint64_t order = 0; // when it started: the smallest is the oldest
    };
    // Two spare voices hold sounds still fading out after being stolen.
    std::array<Voice, kMaxPlaying + 2> voices_{};
    std::uint64_t starts_ = 0;
};

// Which one-shots a sound may push out when too many play at once: each group has a OneShotPlayer of its own, so sounds that
// often repeat (Ambient) never cut off those that must be heard (Main).
enum class SoundGroup : std::uint8_t { Main, Ambient };

// A sound registered with an AudioDevice for play().
struct SoundId {
    std::uint32_t index = 0;
};

// The audio output: an SDL3 audio stream on the default playback device, mixing its voices in SDL's callback.
// Opens paused; add voices, then start(). Owns SDL's audio subsystem (initialised here, apart from video, so a machine
// without audio still runs the game: open() fails and the caller carries on silent).
class AudioDevice {
public:
    [[nodiscard]] static std::expected<AudioDevice, std::string> open();

    AudioDevice(AudioDevice&& other) noexcept;
    AudioDevice& operator=(AudioDevice&& other) noexcept;
    AudioDevice(const AudioDevice&) = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;
    ~AudioDevice();

    // A new looping voice, silent until its gain is set. Only before start().
    LoopVoice& add_loop(Sound loop);
    // A sound to play() once at a time (any number of times). Only before start().
    [[nodiscard]] SoundId add_sound(Sound sound, SoundGroup group = SoundGroup::Main);
    // Plays `sound` once at `gain` and playback `rate` (OneShotPlayer), from the next mixed chunk on (≤ 21 ms). From
    // one thread only (the game's): the trigger goes through a lock-free single-producer queue. False when
    // kMaxPendingPlays are already waiting.
    bool play(SoundId sound, float gain, float rate = 1.0f) noexcept;
    static constexpr std::size_t kMaxPendingPlays = 16;
    // Starts playback; the voices are fixed from here on.
    [[nodiscard]] std::expected<void, std::string> start();

    // Name of the active audio backend, e.g. "pipewire" or "wasapi".
    [[nodiscard]] std::string_view driver() const noexcept;
    // Samples mixed so far (any thread): shows the callback runs.
    [[nodiscard]] std::uint64_t samples_mixed() const noexcept;

    struct State; // the callback's view: stream, voices, mix buffer (heap-pinned, so the device can move)

private:
    explicit AudioDevice(std::unique_ptr<State> state) noexcept;
    void close() noexcept;
    std::unique_ptr<State> state_;
};

} // namespace kiln
