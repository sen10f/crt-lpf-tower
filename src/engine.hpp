#pragma once

#include "dsp.hpp"

namespace lpf {

// Hypnotic 4-chord ambient/dub progression in D minor:
// 0: Dm9   (D, F, A, C, E)
// 1: Bbmaj9(Bb, D, F, A, C)
// 2: Gm9   (G, Bb, D, F, A)
// 3: Am11  (A, C, E, G, D)
struct ChordVoicing {
    const char* name;
    float rootBassHz;  // Sub kick & drone fundamental (32..55 Hz)
    float fifthHz;     // Drone fifth
    std::array<float, 6> notesHz;
};

constexpr std::array<ChordVoicing, 4> kChords = {{
    {"DM9",   36.71f, 55.00f, {293.66f, 349.23f, 440.00f, 523.25f, 659.25f, 880.00f}},
    {"BBM9",  46.25f, 69.30f, {233.08f, 293.66f, 349.23f, 440.00f, 523.25f, 698.46f}},
    {"GM9",   49.00f, 73.42f, {196.00f, 293.66f, 349.23f, 440.00f, 587.33f, 783.99f}},
    {"AM11",  55.00f, 82.41f, {220.00f, 261.63f, 329.63f, 392.00f, 587.33f, 659.25f}},
}};

class SedimentEngine {
public:
    EngineParams params;

    // Default seed is fixed so --smoke stays reproducible
    explicit SedimentEngine(uint32_t seed = Rng{}.state) {
        currentSeed_ = (seed != 0) ? seed : 1u;
        rng_.state = currentSeed_;  // xorshift32 gets stuck at 0
        for (float& s : sediment_) s = 0.08f;
    }

    uint32_t seed() const { return currentSeed_; }

    void requestKick() {
        params.manualKickReq.fetch_add(1, std::memory_order_relaxed);
    }

    void requestReseed(uint32_t newSeed) {
        uint32_t s = (newSeed != 0) ? newSeed : 1u;
        params.reseedValue.store(s, std::memory_order_relaxed);
        params.reseedReq.fetch_add(1, std::memory_order_release);
    }

    // Called from SDL audio callback thread
    void processAudio(float* outStereo, int numFrames) {
        if (params.paused.load(std::memory_order_relaxed)) {
            for (int i = 0; i < numFrames * 2; ++i) outStereo[i] = 0.0f;
            return;
        }

        const float dt = 1.0f / static_cast<float>(kSampleRate);
        const float blockDt = static_cast<float>(numFrames) * dt;
        const float bpm = clampf(params.bpm.load(std::memory_order_relaxed), 60.0f, 160.0f);
        const float grav = clampf(params.gravity.load(std::memory_order_relaxed), 0.25f, 3.0f);
        const float dens = clampf(params.density.load(std::memory_order_relaxed), 0.0f, 3.0f);
        const float reso = clampf(params.resonance.load(std::memory_order_relaxed), 0.6f, 6.0f);
        const float wet = clampf(params.spaceMix.load(std::memory_order_relaxed), 0.0f, 0.85f);
        const float droneG = clampf(params.droneGain.load(std::memory_order_relaxed), 0.0f, 2.0f);
        const float kickG = clampf(params.kickGain.load(std::memory_order_relaxed), 0.0f, 1.8f);
        const float depthAmt = clampf(params.depthAmt.load(std::memory_order_relaxed), 0.0f, 1.8f);
        geom_.gap12 = clampf(params.gap12.load(std::memory_order_relaxed), 0.0f, 0.60f);
        geom_.gap23 = clampf(params.gap23.load(std::memory_order_relaxed), 0.0f, 0.60f);
        const float gain = params.muted.load(std::memory_order_relaxed)
                               ? 0.0f
                               : clampf(params.masterGain.load(std::memory_order_relaxed), 0.0f, 1.0f);

        if (params.reseedReq.exchange(0, std::memory_order_acquire) > 0) {
            uint32_t s = params.reseedValue.load(std::memory_order_relaxed);
            currentSeed_ = (s != 0) ? s : 1u;
            rng_.state = currentSeed_;
        }

        delay_.setBpm(bpm);
        stepPhysics(blockDt, bpm, grav, dens, kickG, depthAmt);

        const auto& chord = kChords[chordIdx_];
        std::array<float, 3> energySum{0.0f, 0.0f, 0.0f};
        float blockPeak = 0.0f;

        for (int n = 0; n < numFrames; ++n) {
            float topL = 0.0f, topR = 0.0f;
            float midL = 0.0f, midR = 0.0f;
            float botL = 0.0f, botR = 0.0f;
            float sendL = 0.0f, sendR = 0.0f;

            // Smooth chord bass frequency glide (zero zipper/click on chord change)
            droneFreq1_ += (chord.rootBassHz - droneFreq1_) * 0.00018f;
            droneFreq2_ += (chord.fifthHz - droneFreq2_) * 0.00018f;

            // Smooth sidechain ducking envelope driven by bottom kick
            float targetDuck = clampf(1.0f - kickImpact_ * 0.58f, 0.35f, 1.0f);
            duckEnv_ += (targetDuck - duckEnv_) * (targetDuck < duckEnv_ ? 0.015f : 0.00035f);

            // 1. Synthesize each falling/sedimenting sonic grain
            for (auto& g : grains_) {
                if (!g.active) continue;

                // Soft attack + gentle tail envelope (eliminates harsh clicks)
                float atk = clampf(g.age / 0.014f, 0.0f, 1.0f);
                float rel = clampf((g.life - g.age) / 0.45f, 0.0f, 1.0f);
                float env = atk * atk * rel;

                if (g.vapor) {
                    // Ethereal airy shimmer rising back to top CRT
                    float hiss = (rng_.next01() * 2.0f - 1.0f) * g.energy * env * 0.018f;
                    float hp = 0.0f;
                    g.filter.process(hiss, 3800.0f, 0.8f, kSampleRate, nullptr, &hp);
                    if (g.y < geom_.crt2Top()) {
                        topL += hp;
                        topR += hp;
                    } else if (g.y < geom_.crt3Top()) {
                        midL += hp * 0.5f;
                        midR += hp * 0.5f;
                    }
                    continue;
                }

                // Altitude-coupled pitch & LPF glide across physical stacked tower height
                float depth = clampf(g.y / geom_.totalHeight(), 0.0f, 1.0f);
                float pitchDrop = std::pow(0.5f, depth * depth);
                float instFreq = clampf(g.baseFreq * pitchDrop, 44.0f, 6000.0f);

                g.phase += kTwoPi * instFreq * dt;
                if (g.phase > kTwoPi) g.phase -= kTwoPi;

                g.phaseDetune += kTwoPi * (instFreq * 1.0038f) * dt;
                if (g.phaseDetune > kTwoPi) g.phaseDetune -= kTwoPi;

                g.modPhase += kTwoPi * instFreq * g.modRatio * dt;
                if (g.modPhase > kTwoPi) g.modPhase -= kTwoPi;

                float bellDecay = std::exp(-g.age * 1.8f);
                float fmIndex = (1.0f - depth) * (0.45f + 1.65f * bellDecay);
                float oscL = std::sin(g.phase + fmIndex * std::sin(g.modPhase));
                float oscR = std::sin(g.phaseDetune + fmIndex * std::sin(g.modPhase));

                float tri = (2.0f / kPi) * std::asin(std::sin(g.phase * 2.0f));
                float shimmer = tri * (1.0f - depth) * (1.0f - depth) * g.shimmerAmt;
                float rawL = (oscL + shimmer) * g.energy * env * 0.21f;
                float rawR = (oscR + shimmer) * g.energy * env * 0.21f;

                // Auditory depth cues linked to grain Z (0=near/dry/bright, 1=far/wet/air-absorbed)
                float dist = clampf(0.5f + (g.z - 0.5f) * depthAmt, 0.0f, 1.0f);
                float distGain = clampf(1.22f - dist * 0.60f, 0.45f, 1.30f);
                float airAbsorb = clampf(1.0f - dist * 0.40f * std::min(1.0f, depthAmt), 0.45f, 1.0f);

                g.cutoffHz = 10000.0f * std::pow(0.014f, depth) * airAbsorb;
                float midCenterY = geom_.crt2Top() + 0.48f;
                float midBell = std::exp(-std::pow((g.y - midCenterY) / 0.55f, 2.0f));
                float localQ = 0.8f + (reso - 0.8f) * midBell;

                float bandOut = 0.0f;
                float lpMono = g.filter.process((rawL + rawR) * 0.5f, g.cutoffHz, localQ,
                                                kSampleRate, &bandOut, nullptr);
                float stereoDiff = (rawL - rawR) * 0.45f * (1.0f - depth * 0.7f) * (1.0f - dist * 0.45f);
                float sigL = (lpMono + bandOut * midBell * 0.22f + stereoDiff) * distGain;
                float sigR = (lpMono + bandOut * midBell * 0.22f - stereoDiff) * distGain;

                // Near grains pan wider; far grains narrow toward center
                float effPan = g.pan * (1.0f - dist * 0.42f * std::min(1.0f, depthAmt));
                float pL = 0.5f * (1.0f - effPan * 0.48f);
                float pR = 0.5f * (1.0f + effPan * 0.48f);
                float sL = sigL * pL;
                float sR = sigR * pR;

                // Far grains send more energy to delay/reverb space (authentic distance perspective)
                float depthSend = 0.55f + dist * 0.90f;
                float sendAmt = (1.0f - depth * 0.75f) * 0.72f * depthSend;
                sendL += sL * sendAmt;
                sendR += sR * sendAmt;

                // Route to 3 vertical CRT audio zones using physical CRT positions
                float wTop = clampf((geom_.crt1Bot() + 0.22f) - g.y, 0.0f, 1.0f);
                float wBot = clampf(g.y - (geom_.crt3Top() - 0.22f), 0.0f, 1.0f);
                float wMid = clampf(1.0f - std::abs(g.y - (geom_.crt2Top() + 0.5f)) * 1.32f, 0.0f, 1.0f);

                topL += sL * wTop;
                topR += sR * wTop;
                midL += sL * wMid;
                midR += sR * wMid;
                botL += sL * wBot;
                botR += sR * wBot;
            }

            // 2. Warm harmonic bottom drone pad (follows chord root + fifth, breathes with kick)
            dronePhase1_ += kTwoPi * droneFreq1_ * dt;
            dronePhase2_ += kTwoPi * droneFreq2_ * dt;
            dronePhase3_ += kTwoPi * (droneFreq1_ * 2.002f) * dt;
            if (dronePhase1_ > kTwoPi) dronePhase1_ -= kTwoPi;
            if (dronePhase2_ > kTwoPi) dronePhase2_ -= kTwoPi;
            if (dronePhase3_ > kTwoPi) dronePhase3_ -= kTwoPi;

            float droneRaw = std::sin(dronePhase1_) * 0.62f +
                             std::sin(dronePhase2_) * 0.34f +
                             std::sin(dronePhase3_) * 0.22f;
            float droneCut = 75.0f + pressure_ * 170.0f + kickImpact_ * 90.0f;
            float droneSig = bottomDroneFilter_.process(droneRaw, droneCut, 1.15f, kSampleRate);
            float droneAmt = (0.09f + pressure_ * 0.20f) * droneG * duckEnv_;
            botL += droneSig * droneAmt;
            botR += droneSig * droneAmt;

            // 3. Stereo ping-pong dub delay + lush dark reverb (ducked subtly by kick)
            float dlyL = 0.0f, dlyR = 0.0f;
            delay_.process(sendL, sendR, dlyL, dlyR, 0.48f, 0.26f);

            float revL = 0.0f, revR = 0.0f;
            reverb_.process(sendL * 0.55f + dlyL * 0.45f,
                            sendR * 0.55f + dlyR * 0.45f,
                            revL, revR);

            float spaceL = (dlyL * 0.62f + revL * 0.72f) * wet * duckEnv_;
            float spaceR = (dlyR * 0.62f + revR * 0.72f) * wet * duckEnv_;

            midL += spaceL * 0.65f;
            midR += spaceR * 0.65f;

            // 4. Deep sub-kick (tuned to chord root)
            float kickSig = kick_.nextSample(kSampleRate) * 0.68f * kickG;
            botL += kickSig;
            botR += kickSig;

            // 5. Capture per-CRT scope waveforms
            float sTop = softClip((topL + topR) * 1.05f);
            float sMid = softClip((midL + midR) * 0.95f);
            float sBot = softClip((botL + botR) * 0.90f);

            scopeBuf_[0][scopeWrite_] = sTop;
            scopeBuf_[1][scopeWrite_] = sMid;
            scopeBuf_[2][scopeWrite_] = sBot;
            scopeWrite_ = (scopeWrite_ + 1) % kScopeSize;

            energySum[0] += sTop * sTop;
            energySum[1] += sMid * sMid;
            energySum[2] += sBot * sBot;

            // Gentle master glue saturation
            float mixL = softClip((topL + midL + botL) * 0.92f) * gain;
            float mixR = softClip((topR + midR + botR) * 0.92f) * gain;

            outStereo[n * 2] = mixL;
            outStereo[n * 2 + 1] = mixR;
            blockPeak = std::max(blockPeak, std::max(std::abs(mixL), std::abs(mixR)));
        }

        masterPeak_ = masterPeak_ * 0.70f + blockPeak * 0.30f;

        for (int z = 0; z < 3; ++z) {
            float r = std::sqrt(energySum[z] / static_cast<float>(numFrames));
            rms_[z] = rms_[z] * 0.72f + r * 0.28f;
        }

        publishSnapshot();
    }

    void copySnapshot(RenderSnapshot& dst) {
        std::lock_guard<std::mutex> lk(snapMutex_);
        dst = snapshot_;
    }

private:
    void spawnGrain(float xHint = -1.0f, float energyScale = 1.0f) {
        const auto& chord = kChords[chordIdx_];
        for (auto& g : grains_) {
            if (!g.active) {
                g.active = true;
                g.vapor = false;
                g.x = (xHint >= 0.0f) ? clampf(xHint, 0.08f, 0.92f) : rng_.nextRange(0.10f, 0.90f);
                g.y = 0.02f;
                g.z = rng_.nextRange(0.05f, 0.95f);
                g.vx = rng_.nextRange(-0.03f, 0.03f);
                g.vy = rng_.nextRange(0.28f, 0.48f);
                g.vz = rng_.nextRange(-0.04f, 0.04f);
                g.orbitPhase = rng_.nextRange(0.0f, kTwoPi);
                g.orbitSpeed = (rng_.next01() < 0.5f ? 1.0f : -1.0f) * rng_.nextRange(1.5f, 2.8f);
                g.age = 0.0f;
                g.life = rng_.nextRange(5.8f, 9.2f);
                g.energy = rng_.nextRange(0.68f, 1.0f) * energyScale;
                g.size = rng_.nextRange(0.85f, 1.4f);

                // Select harmonious chord tone (octave 1x or 2x for glassy crystalline top)
                int noteIdx = static_cast<int>(rng_.nextU32() % chord.notesHz.size());
                float oct = (rng_.next01() < 0.55f) ? 2.0f : 1.0f;
                g.baseFreq = chord.notesHz[noteIdx] * oct * rng_.nextRange(0.9985f, 1.0015f);
                g.phase = 0.0f;
                g.phaseDetune = rng_.nextRange(0.0f, kTwoPi);
                g.modPhase = 0.0f;
                // Integer harmonic ratios (1.0 or 2.0) sound lush & musical instead of clangorous
                g.modRatio = (rng_.next01() < 0.65f) ? 2.0f : 1.0f;
                g.shimmerAmt = rng_.nextRange(0.10f, 0.26f);
                g.cutoffHz = 10000.0f;
                g.pan = (g.x - 0.5f) * 1.45f;
                g.filter.reset();
                flash_[0] = std::max(flash_[0], 0.22f);
                return;
            }
        }
    }

    void spawnVapor(float x, float y) {
        for (auto& g : grains_) {
            if (!g.active) {
                g.active = true;
                g.vapor = true;
                g.x = clampf(x + rng_.nextRange(-0.06f, 0.06f), 0.06f, 0.94f);
                g.y = y;
                g.z = rng_.nextRange(0.15f, 0.90f);
                g.vx = rng_.nextRange(-0.07f, 0.07f);
                g.vy = -rng_.nextRange(0.55f, 1.1f);
                g.vz = rng_.nextRange(-0.08f, 0.08f);
                g.age = 0.0f;
                g.life = rng_.nextRange(2.4f, 4.0f);
                g.energy = rng_.nextRange(0.4f, 0.75f);
                g.size = rng_.nextRange(0.5f, 1.0f);
                g.filter.reset();
                return;
            }
        }
    }

    void triggerBottomKick(float strength) {
        kick_.trigger(strength, kChords[chordIdx_].rootBassHz);
        kickImpact_ = clampf(strength, 0.55f, 1.35f);
        flash_[2] = std::max(flash_[2], 0.92f * strength);

        int vaporCount = 0;
        for (int i = 0; i < kSedimentBins; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(kSedimentBins - 1);
            float centerBoost = 1.0f - 0.55f * std::abs(u - 0.5f);
            float impulse = (0.92f + rng_.nextRange(-0.22f, 0.30f)) * strength * centerBoost;
            sedimentVel_[i] += impulse;

            float released = sediment_[i] * (0.28f * strength);
            sediment_[i] = std::max(0.05f, sediment_[i] - released);
            if (vaporCount < 6 && rng_.next01() < 0.20f) {
                spawnVapor(u, geom_.crt3Bot() - 0.12f - sediment_[i] * 0.45f);
                ++vaporCount;
            }
        }

        for (auto& g : grains_) {
            if (g.active && !g.vapor && g.y > geom_.crt3Top() + 0.05f) {
                g.vy -= rng_.nextRange(0.32f, 0.68f) * strength;
                g.vx += rng_.nextRange(-0.15f, 0.15f);
                g.energy = std::min(1.05f, g.energy + 0.22f);
            }
        }
    }

    void stepPhysics(float dt, float bpm, float grav, float dens, float kickG, float depthAmt) {
        simTime_ += dt;

        // 16th-note groove clock driven by live BPM
        const float sixteenthSec = 15.0f / clampf(bpm, 60.0f, 160.0f);
        stepAccum_ += dt;
        while (stepAccum_ >= sixteenthSec) {
            stepAccum_ -= sixteenthSec;
            int stepInBar = static_cast<int>(stepIndex_ % 16);

            // Advance chord every 4 bars (64 sixteenth steps = 8 seconds)
            if (stepIndex_ > 0 && (stepIndex_ % 64 == 0)) {
                chordIdx_ = (chordIdx_ + 1) % static_cast<int>(kChords.size());
            }

            // Musical syncopated trigger pattern (dub techno / minimal polyrhythm)
            static constexpr std::array<float, 16> kStepProb = {
                0.95f, 0.12f, 0.38f, 0.72f,
                0.28f, 0.15f, 0.80f, 0.22f,
                0.88f, 0.18f, 0.45f, 0.25f,
                0.78f, 0.20f, 0.62f, 0.16f
            };
            float prob = clampf(kStepProb[stepInBar] * dens * 0.78f, 0.0f, 1.0f);
            if (rng_.next01() < prob) {
                bool accent = (stepInBar == 0 || stepInBar == 6 || stepInBar == 12);
                spawnGrain(-1.0f, accent ? 1.0f : 0.68f);
            }

            // Steady hypnotic dub kick on beat 1 (and beat 3 when bottom sediment pressure builds)
            bool barDownbeat = (stepInBar == 0);
            bool halfBeatKick = (stepInBar == 8 && pressure_ > 0.42f);
            bool syncoKick = (stepInBar == 14 && pressure_ > 0.72f);
            if (kickG > 0.01f &&
                ((barDownbeat && (stepIndex_ % 32 == 0 || pressure_ > 0.25f)) ||
                 halfBeatKick || syncoKick)) {
                triggerBottomKick(barDownbeat ? (0.85f + pressure_ * 0.35f) : 0.72f);
            }

            ++stepIndex_;
        }

        // Manual kick request (immediate)
        int manualKicks = params.manualKickReq.exchange(0, std::memory_order_relaxed);
        if (manualKicks > 0) {
            triggerBottomKick(1.12f);
        }

        for (float& f : flash_) f = std::max(0.0f, f - dt * 2.8f);
        kickImpact_ = std::max(0.0f, kickImpact_ - dt * 2.5f);

        // Step grains across 3 vertical physical/acoustic media
        for (auto& g : grains_) {
            if (!g.active) continue;
            g.age += dt;
            if (g.age >= g.life || g.energy < 0.012f) {
                g.active = false;
                continue;
            }

            if (g.vapor) {
                float pSpeed = clampf(1.0f + (0.5f - g.z) * 0.55f * depthAmt, 0.5f, 1.6f);
                g.x += g.vx * dt;
                g.y += g.vy * pSpeed * dt;
                g.z = clampf(g.z + g.vz * dt * depthAmt, 0.06f, 0.95f);
                g.vx += std::sin(simTime_ * 3.0f + g.y * 5.0f) * 0.12f * dt;
                g.energy *= std::exp(-dt * 0.55f);
                if (g.x < 0.05f) { g.x = 0.05f; g.vx = std::abs(g.vx); }
                if (g.x > 0.95f) { g.x = 0.95f; g.vx = -std::abs(g.vx); }
                if (g.y <= 0.04f) {
                    float rx = g.x;
                    g.active = false;
                    spawnGrain(rx, 0.88f);
                }
                continue;
            }

            float prevY = g.y;

            if (g.y < geom_.crt2Top()) {
                g.vy += 0.62f * grav * dt;
                g.vy = clampf(g.vy, -0.5f, 1.15f * grav);
                g.energy *= std::exp(-dt * 0.08f);
            } else if (g.y < geom_.crt3Top()) {
                // Mid CRT: 3D helical spiral orbit in (x, z) while sinking through viscous LPF
                g.vy += 0.24f * grav * dt;
                g.vy *= std::exp(-dt * 1.15f);
                g.orbitPhase += g.orbitSpeed * dt;
                g.vx += std::cos(g.orbitPhase) * 0.26f * dt;
                g.vz += std::sin(g.orbitPhase) * 0.62f * dt;
                g.vx *= std::exp(-dt * 1.6f);
                g.vz *= std::exp(-dt * 1.5f);
                g.energy *= std::exp(-dt * 0.09f);
            } else {
                g.vy += 0.14f * grav * dt;
                g.vy *= std::exp(-dt * 2.3f);
                g.vx *= std::exp(-dt * 2.5f);
                g.vz *= std::exp(-dt * 2.4f);
                g.energy *= std::exp(-dt * 0.16f);
            }

            // Parallax vertical velocity: near grains fall faster, distant grains drift slower
            float parallax = clampf(1.0f + (0.5f - g.z) * 0.72f * depthAmt, 0.45f, 1.70f);
            g.x += g.vx * dt;
            g.y += g.vy * parallax * dt;
            g.z = clampf(g.z + g.vz * dt * depthAmt, 0.03f, 0.97f);
            g.pan = (g.x - 0.5f) * 1.45f;

            if (g.x < 0.05f) { g.x = 0.05f; g.vx = std::abs(g.vx) * 0.7f; }
            if (g.x > 0.95f) { g.x = 0.95f; g.vx = -std::abs(g.vx) * 0.7f; }

            if (prevY < geom_.crt2Top() && g.y >= geom_.crt2Top()) flash_[1] = std::max(flash_[1], 0.22f);
            if (prevY < geom_.crt3Top() && g.y >= geom_.crt3Top()) flash_[2] = std::max(flash_[2], 0.25f);

            int bin = clampBin(static_cast<int>(g.x * (kSedimentBins - 1)));
            float surfaceY = geom_.crt3Bot() - 0.03f - sediment_[bin] * 0.58f;
            if (g.y >= surfaceY) {
                float deposit = g.energy * 0.065f;
                for (int k = -2; k <= 2; ++k) {
                    int b = clampBin(bin + k);
                    float w = (k == 0) ? 0.45f : (std::abs(k) == 1 ? 0.22f : 0.055f);
                    sediment_[b] = std::min(0.95f, sediment_[b] + deposit * w);
                    sedimentVel_[b] -= deposit * w * 0.35f;
                }
                g.active = false;
            }
        }

        // Shallow-water viscous wave for bottom sediment layer
        std::array<float, kSedimentBins> nextSed = sediment_;
        float sumSed = 0.0f;
        for (int i = 0; i < kSedimentBins; ++i) {
            float left = sediment_[i > 0 ? i - 1 : i];
            float right = sediment_[i < kSedimentBins - 1 ? i + 1 : i];
            float lap = (left + right - 2.0f * sediment_[i]);

            sedimentVel_[i] += lap * 24.0f * dt;
            sedimentVel_[i] -= (sediment_[i] - 0.14f) * 0.35f * dt;
            sedimentVel_[i] *= std::exp(-dt * 2.8f);

            nextSed[i] = clampf(sediment_[i] + sedimentVel_[i] * dt, 0.04f, 0.96f);
            sumSed += nextSed[i];
        }
        sediment_ = nextSed;
        pressure_ = clampf((sumSed / static_cast<float>(kSedimentBins) - 0.08f) / 0.42f, 0.0f, 1.0f);
    }

    static int clampBin(int idx) {
        return idx < 0 ? 0 : (idx >= kSedimentBins ? kSedimentBins - 1 : idx);
    }

    void publishSnapshot() {
        std::lock_guard<std::mutex> lk(snapMutex_);
        for (int z = 0; z < 3; ++z) {
            for (int i = 0; i < kScopeSize; ++i) {
                snapshot_.scope[z][i] = scopeBuf_[z][(scopeWrite_ + i) % kScopeSize];
            }
            snapshot_.rms[z] = rms_[z];
            snapshot_.flash[z] = flash_[z];
        }
        int activeCnt = 0;
        int fallingCnt = 0;
        int vaporCnt = 0;
        float cutoffSum = 0.0f;
        for (int i = 0; i < kMaxGrains; ++i) {
            const auto& g = grains_[i];
            auto& vg = snapshot_.grains[i];
            vg.active = g.active;
            vg.vapor = g.vapor;
            vg.x = g.x;
            vg.y = g.y;
            vg.z = g.z;
            vg.vy = g.vy;
            vg.energy = g.energy;
            vg.cutoffNorm = clampf(1.0f - g.y / geom_.totalHeight(), 0.0f, 1.0f);
            vg.size = g.size;
            if (g.active) {
                ++activeCnt;
                if (g.vapor) {
                    ++vaporCnt;
                } else {
                    ++fallingCnt;
                    cutoffSum += g.cutoffHz;
                }
            }
        }
        float sedSum = 0.0f;
        float sedMax = 0.0f;
        for (float s : sediment_) {
            sedSum += s;
            if (s > sedMax) sedMax = s;
        }
        snapshot_.sediment = sediment_;
        snapshot_.sedimentVel = sedimentVel_;
        snapshot_.geom = geom_;
        snapshot_.kickImpact = kickImpact_;
        snapshot_.pressure = pressure_;
        snapshot_.simTime = simTime_;
        snapshot_.masterPeak = masterPeak_;
        snapshot_.avgCutoffHz = (fallingCnt > 0) ? (cutoffSum / static_cast<float>(fallingCnt)) : 1200.0f;
        snapshot_.droneFreqHz = droneFreq1_;
        snapshot_.duckEnv = duckEnv_;
        snapshot_.sedimentAvg = sedSum / static_cast<float>(kSedimentBins);
        snapshot_.sedimentMax = sedMax;
        snapshot_.seed = currentSeed_;
        snapshot_.stepIndex = stepIndex_;
        snapshot_.activeGrains = activeCnt;
        snapshot_.fallingGrains = fallingCnt;
        snapshot_.vaporGrains = vaporCnt;
        snapshot_.chordIndex = chordIdx_;
    }

    Rng rng_;
    uint32_t currentSeed_ = Rng{}.state;
    std::array<Grain, kMaxGrains> grains_{};
    std::array<float, kSedimentBins> sediment_{};
    std::array<float, kSedimentBins> sedimentVel_{};
    SubKick kick_;
    SvfFilter bottomDroneFilter_;
    DubDelay delay_;
    AmbientReverb reverb_;

    std::array<std::array<float, kScopeSize>, 3> scopeBuf_{};
    int scopeWrite_ = 0;
    std::array<float, 3> rms_{0.0f, 0.0f, 0.0f};
    std::array<float, 3> flash_{0.0f, 0.0f, 0.0f};

    float dronePhase1_ = 0.0f;
    float dronePhase2_ = 0.0f;
    float dronePhase3_ = 0.0f;
    float droneFreq1_ = kChords[0].rootBassHz;
    float droneFreq2_ = kChords[0].fifthHz;
    float duckEnv_ = 1.0f;
    float stepAccum_ = 0.0f;
    float kickImpact_ = 0.0f;
    float pressure_ = 0.0f;
    float masterPeak_ = 0.0f;
    float simTime_ = 0.0f;
    uint32_t stepIndex_ = 0;
    int chordIdx_ = 0;

    TowerGeometry geom_{};
    std::mutex snapMutex_;
    RenderSnapshot snapshot_;
};

}  // namespace lpf
