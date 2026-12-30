#pragma once

#include "CoreBase/Math.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace wce {

struct AudioClip {
    std::string id;
    int32_t sampleRate = 44100;
    std::vector<float> samplesMono; // Normalized [-1, 1]
};

struct ActiveVoice {
    const AudioClip* clip = nullptr;
    double cursor = 0.0;
    float gainL = 1.0f;
    float gainR = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
    float lowpassCoeff = 1.0f; // 1 = bypass, lower = more muffled
    float lpStateL = 0.0f;
    float lpStateR = 0.0f;
};

// Real-time multi-voice 44.1kHz stereo software mixer + procedural Warcraft SFX & .wav loader
// Outputs via WinMM waveOut on Windows; safely degrades to no-op in headless/CI environments.
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool initialize(bool openHardwareDevice = true);
    void shutdown();

    bool loadWavClip(std::string_view clipId, const std::filesystem::path& wavPath, std::string* outError = nullptr);
    // Decodes 16-bit PCM RIFF/WAVE bytes directly (used for .wmap-embedded imported audio).
    bool loadWavFromMemory(std::string_view clipId, std::span<const uint8_t> bytes, std::string* outError = nullptr);
    bool hasClip(std::string_view clipId) const;
    std::vector<std::string> listClipIds() const;

    // 2D UI / global sound effect
    void playSfx(std::string_view clipId, float volume = 0.8f, float pitch = 1.0f);
    // 3D positional sound with stereo panning & linear-squared distance attenuation.
    // occlusion: 0 = clear line of sight, 1 = heavily blocked (volume loss + one-pole low-pass).
    void playSfx3D(std::string_view clipId, Vec3 worldPos, Vec3 listenerPos, Vec3 listenerRight,
                   float maxDistance = 36.0f, float volume = 0.85f, float pitch = 1.0f,
                   float occlusion = 0.0f);

    void setBgmEnabled(bool enabled);
    bool isBgmEnabled() const noexcept { return bgmEnabled_.load(); }
    // Selects the looping BGM track. If a matching clip ("bgm.<id>" or "<id>") is loaded it loops;
    // otherwise the procedural ambient pad is used.
    void setBgmTrack(std::string_view trackId);
    std::string bgmTrack() const;
    // Looping region ambience (wind, water, town). Empty string stops it. Mixed under BGM.
    void setAmbientTrack(std::string_view trackId);
    std::string ambientTrack() const;
    void setAmbientVolume(float v) noexcept { ambientVolume_.store(v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)); }
    float ambientVolume() const noexcept { return ambientVolume_.load(); }
    // Spatial looping ambience emitters (up to 16 concurrent active loop emitters keyed by caller id).
    // Each call upserts the loop voice state; loop emitters with updatedAt older than 0.5s auto-expire.
    void setLoopingEmitter(std::string_view key, std::string_view clipId, float gainL, float gainR, float pitch = 1.0f);
    void removeLoopingEmitter(std::string_view key);
    void clearLoopingEmitters();
    // Compute stereo gains for a world-space emitter relative to listener & right vector (pure helper, unit-testable).
    static void ComputeSpatialGains(Vec3 emitterPos, Vec3 listenerPos, Vec3 listenerRight,
                                    float maxDistance, float volume, float& outGainL, float& outGainR);
    // Region reverb: 0 = off, 1 = cave, 2 = forest, 3 = hall. Cheap feedback-delay send on the master mix.
    void setReverbPreset(int preset) noexcept { reverbPreset_.store(preset < 0 ? 0 : (preset > 3 ? 3 : preset)); }
    int reverbPreset() const noexcept { return reverbPreset_.load(); }
    // Region-specific wet / decay multipliers. <=0 resets to the preset default (1.0).
    void setReverbTuning(float wetScale, float decayScale) noexcept {
        auto norm = [](float v, float maxV) { return v <= 0.0f ? 1.0f : (v > maxV ? maxV : v); };
        reverbWetScale_.store(norm(wetScale, 2.0f));
        reverbDecayScale_.store(norm(decayScale, 1.8f));
    }
    float reverbWetScale() const noexcept { return reverbWetScale_.load(); }
    float reverbDecayScale() const noexcept { return reverbDecayScale_.load(); }
    void setMuted(bool muted) noexcept { muted_.store(muted); }
    bool isMuted() const noexcept { return muted_.load(); }
    void setMasterVolume(float v) noexcept { masterVolume_.store(v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)); }
    float masterVolume() const noexcept { return masterVolume_.load(); }
    void setSfxVolume(float v) noexcept { sfxVolume_.store(v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)); }
    float sfxVolume() const noexcept { return sfxVolume_.load(); }
    void setBgmVolume(float v) noexcept { bgmVolume_.store(v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)); }
    float bgmVolume() const noexcept { return bgmVolume_.load(); }

    // Offline mix helper (also used by unit tests to verify 3D attenuation & synthesizer output!)
    void mixFrames(float* interleavedStereo, std::size_t frameCount);
    bool isHardwareActive() const noexcept { return hardwareOpen_.load(); }

private:
    void generateBuiltinClips();
    void refreshTrackClipPtrs();
    void audioThreadMain(std::stop_token st);

    static constexpr int32_t kSampleRate = 44100;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, AudioClip> clips_;
    std::vector<ActiveVoice> voices_;

    std::atomic<bool> initialized_{false};
    std::atomic<bool> hardwareOpen_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> bgmEnabled_{false};
    std::atomic<float> masterVolume_{0.65f};
    std::atomic<float> sfxVolume_{0.85f};
    std::atomic<float> bgmVolume_{0.35f};
    std::atomic<float> ambientVolume_{0.28f};
    std::atomic<int32_t> reverbPreset_{0};
    std::atomic<float> reverbWetScale_{1.0f};
    std::atomic<float> reverbDecayScale_{1.0f};

    double bgmPhase_ = 0.0;
    std::string bgmTrackId_;
    const AudioClip* bgmClip_ = nullptr;
    double bgmClipCursor_ = 0.0;
    std::string ambientTrackId_;
    const AudioClip* ambientClip_ = nullptr;
    double ambientClipCursor_ = 0.0;
    double ambientPhase_ = 0.0;
    struct LoopingEmitterVoice {
        std::string key;
        std::string clipId;
        const AudioClip* clip = nullptr;
        double cursor = 0.0;
        float gainL = 0.0f, gainR = 0.0f, pitch = 1.0f;
        double lastTouchedSec = 0.0;
    };
    std::vector<LoopingEmitterVoice> loopEmitters_;
    // Stereo feedback-delay buffers for the region reverb send (zeroed on startup).
    static constexpr std::size_t kReverbFrames = 16384; // ~0.37 s at 44.1 kHz
    std::array<float, kReverbFrames> reverbDelayL_{};
    std::array<float, kReverbFrames> reverbDelayR_{};
    float reverbLpL_ = 0.0f, reverbLpR_ = 0.0f; // one-pole damping in the feedback path
    std::size_t reverbWritePos_ = 0;
    std::jthread worker_;
};

} // namespace wce
