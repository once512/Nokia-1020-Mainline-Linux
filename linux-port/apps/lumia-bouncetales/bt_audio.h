#pragma once
// Native 48 kHz ALSA (dmix) Stereo Audio Engine for Bounce Tales HD
// Streams pre-rendered 48 kHz WAV BGM tracks (from original 8 MIDI files) + crisp SFX overlay.
// Uses dlopen("libasound.so.2") for zero link-time friction across host & armhf.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bt {

enum class SfxType {
    Jump = 0,
    Egg = 1,
    Splash = 2,
    Trampoline = 3,
    Cannon = 4,
    FormSwitch = 5,
    EnemyStomp = 6,
    MenuClick = 7,
    Checkpoint = 8
};

class AudioEngine {
public:
    static constexpr int kRate = 48000;

    void start(const std::string &audioDir) {
        if (m_running.load()) return;
        m_audioDir = audioDir;
        m_running.store(true);
        m_thread = std::thread(&AudioEngine::audioLoop, this);
    }

    void stop() {
        m_running.store(false);
        if (m_thread.joinable()) m_thread.join();
    }

    ~AudioEngine() { stop(); }

    void setEnabled(bool en) { m_enabled.store(en); }
    bool isEnabled() const { return m_enabled.load(); }

    void playMusic(int resId, int loopCount) {
        if (!m_enabled.load()) return;
        // Map ResourceID 28..35 -> aw..bd.wav
        static const char* const kTrackNames[8] = {
            "aw.wav", // 28 AUDIO_BGM_TITLE_MID
            "ax.wav", // 29 AUDIO_BGM_LEVEL_ACT01_MID
            "ay.wav", // 30 AUDIO_BGM_LEVEL_ACT02_MID
            "az.wav", // 31 AUDIO_BGM_LEVEL_ACT03_MID
            "ba.wav", // 32 AUDIO_BGM_LEVEL_BOSS_MID
            "bb.wav", // 33 AUDIO_ME_LOSE_MID
            "bc.wav", // 34 AUDIO_ME_WIN_MID
            "bd.wav"  // 35 AUDIO_BGM_LEVEL_BONUS_MID
        };
        int idx = resId - 28;
        if (idx < 0 || idx >= 8) return;

        std::string path = m_audioDir + "/" + kTrackNames[idx];
        std::vector<int16_t> samples;
        int channels = 2;
        if (!loadWav(path, samples, channels)) {
            return;
        }
        std::lock_guard<std::mutex> lk(m_mutex);
        m_bgmSamples = std::move(samples);
        m_bgmChannels = channels;
        m_bgmPos = 0;
        m_bgmLoop = (loopCount < 0);
        m_bgmPlaying = true;
        m_currentTrackId = resId;
    }

    void stopMusic() {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_bgmPlaying = false;
        m_currentTrackId = -1;
    }

    void playSfx(SfxType type) {
        if (!m_enabled.load()) return;
        Voice v{};
        v.type = type;
        v.phase = 0.0f;
        v.t = 0.0f;
        switch (type) {
            case SfxType::Jump:       v.dur = 0.14f; v.f0 = 260.0f; v.f1 = 560.0f; v.gain = 0.22f; break;
            case SfxType::Egg:        v.dur = 0.20f; v.f0 = 780.0f; v.f1 = 1320.0f; v.gain = 0.24f; break;
            case SfxType::Splash:     v.dur = 0.22f; v.f0 = 320.0f; v.f1 = 110.0f; v.gain = 0.22f; break;
            case SfxType::Trampoline: v.dur = 0.26f; v.f0 = 190.0f; v.f1 = 760.0f; v.gain = 0.26f; break;
            case SfxType::Cannon:     v.dur = 0.30f; v.f0 = 160.0f; v.f1 = 42.0f;  v.gain = 0.32f; break;
            case SfxType::FormSwitch: v.dur = 0.18f; v.f0 = 420.0f; v.f1 = 840.0f; v.gain = 0.22f; break;
            case SfxType::EnemyStomp: v.dur = 0.20f; v.f0 = 340.0f; v.f1 = 150.0f; v.gain = 0.26f; break;
            case SfxType::MenuClick:  v.dur = 0.06f; v.f0 = 620.0f; v.f1 = 880.0f; v.gain = 0.14f; break;
            case SfxType::Checkpoint: v.dur = 0.32f; v.f0 = 523.0f; v.f1 = 1046.0f; v.gain = 0.22f; break;
        }
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_voices.size() < 12) m_voices.push_back(v);
    }

private:
    struct Voice {
        SfxType type;
        float t, dur, f0, f1, phase, gain;
    };

    static bool loadWav(const std::string &path, std::vector<int16_t> &out, int &channels) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        char hdr[12];
        f.read(hdr, 12);
        if (!f || std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) return false;
        uint16_t numCh = 2, bitsPerSample = 16;
        uint32_t sampleRate = 48000;
        while (f) {
            char cid[4];
            uint32_t csize = 0;
            f.read(cid, 4);
            f.read(reinterpret_cast<char*>(&csize), 4);
            if (!f) break;
            if (std::memcmp(cid, "fmt ", 4) == 0 && csize >= 16) {
                uint16_t fmtTag = 0;
                f.read(reinterpret_cast<char*>(&fmtTag), 2);
                f.read(reinterpret_cast<char*>(&numCh), 2);
                f.read(reinterpret_cast<char*>(&sampleRate), 4);
                f.seekg(6, std::ios::cur);
                f.read(reinterpret_cast<char*>(&bitsPerSample), 2);
                if (csize > 16) f.seekg(csize - 16, std::ios::cur);
            } else if (std::memcmp(cid, "data", 4) == 0 && bitsPerSample == 16) {
                out.resize(csize / 2);
                f.read(reinterpret_cast<char*>(out.data()), csize);
                channels = numCh;
                return !out.empty();
            } else {
                f.seekg(csize, std::ios::cur);
            }
        }
        return false;
    }

    void audioLoop() {
        void *lib = dlopen("libasound.so.2", RTLD_LAZY);
        if (!lib) return;

        using OpenFn = int (*)(void**, const char*, int, int);
        using SetParamsFn = int (*)(void*, int, int, unsigned int, unsigned int, int, unsigned int);
        using WriteiFn = long (*)(void*, const void*, unsigned long);
        using PrepareFn = int (*)(void*);
        using CloseFn = int (*)(void*);

        auto pOpen = reinterpret_cast<OpenFn>(dlsym(lib, "snd_pcm_open"));
        auto pSetParams = reinterpret_cast<SetParamsFn>(dlsym(lib, "snd_pcm_set_params"));
        auto pWritei = reinterpret_cast<WriteiFn>(dlsym(lib, "snd_pcm_writei"));
        auto pPrepare = reinterpret_cast<PrepareFn>(dlsym(lib, "snd_pcm_prepare"));
        auto pClose = reinterpret_cast<CloseFn>(dlsym(lib, "snd_pcm_close"));
        if (!pOpen || !pSetParams || !pWritei || !pPrepare || !pClose) {
            dlclose(lib);
            return;
        }

        void *pcm = nullptr;
        // SND_PCM_STREAM_PLAYBACK = 0, SND_PCM_FORMAT_S16_LE = 2, SND_PCM_ACCESS_RW_INTERLEAVED = 3
        if (pOpen(&pcm, "default", 0, 0) < 0) {
            dlclose(lib);
            return;
        }
        // 160ms latency works cleanly with Lumia 1020 TFA9887 dmix (200ms ring)
        if (pSetParams(pcm, 2, 3, 2, kRate, 1, 160000) < 0) {
            pClose(pcm);
            dlclose(lib);
            return;
        }

        constexpr int kFrames = 1024;
        std::vector<int16_t> buf(kFrames * 2, 0);
        uint32_t rng = 0x12345678u;

        while (m_running.load()) {
            std::fill(buf.begin(), buf.end(), 0);
            if (m_enabled.load()) {
                std::lock_guard<std::mutex> lk(m_mutex);
                // 1. Mix BGM
                if (m_bgmPlaying && !m_bgmSamples.empty()) {
                    size_t totalFrames = m_bgmSamples.size() / std::max(1, m_bgmChannels);
                    for (int i = 0; i < kFrames; ++i) {
                        if (m_bgmPos >= totalFrames) {
                            if (m_bgmLoop) m_bgmPos = 0;
                            else { m_bgmPlaying = false; break; }
                        }
                        int16_t L, R;
                        if (m_bgmChannels >= 2) {
                            L = m_bgmSamples[m_bgmPos * 2];
                            R = m_bgmSamples[m_bgmPos * 2 + 1];
                        } else {
                            L = R = m_bgmSamples[m_bgmPos];
                        }
                        buf[i * 2]     = static_cast<int16_t>(int(L) * 65 / 100);
                        buf[i * 2 + 1] = static_cast<int16_t>(int(R) * 65 / 100);
                        m_bgmPos++;
                    }
                }
                // 2. Mix SFX voices
                for (size_t vi = 0; vi < m_voices.size(); ) {
                    Voice &v = m_voices[vi];
                    for (int i = 0; i < kFrames && v.t < v.dur; ++i) {
                        float u = v.t / v.dur;
                        float env = (u < 0.08f ? u / 0.08f : 1.0f) * (1.0f - u);
                        float freq = v.f0 + (v.f1 - v.f0) * u;
                        v.phase += 6.2831853f * freq / float(kRate);
                        float s = 0.0f;
                        if (v.type == SfxType::Splash || v.type == SfxType::Cannon) {
                            rng = rng * 1664525u + 1013904223u;
                            float noise = (int32_t(rng) / 2147483648.0f);
                            s = std::sin(v.phase) * 0.65f + noise * 0.35f;
                        } else if (v.type == SfxType::Egg || v.type == SfxType::Checkpoint) {
                            float stepF = (u < 0.5f) ? v.f0 : v.f1;
                            v.phase += 6.2831853f * (stepF - freq) / float(kRate);
                            s = std::sin(v.phase) * 0.75f + std::sin(v.phase * 2.0f) * 0.25f;
                        } else {
                            s = std::sin(v.phase);
                        }
                        int add = static_cast<int>(s * env * v.gain * 32767.0f);
                        int l = std::clamp(int(buf[i * 2]) + add, -32767, 32767);
                        int r = std::clamp(int(buf[i * 2 + 1]) + add, -32767, 32767);
                        buf[i * 2] = static_cast<int16_t>(l);
                        buf[i * 2 + 1] = static_cast<int16_t>(r);
                        v.t += 1.0f / float(kRate);
                    }
                    if (v.t >= v.dur) {
                        m_voices.erase(m_voices.begin() + vi);
                    } else {
                        ++vi;
                    }
                }
            }
            long w = pWritei(pcm, buf.data(), kFrames);
            if (w < 0) {
                pPrepare(pcm);
            }
        }
        pClose(pcm);
        dlclose(lib);
    }

    std::string m_audioDir;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_enabled{true};
    std::thread m_thread;
    std::mutex m_mutex;
    std::vector<int16_t> m_bgmSamples;
    int m_bgmChannels = 2;
    size_t m_bgmPos = 0;
    bool m_bgmLoop = true;
    bool m_bgmPlaying = false;
    int m_currentTrackId = -1;
    std::vector<Voice> m_voices;
};

} // namespace bt
