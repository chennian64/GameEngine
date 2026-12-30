#include "RenderCore/AudioEngine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif

namespace wce {

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    shutdown();
}

void AudioEngine::generateBuiltinClips() {
    auto makeClip = [&](const std::string& id, float durationSec, auto&& synthFn) {
        AudioClip c;
        c.id = id;
        c.sampleRate = kSampleRate;
        const std::size_t n = static_cast<std::size_t>(durationSec * kSampleRate);
        c.samplesMono.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
            float u = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(n, 1));
            c.samplesMono[i] = std::clamp(synthFn(t, u), -1.0f, 1.0f);
        }
        clips_[id] = std::move(c);
    };

    // 1. Sword hit / melee impact (crisp metallic transient + noise burst)
    makeClip("sfx.hit", 0.16f, [](float t, float u) {
        float env = std::exp(-u * 10.0f);
        float noise = std::sin(t * 28913.0f) * std::cos(t * 11417.0f);
        float clank = std::sin(2.0f * kPi * (520.0f - 280.0f * u) * t);
        return (noise * 0.45f + clank * 0.55f) * env * 0.7f;
    });

    // 2. Spell cast (shimmering harmonic sweep)
    makeClip("sfx.spell", 0.36f, [](float t, float u) {
        float env = std::sin(u * kPi) * std::exp(-u * 2.2f);
        float f1 = 360.0f + 540.0f * u;
        float f2 = 720.0f + 860.0f * u;
        return (0.55f * std::sin(2.0f * kPi * f1 * t) + 0.35f * std::sin(2.0f * kPi * f2 * t)) * env * 0.65f;
    });

    // 3. Frost Nova / Ice shatter
    makeClip("sfx.frost", 0.32f, [](float t, float u) {
        float env = std::exp(-u * 6.5f);
        float bell = std::sin(2.0f * kPi * 1240.0f * t) + 0.5f * std::sin(2.0f * kPi * 1865.0f * t);
        float shimmer = std::sin(2.0f * kPi * 2480.0f * t) * 0.3f;
        return (bell * 0.5f + shimmer) * env * 0.5f;
    });

    // 4. Fireball / Flame Strike whoosh
    makeClip("sfx.fire", 0.38f, [](float t, float u) {
        float env = std::sin(std::min(1.0f, u * 4.0f) * kPi * 0.5f) * std::exp(-u * 4.2f);
        float rumble = std::sin(2.0f * kPi * (110.0f - 45.0f * u) * t);
        float crackle = std::sin(t * 17321.0f) * std::sin(t * 6211.0f);
        return (rumble * 0.6f + crackle * 0.4f) * env * 0.75f;
    });

    // 5. Gold coin / NPC Shop buy & sell chime (two-tone crisp coin clink)
    makeClip("sfx.gold", 0.24f, [](float t, float u) {
        float freq = (u < 0.38f) ? 1318.5f : 1760.0f; // E6 -> A6
        float localU = (u < 0.38f) ? (u / 0.38f) : ((u - 0.38f) / 0.62f);
        float env = std::exp(-localU * 7.0f);
        return (std::sin(2.0f * kPi * freq * t) + 0.35f * std::sin(2.0f * kPi * freq * 2.0f * t)) * env * 0.55f;
    });

    // 6. Hero Level Up / Quest Complete triumphant arpeggio (C5-E5-G5-C6)
    makeClip("sfx.levelup", 0.56f, [](float t, float u) {
        static constexpr float notes[4] = {523.25f, 659.25f, 783.99f, 1046.50f};
        int idx = std::clamp(static_cast<int>(u * 4.0f), 0, 3);
        float lu = (u * 4.0f) - static_cast<float>(idx);
        float env = std::exp(-lu * 3.5f);
        float f = notes[idx];
        return (0.65f * std::sin(2.0f * kPi * f * t) + 0.25f * std::sin(2.0f * kPi * f * 2.0f * t)) * env * 0.6f;
    });

    // 7. Unit death groan / thud
    makeClip("sfx.death", 0.28f, [](float t, float u) {
        float env = std::exp(-u * 5.0f);
        float f = 190.0f - 125.0f * u;
        return std::sin(2.0f * kPi * f * t) * env * 0.65f;
    });

    // 8. UI Click
    makeClip("sfx.click", 0.05f, [](float t, float u) {
        float env = std::exp(-u * 18.0f);
        return std::sin(2.0f * kPi * 920.0f * t) * env * 0.45f;
    });
}

bool AudioEngine::initialize(bool openHardwareDevice) {
    if (initialized_.load()) return true;
    {
        std::lock_guard lock(mutex_);
        generateBuiltinClips();
    }
    initialized_.store(true);

    if (openHardwareDevice) {
#ifdef _WIN32
        worker_ = std::jthread([this](std::stop_token st) { audioThreadMain(st); });
#endif
    }
    return true;
}

void AudioEngine::shutdown() {
    if (!initialized_.exchange(false)) return;
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    hardwareOpen_.store(false);
}

bool AudioEngine::loadWavClip(std::string_view clipId, const std::filesystem::path& wavPath, std::string* outError) {
    std::ifstream ifs(wavPath, std::ios::binary | std::ios::ate);
    if (!ifs) {
        if (outError) *outError = "无法打开 WAV 文件: " + wavPath.string();
        return false;
    }
    const auto sz = ifs.tellg();
    if (sz < 0) {
        if (outError) *outError = "无法读取 WAV 文件大小: " + wavPath.string();
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<std::size_t>(sz));
    if (sz > 0 && !ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        if (outError) *outError = "读取 WAV 文件失败: " + wavPath.string();
        return false;
    }
    return loadWavFromMemory(clipId, bytes, outError);
}

bool AudioEngine::loadWavFromMemory(std::string_view clipId, std::span<const uint8_t> bytesSpan, std::string* outError) {
    if (bytesSpan.size() < 44 || std::memcmp(bytesSpan.data(), "RIFF", 4) != 0 || std::memcmp(bytesSpan.data() + 8, "WAVE", 4) != 0) {
        if (outError) *outError = "无效的 RIFF/WAVE 文件头";
        return false;
    }

    uint16_t audioFmt = 0, numChannels = 0, bitsPerSample = 0;
    uint32_t sampleRate = 44100;
    const uint8_t* pcmPtr = nullptr;
    uint32_t pcmBytes = 0;

    std::size_t pos = 12;
    while (pos + 8 <= bytesSpan.size()) {
        uint32_t chunkSize = 0;
        std::memcpy(&chunkSize, bytesSpan.data() + pos + 4, 4);
        if (pos + 8 + chunkSize > bytesSpan.size()) break;
        if (std::memcmp(bytesSpan.data() + pos, "fmt ", 4) == 0 && chunkSize >= 16) {
            std::memcpy(&audioFmt, bytesSpan.data() + pos + 8, 2);
            std::memcpy(&numChannels, bytesSpan.data() + pos + 10, 2);
            std::memcpy(&sampleRate, bytesSpan.data() + pos + 12, 4);
            std::memcpy(&bitsPerSample, bytesSpan.data() + pos + 22, 2);
        } else if (std::memcmp(bytesSpan.data() + pos, "data", 4) == 0) {
            pcmPtr = bytesSpan.data() + pos + 8;
            pcmBytes = chunkSize;
            break;
        }
        pos += 8 + chunkSize + (chunkSize & 1u);
    }

    if (!pcmPtr || audioFmt != 1 || bitsPerSample != 16 || (numChannels != 1 && numChannels != 2) ||
        sampleRate < 8000 || sampleRate > 192000) {
        if (outError) *outError = "目前仅支持 16-bit PCM 单声道/立体声 WAV";
        return false;
    }

    const std::size_t frameCount = pcmBytes / (numChannels * 2);
    AudioClip clip;
    clip.id = std::string(clipId);
    clip.sampleRate = static_cast<int32_t>(sampleRate);
    clip.samplesMono.resize(frameCount);
    // WAV data chunks are not guaranteed to be 2-byte aligned inside the byte buffer, so copy
    // each sample out instead of casting the raw pointer to int16_t*.
    for (std::size_t i = 0; i < frameCount; ++i) {
        int16_t l = 0, r = 0;
        std::memcpy(&l, pcmPtr + i * static_cast<std::size_t>(numChannels) * 2, 2);
        if (numChannels == 1) {
            clip.samplesMono[i] = static_cast<float>(l) / 32768.0f;
        } else {
            std::memcpy(&r, pcmPtr + i * 2 * 2 + 2, 2);
            clip.samplesMono[i] = (static_cast<float>(l) + static_cast<float>(r)) / 65536.0f;
        }
    }

    std::lock_guard lock(mutex_);
    clips_[clip.id] = std::move(clip);
    refreshTrackClipPtrs();
    return true;
}

void AudioEngine::refreshTrackClipPtrs() {
    bgmClip_ = nullptr;
    if (!bgmTrackId_.empty()) {
        auto it = clips_.find(bgmTrackId_);
        if (it == clips_.end()) it = clips_.find("bgm." + bgmTrackId_);
        if (it != clips_.end() && !it->second.samplesMono.empty()) bgmClip_ = &it->second;
    }
    ambientClip_ = nullptr;
    if (!ambientTrackId_.empty()) {
        auto it = clips_.find(ambientTrackId_);
        if (it == clips_.end()) it = clips_.find("ambient." + ambientTrackId_);
        if (it != clips_.end() && !it->second.samplesMono.empty()) ambientClip_ = &it->second;
    }
}

bool AudioEngine::hasClip(std::string_view clipId) const {
    std::lock_guard lock(mutex_);
    return clips_.contains(std::string(clipId));
}

std::vector<std::string> AudioEngine::listClipIds() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    out.reserve(clips_.size());
    for (const auto& [k, _] : clips_) out.push_back(k);
    std::sort(out.begin(), out.end());
    return out;
}

void AudioEngine::playSfx(std::string_view clipId, float volume, float pitch) {
    if (!initialized_.load() || muted_.load()) return;
    std::lock_guard lock(mutex_);
    auto it = clips_.find(std::string(clipId));
    if (it == clips_.end()) return;
    if (voices_.size() >= 32) voices_.erase(voices_.begin());
    float g = std::clamp(volume, 0.0f, 1.5f) * sfxVolume_.load();
    voices_.push_back({&it->second, 0.0, g, g, std::clamp(pitch, 0.5f, 2.0f), false, 1.0f, 0.0f, 0.0f});
}

void AudioEngine::playSfx3D(std::string_view clipId, Vec3 worldPos, Vec3 listenerPos, Vec3 listenerRight,
                            float maxDistance, float volume, float pitch, float occlusion) {
    if (!initialized_.load() || muted_.load()) return;
    float baseL = 0.0f, baseR = 0.0f;
    ComputeSpatialGains(worldPos, listenerPos, listenerRight, maxDistance, volume, baseL, baseR);
    if (baseL <= 0.0f && baseR <= 0.0f) return;
    occlusion = std::clamp(occlusion, 0.0f, 1.0f);
    const float sfxScale = sfxVolume_.load() * (1.0f - 0.40f * occlusion);
    float gL = baseL * sfxScale;
    float gR = baseR * sfxScale;
    float lpCoeff = 1.0f - 0.85f * occlusion;

    std::lock_guard lock(mutex_);
    auto it = clips_.find(std::string(clipId));
    if (it == clips_.end()) return;
    if (voices_.size() >= 32) voices_.erase(voices_.begin());
    voices_.push_back({&it->second, 0.0, gL, gR, std::clamp(pitch, 0.5f, 2.0f), false, lpCoeff, 0.0f, 0.0f});
}

void AudioEngine::ComputeSpatialGains(Vec3 emitterPos, Vec3 listenerPos, Vec3 listenerRight,
                                      float maxDistance, float volume, float& outGainL, float& outGainR) {
    outGainL = 0.0f;
    outGainR = 0.0f;
    if (maxDistance <= 0.0f) return;
    const Vec3 diff = emitterPos - listenerPos;
    const float dist = diff.length();
    if (dist >= maxDistance) return;

    float atten = 1.0f - (dist / std::max(maxDistance, 1.0f));
    atten = atten * atten; // Smooth quadratic rolloff

    float pan = 0.0f;
    const float rLenSq = Vec3::dot(listenerRight, listenerRight);
    if (dist > 0.01f && rLenSq > 1e-8f) {
        const Vec3 dir = diff * (1.0f / dist);
        const Vec3 right = listenerRight * (1.0f / std::sqrt(rLenSq));
        pan = std::clamp(Vec3::dot(dir, right), -1.0f, 1.0f);
    }
    const float gain = std::clamp(volume, 0.0f, 1.5f) * atten;
    outGainL = gain * std::sqrt(0.5f * (1.0f - pan));
    outGainR = gain * std::sqrt(0.5f * (1.0f + pan));
}

void AudioEngine::setLoopingEmitter(std::string_view key, std::string_view clipId,
                                    float gainL, float gainR, float pitch) {
    if (key.empty()) return;
    std::lock_guard lock(mutex_);
    const double nowSec = std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const float clL = std::clamp(gainL, 0.0f, 4.0f);
    const float clR = std::clamp(gainR, 0.0f, 4.0f);
    const float clPitch = std::clamp(pitch, 0.25f, 4.0f);
    for (auto& v : loopEmitters_) {
        if (v.key == key) {
            v.clipId = std::string(clipId);
            v.gainL = clL;
            v.gainR = clR;
            v.pitch = clPitch;
            v.lastTouchedSec = nowSec;
            auto it = clips_.find(v.clipId);
            if (it == clips_.end()) it = clips_.find("bgm." + v.clipId);
            if (it == clips_.end()) it = clips_.find("ambient." + v.clipId);
            v.clip = (it != clips_.end()) ? &it->second : nullptr;
            return;
        }
    }
    if (loopEmitters_.size() >= 16) {
        auto oldest = std::min_element(loopEmitters_.begin(), loopEmitters_.end(),
                                       [](const LoopingEmitterVoice& a, const LoopingEmitterVoice& b) {
                                           return a.lastTouchedSec < b.lastTouchedSec;
                                       });
        if (oldest != loopEmitters_.end()) loopEmitters_.erase(oldest);
    }
    LoopingEmitterVoice nv;
    nv.key = std::string(key);
    nv.clipId = std::string(clipId);
    nv.gainL = clL;
    nv.gainR = clR;
    nv.pitch = clPitch;
    nv.lastTouchedSec = nowSec;
    auto it = clips_.find(nv.clipId);
    if (it == clips_.end()) it = clips_.find("bgm." + nv.clipId);
    if (it == clips_.end()) it = clips_.find("ambient." + nv.clipId);
    nv.clip = (it != clips_.end()) ? &it->second : nullptr;
    loopEmitters_.push_back(std::move(nv));
}

void AudioEngine::removeLoopingEmitter(std::string_view key) {
    std::lock_guard lock(mutex_);
    std::erase_if(loopEmitters_, [&](const LoopingEmitterVoice& v) { return v.key == key; });
}

void AudioEngine::clearLoopingEmitters() {
    std::lock_guard lock(mutex_);
    loopEmitters_.clear();
}

void AudioEngine::setBgmEnabled(bool enabled) {
    bgmEnabled_.store(enabled);
}

void AudioEngine::setBgmTrack(std::string_view trackId) {
    std::lock_guard lock(mutex_);
    if (bgmTrackId_ != trackId) {
        bgmTrackId_ = std::string(trackId);
        bgmClipCursor_ = 0.0;
        refreshTrackClipPtrs();
    }
}

std::string AudioEngine::bgmTrack() const {
    std::lock_guard lock(mutex_);
    return bgmTrackId_;
}

void AudioEngine::setAmbientTrack(std::string_view trackId) {
    std::lock_guard lock(mutex_);
    if (ambientTrackId_ != trackId) {
        ambientTrackId_ = std::string(trackId);
        ambientClipCursor_ = 0.0;
        refreshTrackClipPtrs();
    }
}

std::string AudioEngine::ambientTrack() const {
    std::lock_guard lock(mutex_);
    return ambientTrackId_;
}

void AudioEngine::mixFrames(float* interleavedStereo, std::size_t frameCount) {
    std::fill_n(interleavedStereo, frameCount * 2, 0.0f);
    if (muted_.load()) return;

    std::lock_guard lock(mutex_);

    const float master = masterVolume_.load();
    const bool bgmOn = bgmEnabled_.load();
    const float bgmGain = bgmVolume_.load() * 0.16f;

    // BGM: cached clip pointer resolved on track/clip change (zero per-buffer string allocs/lookups).
    const AudioClip* bgmClip = bgmOn ? bgmClip_ : nullptr;
    if (bgmClip && !bgmClip->samplesMono.empty()) {
        const double step = static_cast<double>(bgmClip->sampleRate) / static_cast<double>(kSampleRate);
        const std::size_t len = bgmClip->samplesMono.size();
        const double dLen = static_cast<double>(len);
        const float clipGain = bgmVolume_.load() * 0.7f;
        const float* samples = bgmClip->samplesMono.data();
        if (bgmClipCursor_ >= dLen || bgmClipCursor_ < 0.0) bgmClipCursor_ = 0.0;
        for (std::size_t i = 0; i < frameCount; ++i) {
            float s = samples[static_cast<std::size_t>(bgmClipCursor_)] * clipGain;
            interleavedStereo[i * 2]     += s;
            interleavedStereo[i * 2 + 1] += s;
            bgmClipCursor_ += step;
            if (bgmClipCursor_ >= dLen) bgmClipCursor_ -= dLen;
        }
    } else if (bgmOn && bgmGain > 0.001f) {
        // Gentle medieval ambient fifths pad when BGM is toggled on
        static constexpr double kChordRoots[4] = {146.83, 130.81, 110.00, 130.81}; // D3, C3, A2, C3
        for (std::size_t i = 0; i < frameCount; ++i) {
            double t = bgmPhase_ / static_cast<double>(kSampleRate);
            int bar = static_cast<int>(t / 3.0) % 4;
            double f = kChordRoots[bar];
            double s = 0.55 * std::sin(2.0 * kPi * f * t)
                     + 0.30 * std::sin(2.0 * kPi * (f * 1.5) * t)
                     + 0.15 * std::sin(2.0 * kPi * (f * 2.0) * t);
            float sample = static_cast<float>(s) * bgmGain;
            interleavedStereo[i * 2]     += sample;
            interleavedStereo[i * 2 + 1] += sample;
            bgmPhase_ += 1.0;
        }
    }

    // Region ambience: cached clip pointer if loaded, otherwise a soft synthesized wind bed.
    if (!ambientTrackId_.empty()) {
        const float ambGain = ambientVolume_.load() * 0.45f;
        const AudioClip* ambClip = ambientClip_;
        if (ambClip && !ambClip->samplesMono.empty() && ambGain > 0.001f) {
            const double step = static_cast<double>(ambClip->sampleRate) / static_cast<double>(kSampleRate);
            const std::size_t len = ambClip->samplesMono.size();
            const double dLen = static_cast<double>(len);
            const float* samples = ambClip->samplesMono.data();
            if (ambientClipCursor_ >= dLen || ambientClipCursor_ < 0.0) ambientClipCursor_ = 0.0;
            for (std::size_t i = 0; i < frameCount; ++i) {
                float s = samples[static_cast<std::size_t>(ambientClipCursor_)] * ambGain;
                interleavedStereo[i * 2] += s;
                interleavedStereo[i * 2 + 1] += s;
                ambientClipCursor_ += step;
                if (ambientClipCursor_ >= dLen) ambientClipCursor_ -= dLen;
            }
        } else if (ambGain > 0.001f) {
            for (std::size_t i = 0; i < frameCount; ++i) {
                double t = ambientPhase_ / static_cast<double>(kSampleRate);
                // Two slow detuned low sines + filtered noise: generic outdoor ambience.
                double wind = 0.32 * std::sin(2.0 * kPi * 63.0 * t) +
                              0.18 * std::sin(2.0 * kPi * 71.0 * t + 1.3);
                double gust = 0.10 * std::sin(2.0 * kPi * 0.11 * t) * std::sin(2.0 * kPi * 187.0 * t);
                float sample = static_cast<float>(wind + gust) * ambGain;
                interleavedStereo[i * 2] += sample;
                interleavedStereo[i * 2 + 1] += sample;
                ambientPhase_ += 1.0;
            }
        }
    }

    // Spatial looping ambience emitters: auto-expire entries not refreshed within 0.5s.
    if (!loopEmitters_.empty()) {
        const double nowSec = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        for (std::size_t ei = 0; ei < loopEmitters_.size();) {
            auto& v = loopEmitters_[ei];
            if (nowSec - v.lastTouchedSec > 0.5) {
                loopEmitters_[ei] = loopEmitters_.back();
                loopEmitters_.pop_back();
                continue;
            }
            if (!v.clip || v.clip->samplesMono.empty()) {
                auto it = clips_.find(v.clipId);
                if (it == clips_.end()) it = clips_.find("bgm." + v.clipId);
                if (it == clips_.end()) it = clips_.find("ambient." + v.clipId);
                v.clip = (it != clips_.end()) ? &it->second : nullptr;
            }
            if (v.clip && !v.clip->samplesMono.empty() && (v.gainL > 0.0005f || v.gainR > 0.0005f)) {
                const float safePitch = std::clamp(v.pitch, 0.05f, 8.0f);
                const double step = static_cast<double>(v.clip->sampleRate) / static_cast<double>(kSampleRate) * safePitch;
                const double dLen = static_cast<double>(v.clip->samplesMono.size());
                const float* samples = v.clip->samplesMono.data();
                if (!(v.cursor >= 0.0 && v.cursor < dLen)) v.cursor = 0.0;
                for (std::size_t i = 0; i < frameCount; ++i) {
                    const std::size_t i0 = static_cast<std::size_t>(v.cursor);
                    const std::size_t i1 = (i0 + 1 < static_cast<std::size_t>(dLen)) ? (i0 + 1) : 0;
                    const float frac = static_cast<float>(v.cursor - static_cast<double>(i0));
                    const float s = samples[i0] * (1.0f - frac) + samples[i1] * frac;
                    interleavedStereo[i * 2]     += s * v.gainL;
                    interleavedStereo[i * 2 + 1] += s * v.gainR;
                    v.cursor += step;
                    if (v.cursor >= dLen) v.cursor -= dLen;
                }
            }
            ++ei;
        }
    }

    for (std::size_t vi = 0; vi < voices_.size();) {
        auto& v = voices_[vi];
        if (!v.clip || v.clip->samplesMono.empty()) {
            voices_[vi] = voices_.back();
            voices_.pop_back();
            continue;
        }
        const double step = static_cast<double>(v.clip->sampleRate) / static_cast<double>(kSampleRate) * static_cast<double>(v.pitch);
        const std::size_t len = v.clip->samplesMono.size();
        bool finished = false;
        for (std::size_t i = 0; i < frameCount; ++i) {
            std::size_t idx = static_cast<std::size_t>(v.cursor);
            if (idx >= len) {
                if (v.loop) {
                    v.cursor = 0.0;
                    idx = 0;
                } else {
                    finished = true;
                    break;
                }
            }
            float s = v.clip->samplesMono[idx];
            float outL = s, outR = s;
            if (v.lowpassCoeff < 0.9995f) {
                v.lpStateL += v.lowpassCoeff * (s - v.lpStateL);
                v.lpStateR += v.lowpassCoeff * (s - v.lpStateR);
                outL = v.lpStateL;
                outR = v.lpStateR;
            }
            interleavedStereo[i * 2]     += outL * v.gainL;
            interleavedStereo[i * 2 + 1] += outR * v.gainR;
            v.cursor += step;
        }
        if (finished) {
            voices_[vi] = voices_.back();
            voices_.pop_back();
        } else {
            ++vi;
        }
    }

    // Region reverb send: a short feedback delay applied to the fully mixed stereo bed.
    const int reverb = reverbPreset_.load();
    if (reverb > 0) {
        std::size_t delayFrames = 5072; // cave
        float feedback = 0.42f;
        float wet = 0.30f;
        float damp = 0.55f, earlyMix = 0.18f;
        if (reverb == 2) { delayFrames = 2426; feedback = 0.20f; wet = 0.14f; damp = 0.30f; earlyMix = 0.24f; }       // forest
        else if (reverb == 3) { delayFrames = 7277; feedback = 0.52f; wet = 0.34f; damp = 0.46f; earlyMix = 0.15f; }  // hall
        wet *= reverbWetScale_.load();
        feedback = std::clamp(feedback * reverbDecayScale_.load(), 0.0f, 0.9f);
        const std::size_t rightOffset = 23;
        const std::size_t earlyDelay = std::max<std::size_t>(64, delayFrames / 4);
        for (std::size_t i = 0; i < frameCount; ++i) {
            const std::size_t readL = (reverbWritePos_ + kReverbFrames - delayFrames) % kReverbFrames;
            const std::size_t readR = (reverbWritePos_ + kReverbFrames - delayFrames - rightOffset) % kReverbFrames;
            const std::size_t earlyL = (reverbWritePos_ + kReverbFrames - earlyDelay) % kReverbFrames;
            const std::size_t earlyR = (reverbWritePos_ + kReverbFrames - earlyDelay - rightOffset) % kReverbFrames;
            const float delayedL = reverbDelayL_[readL];
            const float delayedR = reverbDelayR_[readR];
            const float earlyRefL = reverbDelayL_[earlyL];
            const float earlyRefR = reverbDelayR_[earlyR];
            const float dryL = interleavedStereo[i * 2];
            const float dryR = interleavedStereo[i * 2 + 1];
            // One-pole low-pass inside the feedback loop gives distance-dependent damping.
            reverbLpL_ += damp * (delayedL - reverbLpL_);
            reverbLpR_ += damp * (delayedR - reverbLpR_);
            reverbDelayL_[reverbWritePos_] = std::clamp(dryL + reverbLpL_ * feedback, -1.5f, 1.5f);
            reverbDelayR_[reverbWritePos_] = std::clamp(dryR + reverbLpR_ * feedback, -1.5f, 1.5f);
            interleavedStereo[i * 2] = dryL + (delayedL * (1.0f - earlyMix) + earlyRefL * earlyMix) * wet;
            interleavedStereo[i * 2 + 1] = dryR + (delayedR * (1.0f - earlyMix) + earlyRefR * earlyMix) * wet;
            reverbWritePos_ = (reverbWritePos_ + 1) % kReverbFrames;
        }
    }

    for (std::size_t i = 0; i < frameCount * 2; ++i) {
        interleavedStereo[i] = std::clamp(interleavedStereo[i] * master, -0.98f, 0.98f);
    }
}

void AudioEngine::audioThreadMain(std::stop_token st) {
#ifdef _WIN32
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = kSampleRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = wf.nChannels * (wf.wBitsPerSample / 8);
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;

    HANDLE hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT hWaveOut = nullptr;
    const DWORD cbFlags = hEvent ? CALLBACK_EVENT : CALLBACK_NULL;
    if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wf, reinterpret_cast<DWORD_PTR>(hEvent), 0, cbFlags) != MMSYSERR_NOERROR) {
        if (hEvent) CloseHandle(hEvent);
        return; // No audio device available (e.g. headless CI) — silently continue
    }
    hardwareOpen_.store(true);

    constexpr int kNumBufs = 3;
    constexpr std::size_t kFramesPerBuf = 1024;
    std::vector<int16_t> pcmBufs[kNumBufs];
    WAVEHDR headers[kNumBufs]{};
    std::vector<float> mixTmp(kFramesPerBuf * 2);

    for (int i = 0; i < kNumBufs; ++i) {
        pcmBufs[i].assign(kFramesPerBuf * 2, 0);
        headers[i].lpData = reinterpret_cast<LPSTR>(pcmBufs[i].data());
        headers[i].dwBufferLength = static_cast<DWORD>(pcmBufs[i].size() * sizeof(int16_t));
        waveOutPrepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
        waveOutWrite(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }

    while (!st.stop_requested()) {
        bool submitted = false;
        for (int i = 0; i < kNumBufs; ++i) {
            if (headers[i].dwFlags & WHDR_DONE) {
                mixFrames(mixTmp.data(), kFramesPerBuf);
                for (std::size_t k = 0; k < kFramesPerBuf * 2; ++k) {
                    pcmBufs[i][k] = static_cast<int16_t>(std::clamp(mixTmp[k], -1.0f, 1.0f) * 32767.0f);
                }
                headers[i].dwFlags &= ~WHDR_DONE;
                waveOutWrite(hWaveOut, &headers[i], sizeof(WAVEHDR));
                submitted = true;
            }
        }
        if (!submitted) {
            if (hEvent) WaitForSingleObject(hEvent, 20);
            else Sleep(6);
        }
    }

    waveOutReset(hWaveOut);
    // waveOutReset marks the buffers WHDR_DONE asynchronously; unpreparing a header that is still
    // queued is undefined behaviour, so wait (bounded) for the driver to hand them back.
    for (int spin = 0; spin < 200; ++spin) {
        bool allDone = true;
        for (int i = 0; i < kNumBufs; ++i) {
            if ((headers[i].dwFlags & WHDR_DONE) == 0) { allDone = false; break; }
        }
        if (allDone) break;
        if (hEvent) WaitForSingleObject(hEvent, 5);
        else Sleep(5);
    }
    for (int i = 0; i < kNumBufs; ++i) {
        waveOutUnprepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }
    waveOutClose(hWaveOut);
    if (hEvent) CloseHandle(hEvent);
    hardwareOpen_.store(false);
#else
    (void)st;
#endif
}

} // namespace wce
