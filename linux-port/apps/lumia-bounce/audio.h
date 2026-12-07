// SPDX-License-Identifier: GPL-2.0-only
/*
 * Real-time lightweight procedural SFX synthesizer for lumia-bounce.
 * Dynamically loads libasound.so.2 (no alsa-lib-dev header needed) and streams
 * 48 kHz S16_LE stereo straight into ALSA default (200ms dmix) or BlueALSA.
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

enum class BounceSfx {
    Jump,
    BouncePad,
    Land,
    Ring,
    AllRings,
    Inflate,
    Deflate,
    Splash,
    Checkpoint,
    Pop,
    Win,
    Click
};

class BounceAudio {
public:
    BounceAudio() = default;
    ~BounceAudio() { stop(); }

    void start() {
        if (m_running.exchange(true)) return;
        m_thread = std::thread(&BounceAudio::audioLoop, this);
    }

    void stop() {
        if (!m_running.exchange(false)) return;
        if (m_thread.joinable()) m_thread.join();
    }

    void setMuted(bool m) { m_muted.store(m, std::memory_order_relaxed); }
    bool isMuted() const { return m_muted.load(std::memory_order_relaxed); }

    void play(BounceSfx sfx, float gain = 1.0f) {
        if (m_muted.load(std::memory_order_relaxed)) return;
        std::lock_guard<std::mutex> lk(m_mtx);
        auto addNote = [&](float delayS, float durS, float f0, float f1,
                           int wave, float amp) {
            Voice v{};
            v.delaySamples = static_cast<int>(delayS * kRate);
            v.totalSamples = std::max(1, static_cast<int>(durS * kRate));
            v.f0 = f0;
            v.f1 = f1;
            v.wave = wave; // 0=sine, 1=triangle, 2=square-soft, 3=noise
            v.amp = amp * gain;
            if (m_voices.size() < 24) m_voices.push_back(v);
        };

        switch (sfx) {
        case BounceSfx::Jump:
            addNote(0.00f, 0.11f, 250.0f, 540.0f, 1, 0.30f);
            addNote(0.00f, 0.08f, 500.0f, 820.0f, 0, 0.12f);
            break;
        case BounceSfx::BouncePad:
            addNote(0.00f, 0.18f, 175.0f, 740.0f, 1, 0.36f);
            addNote(0.03f, 0.16f, 350.0f, 1080.0f, 0, 0.20f);
            break;
        case BounceSfx::Land:
            addNote(0.00f, 0.055f, 165.0f, 75.0f, 0, 0.22f);
            break;
        case BounceSfx::Ring:
            addNote(0.00f, 0.095f, 1318.5f, 1318.5f, 0, 0.28f); // E6
            addNote(0.07f, 0.180f, 1975.5f, 1975.5f, 0, 0.30f); // B6
            addNote(0.07f, 0.180f, 987.8f,  987.8f,  1, 0.12f);
            break;
        case BounceSfx::AllRings:
            addNote(0.00f, 0.09f, 523.25f, 523.25f, 1, 0.26f); // C5
            addNote(0.08f, 0.09f, 659.25f, 659.25f, 1, 0.26f); // E5
            addNote(0.16f, 0.09f, 783.99f, 783.99f, 1, 0.28f); // G5
            addNote(0.24f, 0.28f, 1046.5f, 1046.5f, 0, 0.34f); // C6
            break;
        case BounceSfx::Inflate:
            addNote(0.00f, 0.22f, 145.0f, 440.0f, 0, 0.28f);
            addNote(0.04f, 0.18f, 290.0f, 660.0f, 1, 0.15f);
            break;
        case BounceSfx::Deflate:
            addNote(0.00f, 0.20f, 520.0f, 140.0f, 1, 0.24f);
            addNote(0.00f, 0.15f, 900.0f, 300.0f, 3, 0.10f);
            break;
        case BounceSfx::Splash:
            addNote(0.00f, 0.13f, 600.0f, 240.0f, 3, 0.16f);
            addNote(0.02f, 0.11f, 320.0f, 620.0f, 0, 0.18f);
            break;
        case BounceSfx::Checkpoint:
            addNote(0.00f, 0.10f, 880.0f,  880.0f,  0, 0.24f); // A5
            addNote(0.08f, 0.10f, 1108.7f, 1108.7f, 0, 0.26f); // C#6
            addNote(0.16f, 0.22f, 1318.5f, 1318.5f, 0, 0.28f); // E6
            break;
        case BounceSfx::Pop:
            addNote(0.00f, 0.06f, 420.0f, 110.0f, 3, 0.32f);
            addNote(0.00f, 0.22f, 440.0f,  68.0f, 2, 0.30f);
            break;
        case BounceSfx::Win:
            addNote(0.00f, 0.10f, 523.25f, 523.25f, 1, 0.28f);
            addNote(0.10f, 0.10f, 659.25f, 659.25f, 1, 0.28f);
            addNote(0.20f, 0.10f, 783.99f, 783.99f, 1, 0.28f);
            addNote(0.30f, 0.10f, 1046.5f, 1046.5f, 1, 0.30f);
            addNote(0.42f, 0.38f, 1318.5f, 1318.5f, 0, 0.34f);
            addNote(0.42f, 0.38f, 1046.5f, 1046.5f, 0, 0.20f);
            break;
        case BounceSfx::Click:
            addNote(0.00f, 0.04f, 920.0f, 1180.0f, 0, 0.18f);
            break;
        }
    }

private:
    static constexpr int kRate = 48000;
    static constexpr int kChunk = 1024; // ~21.3ms mix chunk

    struct Voice {
        int delaySamples;
        int totalSamples;
        int pos = 0;
        float f0, f1;
        float phase = 0.0f;
        int wave;
        float amp;
    };

    static std::string detectAlsaDevice() {
        FILE *fp = ::popen("/usr/local/bin/lumia-audio-route get 2>/dev/null", "r");
        if (!fp) return "default";
        char buf[64] = {};
        if (std::fgets(buf, sizeof(buf), fp)) {
            if (std::strncmp(buf, "bt", 2) == 0) {
                ::pclose(fp);
                return "bluealsa";
            }
        }
        ::pclose(fp);
        return "default";
    }

    void audioLoop() {
        void *lib = ::dlopen("libasound.so.2", RTLD_LAZY);
        if (!lib) return;

        using fn_open    = int (*)(void **, const char *, int, int);
        using fn_params  = int (*)(void *, int, int, unsigned int, unsigned int, int, unsigned int);
        using fn_writei  = long (*)(void *, const void *, unsigned long);
        using fn_recover = int (*)(void *, int, int);
        using fn_close   = int (*)(void *);

        auto p_open    = reinterpret_cast<fn_open>(::dlsym(lib, "snd_pcm_open"));
        auto p_params  = reinterpret_cast<fn_params>(::dlsym(lib, "snd_pcm_set_params"));
        auto p_writei  = reinterpret_cast<fn_writei>(::dlsym(lib, "snd_pcm_writei"));
        auto p_recover = reinterpret_cast<fn_recover>(::dlsym(lib, "snd_pcm_recover"));
        auto p_close   = reinterpret_cast<fn_close>(::dlsym(lib, "snd_pcm_close"));
        if (!p_open || !p_params || !p_writei || !p_recover || !p_close) {
            ::dlclose(lib);
            return;
        }

        std::string dev = detectAlsaDevice();
        void *pcm = nullptr;
        if (p_open(&pcm, dev.c_str(), 0 /*PLAYBACK*/, 0) < 0) {
            if (dev != "default" && p_open(&pcm, "default", 0, 0) < 0) {
                ::dlclose(lib);
                return;
            }
        }
        // S16_LE=2, RW_INTERLEAVED=3, 2ch, 48kHz, soft_resample=1, 180ms latency
        if (p_params(pcm, 2, 3, 2, kRate, 1, 180000) < 0) {
            p_close(pcm);
            ::dlclose(lib);
            return;
        }

        int16_t buf[kChunk * 2];
        uint32_t rng = 0x12345678u;
        constexpr float kTwoPi = 6.28318530718f;

        while (m_running.load(std::memory_order_relaxed)) {
            std::memset(buf, 0, sizeof(buf));
            {
                std::lock_guard<std::mutex> lk(m_mtx);
                if (!m_voices.empty()) {
                    for (int i = 0; i < kChunk; ++i) {
                        float mix = 0.0f;
                        for (auto &v : m_voices) {
                            if (v.delaySamples > 0) {
                                --v.delaySamples;
                                continue;
                            }
                            if (v.pos >= v.totalSamples) continue;
                            float t = static_cast<float>(v.pos) / static_cast<float>(v.totalSamples);
                            float freq = v.f0 + (v.f1 - v.f0) * t;
                            // Smooth attack + exponential release envelope
                            float env = 1.0f;
                            if (t < 0.06f) env = t / 0.06f;
                            else env = std::pow(1.0f - (t - 0.06f) / 0.94f, 1.35f);

                            float s = 0.0f;
                            if (v.wave == 0) {
                                s = std::sin(v.phase);
                            } else if (v.wave == 1) {
                                float p = v.phase / kTwoPi;
                                p -= std::floor(p);
                                s = 4.0f * std::fabs(p - 0.5f) - 1.0f;
                            } else if (v.wave == 2) {
                                s = std::tanh(2.5f * std::sin(v.phase));
                            } else {
                                rng = rng * 1664525u + 1013904223u;
                                s = (static_cast<float>(rng >> 16) / 32768.0f) - 1.0f;
                            }
                            v.phase += kTwoPi * freq / static_cast<float>(kRate);
                            if (v.phase > kTwoPi) v.phase -= kTwoPi;
                            mix += s * v.amp * env;
                            ++v.pos;
                        }
                        if (mix > 0.95f) mix = 0.95f;
                        else if (mix < -0.95f) mix = -0.95f;
                        int16_t sample = static_cast<int16_t>(mix * 28000.0f);
                        buf[i * 2]     = sample;
                        buf[i * 2 + 1] = sample;
                    }
                    m_voices.erase(
                        std::remove_if(m_voices.begin(), m_voices.end(),
                                       [](const Voice &v) { return v.pos >= v.totalSamples; }),
                        m_voices.end());
                }
            }

            long wr = p_writei(pcm, buf, kChunk);
            if (wr < 0) {
                p_recover(pcm, static_cast<int>(wr), 1);
            }
        }

        p_close(pcm);
        ::dlclose(lib);
    }

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_muted{false};
    std::thread m_thread;
    std::mutex m_mtx;
    std::vector<Voice> m_voices;
};
