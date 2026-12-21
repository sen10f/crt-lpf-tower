#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "dsp.hpp"
#include "params.hpp"

namespace lpf {

constexpr int kCrtW = 320;
constexpr int kCrtH = 240;

class MonochromeCrtRenderer {
public:
    bool scanlinePreview = true;  // Toggle OFF ('S') when outputting to real CRT
    bool alignmentGrid = false;   // Toggle ('L' or panel [ALIGN]) for 3-CRT physical alignment
    float scopeGain = 1.0f;
    float grainGain = 1.0f;
    float grainSize = 1.0f;
    float sedimentGain = 1.0f;
    float shockGain = 1.0f;
    float invertAmt = 1.0f;
    int invertMode = 0;  // 0=Overlap, 1=Solarize, 2=Overlap+KickInvert
    float depthAmt = 1.0f;
    std::array<float, 3> trailScales = {1.0f, 1.0f, 1.0f};
    std::array<float, 3> crtGain = {1.0f, 1.0f, 1.0f};
    float gamma = 1.0f;

    void applyParams(const ControlState& st) {
        scopeGain = st.get(ParamId::ScopeGain);
        grainGain = st.get(ParamId::GrainGain);
        grainSize = st.get(ParamId::GrainSize);
        sedimentGain = st.get(ParamId::SedimentGain);
        shockGain = st.get(ParamId::ShockGain);
        invertAmt = st.get(ParamId::InvertAmt);
        invertMode = static_cast<int>(std::lround(st.get(ParamId::InvertMode)));
        depthAmt = st.get(ParamId::DepthAmt);
        trailScales[0] = st.get(ParamId::TrailTop);
        trailScales[1] = st.get(ParamId::TrailMid);
        trailScales[2] = st.get(ParamId::TrailBot);
        crtGain[0] = st.get(ParamId::Crt1Gain);
        crtGain[1] = st.get(ParamId::Crt2Gain);
        crtGain[2] = st.get(ParamId::Crt3Gain);
        gamma = st.get(ParamId::Gamma);
    }

    MonochromeCrtRenderer() {
        for (int z = 0; z < 3; ++z) {
            phosphor_[z].assign(kCrtW * kCrtH, 0.0f);
            grainInvert_[z].assign(kCrtW * kCrtH, 0.0f);
            waveInvert_[z].assign(kCrtW * kCrtH, 0.0f);
            argb_[z].assign(kCrtW * kCrtH, 0u);
        }
    }

    void clear() {
        for (int z = 0; z < 3; ++z) {
            std::fill(phosphor_[z].begin(), phosphor_[z].end(), 0.0f);
        }
    }

    void render(const RenderSnapshot& snap, float dt) {
        frameCount_++;

        // 1. Phosphor persistence decay (Top=crisp/fast, Mid=medium, Bot=heavy/slow)
        const std::array<float, 3> decayRate = {14.5f, 7.6f, 4.6f};
        for (int z = 0; z < 3; ++z) {
            float invTrail = 1.0f / clampf(trailScales[z], 0.2f, 3.0f);
            float keep = std::exp(-decayRate[z] * invTrail * clampf(dt, 0.001f, 0.05f));
            auto& buf = phosphor_[z];
            for (float& px : buf) {
                px *= keep;
                if (px < 0.002f) px = 0.0f;
            }
            std::fill(grainInvert_[z].begin(), grainInvert_[z].end(), 0.0f);
            std::fill(waveInvert_[z].begin(), waveInvert_[z].end(), 0.0f);
        }

        // 2. Bottom CRT sediment layer (Zone 2) — monitor-edge flash bands removed to keep 3 CRTs unified
        if (sedimentGain > 0.005f) {
            drawSediment(snap);
        } else {
            sedimentTopY_.fill(kCrtH);
        }

        // 3. Background depth layer grains (behind the waveform plane, z >= 0.48)
        if (grainGain > 0.005f && depthAmt > 0.04f) {
            drawGrains(snap, /*backLayer=*/true);
        }

        // 4. Mid-plane live per-CRT audio waveforms (acts as translucent depth membrane)
        if (scopeGain > 0.005f) {
            drawScope(0, snap.scope[0], snap.rms[0], snap.kickImpact, 1.0f, 0.48f, 0.44f);
            drawScope(1, snap.scope[1], snap.rms[1], snap.kickImpact, 2.2f, 0.50f, 0.42f);
            drawScope(2, snap.scope[2], snap.rms[2], snap.kickImpact, 3.6f, 0.40f, 0.36f);
        }

        // 5. Foreground depth layer grains (in front of waveform, invert cleanly on overlap)
        if (grainGain > 0.005f) {
            drawGrains(snap, /*backLayer=*/false);
        }

        // 6. Original kick shockwave arc in bottom CRT
        if (shockGain > 0.005f && snap.kickImpact > 0.04f) {
            float progress = 1.0f - clampf(snap.kickImpact / 1.15f, 0.0f, 1.0f);
            float waveY = static_cast<float>(kCrtH) * (0.94f - progress * 0.88f);
            float amp = snap.kickImpact * 0.85f * shockGain;
            for (int x = 0; x < kCrtW; ++x) {
                float u = static_cast<float>(x) / static_cast<float>(kCrtW);
                float bow = std::sin(u * kPi) * 14.0f * (1.0f - progress);
                float py = waveY - bow;
                drawSoftDot(2, static_cast<float>(x), py, 1.8f, amp * 0.55f);
            }
        }

        // Safe rate-limited kick full-screen inversion pulse for invertMode == 2 (>= 0.5s apart)
        if (invertMode == 2 && snap.kickImpact > 0.65f && prevKickImpact_ <= 0.65f &&
            (snap.simTime - lastFullInvertTime_) >= 0.50f) {
            lastFullInvertTime_ = snap.simTime;
            fullInvertPulse_ = 1.0f;
        }
        prevKickImpact_ = snap.kickImpact;
        fullInvertPulse_ = std::max(0.0f, fullInvertPulse_ - dt * 5.5f);

        // 7. Convert float phosphor buffers to monochrome ARGB8888 with overlap color inversion
        for (int z = 0; z < 3; ++z) {
            finalizeZone(z, snap);
        }

        // 8. Optional 3-CRT physical alignment overlay (continuous X-diagonals + verticals + drop bar)
        if (alignmentGrid) {
            drawAlignmentOverlay(snap);
        }
    }

    const uint32_t* pixels(int zone) const { return argb_[zone].data(); }

    void drawText(int zone, int x, int y, const std::string& text, uint8_t shade = 235) {
        if (zone < 0 || zone > 2) return;
        int cx = x;
        for (char c : text) {
            if (c == '\n') {
                cx = x;
                y += 9;
                continue;
            }
            drawChar5x7(zone, cx, y, c, shade);
            cx += 6;
        }
    }

private:
    static inline float blendInvert(float dst, float alpha) {
        float inv = 1.0f - dst;
        return dst + (inv - dst) * clampf(alpha, 0.0f, 1.0f);
    }

    void addPixel(int z, int x, int y, float v) {
        if (x < 0 || x >= kCrtW || y < 0 || y >= kCrtH) return;
        phosphor_[z][y * kCrtW + x] += v;
    }

    void drawSoftDot(int z, float fx, float fy, float radius, float intensity) {
        int r = static_cast<int>(std::ceil(radius));
        int ix0 = std::max(0, static_cast<int>(fx) - r);
        int ix1 = std::min(kCrtW - 1, static_cast<int>(fx) + r);
        int iy0 = std::max(0, static_cast<int>(fy) - r);
        int iy1 = std::min(kCrtH - 1, static_cast<int>(fy) + r);
        float invR2 = 1.0f / std::max(0.25f, radius * radius);

        auto& buf = phosphor_[z];
        for (int py = iy0; py <= iy1; ++py) {
            float dy = static_cast<float>(py) - fy;
            for (int px = ix0; px <= ix1; ++px) {
                float dx = static_cast<float>(px) - fx;
                float d2 = (dx * dx + dy * dy) * invR2;
                if (d2 < 1.0f) {
                    float w = 1.0f - d2;
                    buf[py * kCrtW + px] += intensity * w * w;
                }
            }
        }
    }

    // Optical out-of-focus bokeh disc (subtle bright lens rim + soft translucent interior)
    void drawBokehDisc(int z, float fx, float fy, float radius, float intensity) {
        int r = static_cast<int>(std::ceil(radius + 1.0f));
        int ix0 = std::max(0, static_cast<int>(fx) - r);
        int ix1 = std::min(kCrtW - 1, static_cast<int>(fx) + r);
        int iy0 = std::max(0, static_cast<int>(fy) - r);
        int iy1 = std::min(kCrtH - 1, static_cast<int>(fy) + r);
        float invR = 1.0f / std::max(0.5f, radius);

        auto& buf = phosphor_[z];
        for (int py = iy0; py <= iy1; ++py) {
            float dy = static_cast<float>(py) - fy;
            for (int px = ix0; px <= ix1; ++px) {
                float dx = static_cast<float>(px) - fx;
                float rn = std::sqrt(dx * dx + dy * dy) * invR;
                if (rn < 1.05f) {
                    float edge = clampf((1.05f - rn) / 0.22f, 0.0f, 1.0f);
                    float rim = 0.52f + 0.48f * rn * rn;
                    buf[py * kCrtW + px] += intensity * edge * rim;
                }
            }
        }
    }

    void stampMaskDot(std::vector<float>& mask, float fx, float fy, float radius, float strength) {
        int r = static_cast<int>(std::ceil(radius));
        int ix0 = std::max(0, static_cast<int>(fx) - r);
        int ix1 = std::min(kCrtW - 1, static_cast<int>(fx) + r);
        int iy0 = std::max(0, static_cast<int>(fy) - r);
        int iy1 = std::min(kCrtH - 1, static_cast<int>(fy) + r);
        float invR2 = 1.0f / std::max(0.25f, radius * radius);

        for (int py = iy0; py <= iy1; ++py) {
            float dy = static_cast<float>(py) - fy;
            for (int px = ix0; px <= ix1; ++px) {
                float dx = static_cast<float>(px) - fx;
                float d2 = (dx * dx + dy * dy) * invR2;
                if (d2 < 1.0f) {
                    float cov = clampf((1.0f - d2) * 1.4f, 0.0f, 1.0f) * strength;
                    float& m = mask[py * kCrtW + px];
                    if (cov > m) m = cov;
                }
            }
        }
    }

    void drawBeamSegment(int z, float x0, float y0, float x1, float y1,
                         float radius, float intensity, std::vector<float>* optMask = nullptr) {
        float dx = x1 - x0;
        float dy = y1 - y0;
        float dist = std::sqrt(dx * dx + dy * dy);
        int steps = std::max(1, static_cast<int>(dist * 1.35f));
        for (int i = 0; i <= steps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(steps);
            float sx = x0 + dx * t;
            float sy = y0 + dy * t;
            drawSoftDot(z, sx, sy, radius, intensity);
            if (optMask) {
                stampMaskDot(*optMask, sx, sy, std::max(1.1f, radius * 0.95f), 1.0f);
            }
        }
    }

    void drawScope(int z, const std::array<float, kScopeSize>& scope, float rms,
                   float kickImpact, float thickness, float centerRatio, float scaleRatio) {
        int triggerIdx = 0;
        int searchEnd = kScopeSize - kCrtW;
        for (int i = 1; i < searchEnd; ++i) {
            if (scope[i - 1] <= 0.0f && scope[i] > 0.0f) {
                triggerIdx = i;
                break;
            }
        }

        const std::array<float, 3> shakeScale = {0.9f, 2.6f, 8.0f};
        float shakeY = std::sin(frameCount_ * 1.9f + static_cast<float>(z)) * kickImpact * shakeScale[z];
        float baseY = static_cast<float>(kCrtH) * centerRatio + shakeY;
        float ampY = static_cast<float>(kCrtH) * scaleRatio * (1.0f + (z == 2 ? kickImpact * 0.45f * shockGain : 0.0f));
        float bright = clampf((0.42f + rms * 1.85f) * scopeGain, 0.0f, 2.2f);

        float prevX = 0.0f;
        float prevY = baseY - scope[triggerIdx] * ampY;

        for (int x = 1; x < kCrtW; ++x) {
            int idx = (triggerIdx + x) % kScopeSize;
            float s = scope[idx];

            float curY = baseY - s * ampY;
            if (z == 1) {
                curY += std::sin(static_cast<float>(x) * 0.03f + frameCount_ * 0.04f) * (2.5f + rms * 10.0f);
            }

            float curX = static_cast<float>(x);
            drawBeamSegment(z, prevX, prevY, curX, curY, thickness,
                            bright * (z == 0 ? 0.55f : 0.36f), &waveInvert_[z]);

            if (z >= 1 && (x % 2 == 0)) {
                drawSoftDot(z, curX, curY, thickness * 2.6f, bright * 0.085f);
            }
            prevX = curX;
            prevY = curY;
        }
    }

    void drawGrains(const RenderSnapshot& snap, bool backLayer) {
        const bool depthOn = (depthAmt > 0.04f);

        for (const auto& g : snap.grains) {
            if (!g.active) continue;

            // Split depth around the mid-plane waveform membrane (z = 0.48)
            float dist = depthOn ? clampf(0.5f + (g.z - 0.5f) * depthAmt, 0.0f, 1.0f) : 0.45f;
            bool isBack = depthOn && (dist >= 0.48f);
            if (isBack != backLayer) continue;

            int z = 0;
            float localY = 0.0f;
            if (!snap.geom.mapWorldY(g.y, z, localY)) {
                continue;  // Hidden inside physical bezel gap between CRTs
            }

            // Perspective shaft convergence (distant grains narrow slightly toward center)
            float perspX = depthOn
                               ? (0.5f + (g.x - 0.5f) * (1.0f - (dist - 0.5f) * 0.36f * std::min(1.2f, depthAmt)))
                               : g.x;
            float px = clampf(perspX, 0.02f, 0.98f) * static_cast<float>(kCrtW);
            float py = localY * static_cast<float>(kCrtH);

            // Aerial perspective scale & brightness
            float zScale = depthOn ? clampf(1.0f + (0.45f - dist) * 1.12f * depthAmt, 0.34f, 1.85f) : 1.0f;
            float zBright = depthOn ? clampf(1.0f + (0.42f - dist) * 0.92f * depthAmt, 0.24f, 1.32f) : 1.0f;

            // Optical focus around zFocus=0.28: very close grains bloom into soft lens bokeh
            float nearBokeh = (depthOn && dist < 0.22f)
                                  ? clampf((0.22f - dist) / 0.22f * std::min(1.2f, depthAmt), 0.0f, 1.0f)
                                  : 0.0f;
            float farSoft = (depthOn && dist > 0.65f)
                                ? clampf((dist - 0.65f) / 0.35f * std::min(1.2f, depthAmt), 0.0f, 1.0f)
                                : 0.0f;

            float e = g.energy * grainGain * zBright;
            float sz = g.size * grainSize * zScale;
            // Only foreground grains write into grainInvert_ mask -> back grains stay behind waveform
            std::vector<float>* invMask = backLayer ? nullptr : &grainInvert_[z];

            if (g.vapor) {
                drawSoftDot(z, px, py, (1.4f + farSoft * 1.0f) * grainSize * zScale, e * 0.45f);
                continue;
            }

            if (z == 0) {
                if (nearBokeh > 0.25f) {
                    // Ultra-near top grain: soft lens bokeh + crisp streak passing in front of wave
                    float bRad = (3.5f + sz * 3.2f) * (1.0f + nearBokeh * 0.7f);
                    drawBokehDisc(0, px, py, bRad, e * (0.42f - nearBokeh * 0.12f));
                    if (invMask) stampMaskDot(*invMask, px, py, bRad * 0.85f, clampf(e * 0.75f, 0.25f, 0.9f));
                }
                float streak = clampf(g.vy * 20.0f * grainSize * zScale, 3.0f, 42.0f);
                drawBeamSegment(0, px, py - streak, px, py,
                                (1.15f + farSoft * 0.8f) * std::sqrt(grainSize * zScale),
                                e * (0.95f - nearBokeh * 0.25f), invMask);
                float tick = (2.5f + sz * 2.8f);
                drawBeamSegment(0, px - tick, py, px + tick, py, 0.9f, e * 0.52f, invMask);
            } else if (z == 1) {
                float rad = (2.4f + sz * 2.6f) * (1.0f + farSoft * 0.35f);
                if (nearBokeh > 0.20f) {
                    float bRad = rad * (1.35f + nearBokeh * 0.85f);
                    drawBokehDisc(1, px, py, bRad, e * (0.44f - nearBokeh * 0.10f));
                    if (invMask) stampMaskDot(*invMask, px, py, bRad * 0.88f, clampf(e * 0.95f, 0.3f, 1.0f));
                } else {
                    drawSoftDot(1, px, py, rad, e * (0.78f - farSoft * 0.28f));
                    drawSoftDot(1, px, py, rad * (2.2f + farSoft * 0.7f), e * 0.14f);
                    if (invMask) stampMaskDot(*invMask, px, py, rad * 1.15f, clampf(e * 1.15f, 0.3f, 1.0f));
                }
                float ringW = (5.5f + g.energy * 13.0f) * grainSize * zScale;
                drawBeamSegment(1, px - ringW, py, px + ringW, py, 1.25f, e * 0.20f);
            } else {
                float rad = (4.6f + sz * 4.6f) * (1.0f + farSoft * 0.3f);
                if (nearBokeh > 0.20f) {
                    float bRad = rad * (1.25f + nearBokeh * 0.65f);
                    drawBokehDisc(2, px, py, bRad, e * 0.36f);
                    if (invMask) stampMaskDot(*invMask, px, py, bRad * 0.85f, clampf(e * 0.95f, 0.3f, 1.0f));
                } else {
                    drawSoftDot(2, px, py, rad, e * (0.55f - farSoft * 0.22f));
                    drawSoftDot(2, px, py, rad * 2.1f, e * 0.16f);
                    if (invMask) stampMaskDot(*invMask, px, py, rad * 1.1f, clampf(e * 1.15f, 0.35f, 1.0f));
                }
            }
        }
    }

    void drawSediment(const RenderSnapshot& snap) {
        auto& buf = phosphor_[2];
        for (int x = 0; x < kCrtW; ++x) {
            float u = static_cast<float>(x) / static_cast<float>(kCrtW - 1) *
                      static_cast<float>(kSedimentBins - 1);
            int i0 = static_cast<int>(u);
            int i1 = std::min(kSedimentBins - 1, i0 + 1);
            float f = u - static_cast<float>(i0);

            float h = snap.sediment[i0] * (1.0f - f) + snap.sediment[i1] * f;
            float v = snap.sedimentVel[i0] * (1.0f - f) + snap.sedimentVel[i1] * f;

            float surfY = static_cast<float>(kCrtH) * (0.98f - h * 0.60f);
            int yTop = clampInt(static_cast<int>(surfY), 0, kCrtH - 1);
            sedimentTopY_[x] = yTop;

            float ridgeBright = (0.72f + clampf(std::abs(v) * 1.4f, 0.0f, 0.7f) + snap.kickImpact * 0.5f * shockGain) * sedimentGain;
            drawSoftDot(2, static_cast<float>(x), surfY, 2.2f, ridgeBright * 0.45f);

            for (int y = yTop; y < kCrtH; ++y) {
                float depthRatio = static_cast<float>(y - yTop) / std::max(1.0f, static_cast<float>(kCrtH - yTop));
                float strata = 0.55f + 0.45f * std::sin(static_cast<float>(y) * 0.42f +
                                                        snap.simTime * 1.2f + h * 10.0f);
                uint32_t hash = static_cast<uint32_t>(x * 73856093u ^ y * 19349663u ^ frameCount_ * 83492791u);
                float grain = ((hash >> 24) & 0xFF) * (1.0f / 255.0f);
                float val = ((0.14f + 0.34f * depthRatio) * (0.65f + 0.35f * strata) +
                             grain * (0.06f + snap.pressure * 0.14f)) * sedimentGain;
                buf[y * kCrtW + x] = std::max(buf[y * kCrtW + x], val);
            }
        }
    }

    void finalizeZone(int z, const RenderSnapshot& snap) {
        const auto& buf = phosphor_[z];
        const auto& gMask = grainInvert_[z];
        const auto& wMask = waveInvert_[z];
        auto& out = argb_[z];

        float boost = (1.0f + (z == 2 ? snap.kickImpact * 0.35f * shockGain : 0.0f)) * crtGain[z];
        const float invGamma = 1.0f / clampf(gamma, 0.5f, 2.0f);

        for (int y = 0; y < kCrtH; ++y) {
            float scanMask = scanlinePreview ? ((y & 1) ? 0.76f : 1.04f) : 1.0f;
            float ny = (static_cast<float>(y) / static_cast<float>(kCrtH)) * 2.0f - 1.0f;
            float vy = 1.0f - 0.18f * ny * ny;

            for (int x = 0; x < kCrtW; ++x) {
                int idx = y * kCrtW + x;
                float nx = (static_cast<float>(x) / static_cast<float>(kCrtW)) * 2.0f - 1.0f;
                float vig = scanlinePreview ? (vy * (1.0f - 0.16f * nx * nx)) : 1.0f;

                // Original rich phosphor tone curve
                float rawLum = buf[idx] * boost;
                float lum = 1.0f - std::exp(-rawLum * 1.85f);

                // Invert modes controlled live by invertAmt & invertMode
                if (invertAmt > 0.005f) {
                    if (invertMode == 1) {
                        // Solarize: fold luminance peaks above 0.55 smoothly
                        if (lum > 0.52f) {
                            float folded = 1.0f - (lum - 0.52f) * 2.08f;
                            lum = lum + (clampf(folded, 0.0f, 1.0f) - lum) * clampf(invertAmt, 0.0f, 1.0f);
                        }
                    } else {
                        float g = gMask[idx];
                        float w = wMask[idx];
                        bool inSediment = (z == 2 && y >= sedimentTopY_[x]);

                        float overlap = g * w;
                        if (inSediment) {
                            overlap = std::max(overlap, std::max(g, w));
                        } else if (g > 0.05f && lum > 0.55f) {
                            overlap = std::max(overlap, g * clampf((lum - 0.45f) * 2.0f, 0.0f, 1.0f));
                        }
                        if (overlap > 0.01f) {
                            lum = blendInvert(lum, clampf(overlap * invertAmt, 0.0f, 1.0f));
                        }
                        if (invertMode == 2 && fullInvertPulse_ > 0.01f) {
                            lum = blendInvert(lum, clampf(fullInvertPulse_ * invertAmt, 0.0f, 1.0f));
                        }
                    }
                }

                float finalLum = clampf(lum * scanMask * vig, 0.0f, 1.0f);
                if (std::abs(gamma - 1.0f) > 0.01f) {
                    finalLum = std::pow(finalLum, invGamma);
                }
                uint8_t c = static_cast<uint8_t>(clampf(finalLum, 0.0f, 1.0f) * 255.0f);
                out[idx] = (0xFFu << 24) | (static_cast<uint32_t>(c) << 16) |
                           (static_cast<uint32_t>(c) << 8) | static_cast<uint32_t>(c);
            }
        }
    }

    void drawAlignmentOverlay(const RenderSnapshot& snap) {
        const auto& geom = snap.geom;
        const float totalH = geom.totalHeight();
        const std::array<float, 3> zoneTop = {geom.crt1Top(), geom.crt2Top(), geom.crt3Top()};
        const uint32_t white = 0xFFFFFFFFu;
        const uint32_t midGray = 0xFF909090u;

        // Constant-speed horizontal calibration bar traversing all 3 CRTs + bezel gaps
        float sweepY = std::fmod(snap.simTime * 0.85f, totalH);
        int sweepZone = -1;
        float sweepLocalY = 0.0f;
        bool sweepVisible = geom.mapWorldY(sweepY, sweepZone, sweepLocalY);
        int sweepPy = clampInt(static_cast<int>(sweepLocalY * kCrtH), 0, kCrtH - 1);

        for (int z = 0; z < 3; ++z) {
            auto& out = argb_[z];

            // Outer 1px border to expose physical CRT overscan/crop
            for (int x = 0; x < kCrtW; ++x) {
                out[x] = white;
                out[(kCrtH - 1) * kCrtW + x] = white;
            }
            for (int y = 0; y < kCrtH; ++y) {
                out[y * kCrtW] = white;
                out[y * kCrtW + (kCrtW - 1)] = white;
            }

            // Center horizon line
            int cy = kCrtH / 2;
            for (int x = 0; x < kCrtW; ++x) {
                if ((x / 4) % 2 == 0) out[cy * kCrtW + x] = midGray;
            }

            // Continuous vertical plumb lines (25%, 50%, 75%)
            const std::array<int, 3> vxs = {kCrtW / 4, kCrtW / 2, (kCrtW * 3) / 4};
            for (int y = 0; y < kCrtH; ++y) {
                for (int vx : vxs) {
                    out[y * kCrtW + vx] = (vx == kCrtW / 2) ? white : midGray;
                }
            }

            // Continuous tower-spanning X-diagonals:
            // When gap_12, gap_23, off_x, off_y, scale match physical CRTs, these form 2 straight lines!
            for (int y = 0; y < kCrtH; ++y) {
                float worldY = zoneTop[z] + (static_cast<float>(y) + 0.5f) / static_cast<float>(kCrtH);
                float u = worldY / totalH;
                int x1 = clampInt(static_cast<int>(std::lround(u * static_cast<float>(kCrtW - 1))), 0, kCrtW - 1);
                int x2 = clampInt(static_cast<int>(std::lround((1.0f - u) * static_cast<float>(kCrtW - 1))), 0, kCrtW - 1);
                for (int dx = -1; dx <= 1; ++dx) {
                    int ax = clampInt(x1 + dx, 0, kCrtW - 1);
                    int bx = clampInt(x2 + dx, 0, kCrtW - 1);
                    out[y * kCrtW + ax] = white;
                    out[y * kCrtW + bx] = white;
                }
            }

            // Sweeping horizontal bar (verifies bezel timing visually)
            if (sweepVisible && sweepZone == z) {
                for (int dy = -1; dy <= 1; ++dy) {
                    int py = clampInt(sweepPy + dy, 0, kCrtH - 1);
                    for (int x = 0; x < kCrtW; ++x) {
                        out[py * kCrtW + x] = white;
                    }
                }
            }

            drawText(z, 10, kCrtH - 16, "ALIGN CRT" + std::to_string(z + 1), 255);
        }
    }

    static int clampInt(int v, int lo, int hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    }

    void drawChar5x7(int z, int x, int y, char c, uint8_t shade) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        const uint8_t* glyph = getGlyph(c);
        for (int row = 0; row < 7; ++row) {
            uint8_t bits = glyph[row];
            for (int colBit = 0; colBit < 5; ++colBit) {
                if (bits & (1u << (4 - colBit))) {
                    int px = x + colBit;
                    int py = y + row;
                    if (px >= 0 && px < kCrtW && py >= 0 && py < kCrtH) {
                        uint8_t bg = static_cast<uint8_t>(argb_[z][py * kCrtW + px] & 0xFFu);
                        uint8_t fg = (bg > 128) ? static_cast<uint8_t>(255 - shade) : shade;
                        argb_[z][py * kCrtW + px] = (0xFFu << 24) | (fg << 16) | (fg << 8) | fg;
                    }
                }
            }
        }
    }

    static const uint8_t* getGlyph(char c) {
        static const uint8_t blank[7] = {0, 0, 0, 0, 0, 0, 0};
        struct Entry { char ch; uint8_t rows[7]; };
        static const Entry table[] = {
            {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
            {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
            {'2', {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}},
            {'3', {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
            {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
            {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
            {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
            {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
            {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
            {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
            {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
            {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
            {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
            {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
            {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
            {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
            {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
            {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
            {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
            {'J', {0x01,0x01,0x01,0x01,0x11,0x11,0x0E}},
            {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
            {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
            {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
            {'N', {0x11,0x11,0x19,0x15,0x13,0x11,0x11}},
            {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
            {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
            {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
            {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
            {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
            {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
            {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
            {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
            {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
            {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
            {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
            {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
            {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
            {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
            {',', {0x00,0x00,0x00,0x00,0x04,0x04,0x08}},
            {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
            {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
            {'%', {0x18,0x19,0x02,0x04,0x08,0x13,0x03}},
            {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
            {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
            {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
        };
        for (const auto& e : table) {
            if (e.ch == c) return e.rows;
        }
        return blank;
    }

    std::array<std::vector<float>, 3> phosphor_{};
    std::array<std::vector<float>, 3> grainInvert_{};
    std::array<std::vector<float>, 3> waveInvert_{};
    std::array<std::vector<uint32_t>, 3> argb_{};
    std::array<int, kCrtW> sedimentTopY_{};
    float prevKickImpact_ = 0.0f;
    float lastFullInvertTime_ = -10.0f;
    float fullInvertPulse_ = 0.0f;
    uint32_t frameCount_ = 0;
};

}  // namespace lpf
