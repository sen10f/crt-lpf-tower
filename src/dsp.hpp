#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace lpf {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr int kSampleRate = 48000;
constexpr int kScopeSize = 512;
constexpr int kMaxGrains = 44;
constexpr int kSedimentBins = 64;
constexpr float kWorldHeight = 3.0f;  // 0..1 Top, 1..2 Mid, 2..3 Bottom
constexpr float kBezelHalf = 0.055f;  // Physical bezel gap around y=1.0 and y=2.0

inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float softClip(float x) {
    if (!std::isfinite(x)) return 0.0f;
    return std::tanh(x);
}

// Fast deterministic PRNG (xorshift32) for audio-thread safety
struct Rng {
    uint32_t state = 0x5EED1234u;
    uint32_t nextU32() {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }
    float next01() { return (nextU32() >> 8) * (1.0f / 16777216.0f); }
    float nextRange(float a, float b) { return a + (b - a) * next01(); }
};

// Cytomic / TPT 2-pole State Variable Filter (stable under fast modulation)
struct SvfFilter {
    float ic1eq = 0.0f;
    float ic2eq = 0.0f;

    void reset() {
        ic1eq = 0.0f;
        ic2eq = 0.0f;
    }

    float process(float v0, float cutoffHz, float q, float sr,
                  float* outBand = nullptr, float* outHigh = nullptr) {
        float fc = clampf(cutoffHz, 22.0f, sr * 0.42f);
        float qq = clampf(q, 0.55f, 8.0f);
        float g = std::tan(kPi * fc / sr);
        float k = 1.0f / qq;
        float a1 = 1.0f / (1.0f + g * (g + k));
        float a2 = g * a1;
        float a3 = g * a2;

        float v3 = v0 - ic2eq;
        float v1 = a1 * ic1eq + a2 * v3;
        float v2 = ic2eq + a2 * ic1eq + a3 * v3;
        ic1eq = 2.0f * v1 - ic1eq;
        ic2eq = 2.0f * v2 - ic2eq;

        if (!std::isfinite(ic1eq) || !std::isfinite(ic2eq)) {
            reset();
            return 0.0f;
        }
        if (outBand) *outBand = v1;
        if (outHigh) *outHigh = v0 - k * v1 - v2;
        return v2;
    }
};

// Warm ping-pong dub delay with LPF damping inside feedback loop
// (Echoes literally sink downward in frequency, matching the LPF-sediment concept)
class DubDelay {
public:
    DubDelay() {
        int maxSamps = kSampleRate * 2;
        bufL_.assign(maxSamps, 0.0f);
        bufR_.assign(maxSamps, 0.0f);
        delayL_ = static_cast<int>(kSampleRate * 0.375f);  // Dotted-8th feel at ~120bpm
        delayR_ = static_cast<int>(kSampleRate * 0.500f);  // Quarter note stereo offset
    }

    void setBpm(float bpm) {
        float b = clampf(bpm, 60.0f, 160.0f);
        float quarterSec = 60.0f / b;
        const int maxDelay = static_cast<int>(bufL_.size()) - 2;
        delayL_ = std::max(64, std::min(maxDelay, static_cast<int>(kSampleRate * quarterSec * 0.75f)));
        delayR_ = std::max(64, std::min(maxDelay, static_cast<int>(kSampleRate * quarterSec * 1.00f)));
    }

    void process(float inL, float inR, float& outL, float& outR,
                 float feedback = 0.46f, float damp = 0.24f) {
        const int sz = static_cast<int>(bufL_.size());
        int rL = (writeIdx_ - delayL_ + sz) % sz;
        int rR = (writeIdx_ - delayR_ + sz) % sz;

        float tapL = bufL_[rL];
        float tapR = bufR_[rR];

        // 1-pole LP damping in feedback path so repeats become darker & warmer
        lpL_ += damp * (tapL - lpL_);
        lpR_ += damp * (tapR - lpR_);

        float fb = clampf(feedback, 0.0f, 0.72f);
        // Ping-pong cross-feed
        bufL_[writeIdx_] = softClip(inL + lpR_ * fb);
        bufR_[writeIdx_] = softClip(inR + lpL_ * fb);
        writeIdx_ = (writeIdx_ + 1) % sz;

        outL = lpL_;
        outR = lpR_;
    }

private:
    std::vector<float> bufL_;
    std::vector<float> bufR_;
    int writeIdx_ = 0;
    int delayL_ = 18000;
    int delayR_ = 24000;
    float lpL_ = 0.0f;
    float lpR_ = 0.0f;
};

// Lush, dark algorithmic stereo reverb (4 damped comb + 2 allpass diffusers)
class AmbientReverb {
public:
    AmbientReverb() {
        // Prime-ish lengths at 48kHz for smooth, metallic-free tail
        const int combLenL[4] = {1687, 1993, 2347, 2719};
        const int combLenR[4] = {1721, 2029, 2383, 2753};
        const int apLenL[2] = {347, 113};
        const int apLenR[2] = {373, 131};

        for (int i = 0; i < 4; ++i) {
            combL_[i].buf.assign(combLenL[i], 0.0f);
            combR_[i].buf.assign(combLenR[i], 0.0f);
        }
        for (int i = 0; i < 2; ++i) {
            apL_[i].buf.assign(apLenL[i], 0.0f);
            apR_[i].buf.assign(apLenR[i], 0.0f);
        }
    }

    void process(float inL, float inR, float& outL, float& outR) {
        float monoIn = (inL + inR) * 0.5f;
        float sumL = 0.0f;
        float sumR = 0.0f;
        const float fb = 0.80f;
        const float damp = 0.36f;

        for (int i = 0; i < 4; ++i) {
            sumL += combL_[i].process(inL * 0.65f + monoIn * 0.35f, fb, damp);
            sumR += combR_[i].process(inR * 0.65f + monoIn * 0.35f, fb, damp);
        }
        sumL *= 0.25f;
        sumR *= 0.25f;

        for (int i = 0; i < 2; ++i) {
            sumL = apL_[i].process(sumL, 0.5f);
            sumR = apR_[i].process(sumR, 0.5f);
        }
        outL = sumL;
        outR = sumR;
    }

private:
    struct Comb {
        std::vector<float> buf;
        int idx = 0;
        float lp = 0.0f;
        float process(float x, float fb, float damp) {
            float y = buf[idx];
            lp = y * (1.0f - damp) + lp * damp;
            buf[idx] = x + lp * fb;
            idx = (idx + 1) % static_cast<int>(buf.size());
            return y;
        }
    };
    struct Allpass {
        std::vector<float> buf;
        int idx = 0;
        float process(float x, float g) {
            float b = buf[idx];
            float y = -x + b;
            buf[idx] = x + b * g;
            idx = (idx + 1) % static_cast<int>(buf.size());
            return y;
        }
    };
    std::array<Comb, 4> combL_{};
    std::array<Comb, 4> combR_{};
    std::array<Allpass, 2> apL_{};
    std::array<Allpass, 2> apR_{};
};

struct Grain {
    bool active = false;
    bool vapor = false;
    float x = 0.5f;
    float y = 0.0f;
    float z = 0.5f;   // Depth: 0.0 = near glass, 1.0 = deep background
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    float orbitPhase = 0.0f;
    float orbitSpeed = 0.0f;
    float age = 0.0f;
    float life = 6.0f;
    float energy = 0.0f;
    float size = 1.0f;

    // Synthesis state
    float baseFreq = 1100.0f;
    float phase = 0.0f;
    float phaseDetune = 0.0f;  // Slight chorus detuned twin oscillator
    float modPhase = 0.0f;
    float modRatio = 2.0f;
    float shimmerAmt = 0.12f;
    float cutoffHz = 9000.0f;
    float pan = 0.0f;
    SvfFilter filter;
};

struct SubKick {
    bool active = false;
    float phase = 0.0f;
    float env = 0.0f;
    float time = 0.0f;
    float power = 1.0f;
    float rootHz = 36.71f;  // D1 default, follows chord root

    void trigger(float p = 1.0f, float root = 36.71f) {
        active = true;
        phase = 0.0f;
        time = 0.0f;
        env = 1.0f;
        power = clampf(p, 0.35f, 1.35f);
        rootHz = clampf(root, 32.0f, 55.0f);
    }

    float nextSample(float sr) {
        if (!active) return 0.0f;
        float dt = 1.0f / sr;
        time += dt;
        // Deep, round dub-techno 808 sweep (no harsh click)
        float attack = clampf(time / 0.004f, 0.0f, 1.0f);
        float freq = rootHz + 82.0f * std::exp(-time * 24.0f);
        phase += kTwoPi * freq * dt;
        if (phase > kTwoPi) phase -= kTwoPi;

        env = std::exp(-time * 3.4f);
        float body = std::sin(phase) * env;
        float warmHarm = std::sin(phase * 2.0f) * std::exp(-time * 14.0f) * 0.22f;

        if (env < 0.0008f) {
            active = false;
            return 0.0f;
        }
        return softClip((body + warmHarm) * attack * 1.25f) * power;
    }
};

struct VisualGrain {
    bool active = false;
    bool vapor = false;
    float x = 0.5f;
    float y = 0.0f;
    float z = 0.5f;  // Depth: 0.0 = near, 1.0 = far
    float vy = 0.0f;
    float energy = 0.0f;
    float cutoffNorm = 1.0f;
    float size = 1.0f;
};

struct TowerGeometry {
    float gap12 = 0.12f;  // Physical bezel height between CRT1 and CRT2 (ratio of 1 CRT height)
    float gap23 = 0.12f;  // Physical bezel height between CRT2 and CRT3 (ratio of 1 CRT height)

    float crt1Top() const { return 0.0f; }
    float crt1Bot() const { return 1.0f; }
    float crt2Top() const { return 1.0f + gap12; }
    float crt2Bot() const { return 2.0f + gap12; }
    float crt3Top() const { return 2.0f + gap12 + gap23; }
    float crt3Bot() const { return 3.0f + gap12 + gap23; }
    float totalHeight() const { return 3.0f + gap12 + gap23; }

    // Maps world y to visible CRT zone (0..2) and local y (0..1); false inside physical bezel gap
    bool mapWorldY(float y, int& outZone, float& outLocalY) const {
        if (y >= crt1Top() && y < crt1Bot()) {
            outZone = 0;
            outLocalY = y - crt1Top();
            return true;
        }
        if (y >= crt2Top() && y < crt2Bot()) {
            outZone = 1;
            outLocalY = y - crt2Top();
            return true;
        }
        if (y >= crt3Top() && y <= crt3Bot()) {
            outZone = 2;
            outLocalY = y - crt3Top();
            return true;
        }
        return false;
    }
};

struct RenderSnapshot {
    std::array<std::array<float, kScopeSize>, 3> scope{};
    std::array<float, 3> rms{};
    std::array<float, 3> flash{};
    std::array<VisualGrain, kMaxGrains> grains{};
    std::array<float, kSedimentBins> sediment{};
    std::array<float, kSedimentBins> sedimentVel{};
    TowerGeometry geom{};
    float kickImpact = 0.0f;
    float pressure = 0.0f;
    float simTime = 0.0f;
    float masterPeak = 0.0f;
    float avgCutoffHz = 1200.0f;
    float droneFreqHz = 36.71f;
    float duckEnv = 1.0f;
    float sedimentAvg = 0.08f;
    float sedimentMax = 0.08f;
    uint32_t seed = 0;
    uint32_t stepIndex = 0;
    int activeGrains = 0;
    int fallingGrains = 0;
    int vaporGrains = 0;
    int chordIndex = 0;
};

struct EngineParams {
    std::atomic<float> bpm{120.0f};        // 60 .. 160
    std::atomic<float> gravity{1.0f};      // 0.3 .. 2.5
    std::atomic<float> density{1.0f};      // 0.0 .. 2.5
    std::atomic<float> resonance{2.1f};    // 0.7 .. 5.5
    std::atomic<float> spaceMix{0.42f};    // 0.0 .. 0.85 (Dub delay + Reverb wet)
    std::atomic<float> droneGain{1.0f};    // 0.0 .. 2.0
    std::atomic<float> kickGain{1.0f};     // 0.0 .. 1.8
    std::atomic<float> masterGain{0.82f};  // 0.0 .. 1.0
    std::atomic<float> gap12{0.12f};       // 0.0 .. 0.60
    std::atomic<float> gap23{0.12f};       // 0.0 .. 0.60
    std::atomic<float> depthAmt{1.0f};     // 0.0 .. 1.8 (3D parallax, spiral, audio distance)
    std::atomic<bool> muted{false};
    std::atomic<bool> paused{false};
    std::atomic<int> manualKickReq{0};
    std::atomic<uint32_t> reseedValue{0};
    std::atomic<int> reseedReq{0};
};

}  // namespace lpf
