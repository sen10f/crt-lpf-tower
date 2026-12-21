#pragma once

#include <SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include "dsp.hpp"
#include "params.hpp"

namespace lpf {

struct PanelActions {
    bool changedLive = false;
    bool commitSave = false;
    bool requestKick = false;
    bool requestReseed = false;
    bool toggleMute = false;
    bool togglePause = false;
    bool toggleHud = false;
    bool toggleScan = false;
    bool toggleAlign = false;
    bool resetCurrentTab = false;
    int resetTabIndex = 0;  // 0=Main, 1=Layout, 2=Hud
    bool toggleMorph = false;
    int recallPreset = -1;
    int storePreset = -1;
};

class ControlPanel {
public:
    static constexpr int kWinW = 476;
    static constexpr int kWinH = 780;

    int activeTab = 0;  // 0 = MAIN, 1 = LAYOUT, 2 = HUD

    ~ControlPanel() { destroy(); }

    bool isOpen() const { return win_ != nullptr; }
    Uint32 windowID() const { return win_ ? SDL_GetWindowID(win_) : 0; }

    bool open(int displayIdx = 0) {
        if (win_) return true;
        int n = std::max(1, SDL_GetNumVideoDisplays());
        int d = std::max(0, std::min(n - 1, displayIdx));
        SDL_Rect b{};
        if (SDL_GetDisplayBounds(d, &b) != 0) {
            b = {0, 0, 1280, 900};
        }
        int posX = b.x + 32;
        int posY = b.y + std::max(24, (b.h - kWinH) / 2);

        win_ = SDL_CreateWindow(
            "LPF TOWER // CONTROL PANEL (params.cfg LIVE)",
            posX, posY, kWinW, kWinH, SDL_WINDOW_SHOWN);
        if (!win_) return false;

        ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED);
        if (!ren_) ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
        if (!ren_) {
            destroy();
            return false;
        }
        buildLayout();
        return true;
    }

    void destroy() {
        draggingSlider_ = -1;
        draggingHudBlock_ = -1;
        if (ren_) { SDL_DestroyRenderer(ren_); ren_ = nullptr; }
        if (win_) { SDL_DestroyWindow(win_); win_ = nullptr; }
    }

    bool handleEvent(const SDL_Event& ev, ControlState& st, PanelActions& act) {
        if (!win_) return false;
        Uint32 wid = SDL_GetWindowID(win_);

        if (ev.type == SDL_WINDOWEVENT && ev.window.windowID == wid) {
            if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                destroy();
                return true;
            }
            return false;
        }

        if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.windowID == wid) {
            int mx = ev.button.x;
            int my = ev.button.y;
            bool rightBtn = (ev.button.button == SDL_BUTTON_RIGHT);
            bool shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;

            // Click header telemetry area to roll a fresh random seed
            if (!rightBtn && my < 40 && mx < kWinW - 120) {
                act.requestReseed = true;
                return true;
            }

            // Tabs: MAIN / LAYOUT / HUD
            for (int t = 0; t < 3; ++t) {
                if (!rightBtn && pointInRect(mx, my, tabRects_[t])) {
                    if (activeTab != t) {
                        activeTab = t;
                        draggingSlider_ = -1;
                        draggingHudBlock_ = -1;
                        buildSlidersForTab();
                    }
                    return true;
                }
            }

            // Action buttons
            for (const auto& btn : buttons_) {
                if (pointInRect(mx, my, btn.rect)) {
                    if (!rightBtn) triggerButton(btn.id, act);
                    return true;
                }
            }

            // Preset slots & Morph
            for (int i = 0; i < kPresetSlots; ++i) {
                if (pointInRect(mx, my, presetRects_[i])) {
                    if (rightBtn || shiftHeld) act.storePreset = i;
                    else act.recallPreset = i;
                    return true;
                }
            }
            if (pointInRect(mx, my, morphRect_)) {
                if (!rightBtn) act.toggleMorph = true;
                return true;
            }

            // Interactive 1:1 CRT1 HUD drag canvas on HUD tab
            if (activeTab == 2 && pointInRect(mx, my, hudCanvasRect_)) {
                for (int b = 3; b >= 0; --b) {
                    SDL_Rect br = getHudBlockRect(b, st);
                    if (pointInRect(mx, my, br)) {
                        if (rightBtn) {
                            st.set(kHudXIds[b], kParamMeta[static_cast<int>(kHudXIds[b])].defVal);
                            st.set(kHudYIds[b], kParamMeta[static_cast<int>(kHudYIds[b])].defVal);
                            act.changedLive = true;
                            act.commitSave = true;
                        } else {
                            draggingHudBlock_ = b;
                            hudDragOffX_ = mx - br.x;
                            hudDragOffY_ = my - br.y;
                            act.changedLive = true;
                        }
                        return true;
                    }
                }
                return true;
            }

            // Active tab sliders
            for (size_t i = 0; i < sliders_.size(); ++i) {
                if (pointInRect(mx, my, sliders_[i].hitRect)) {
                    int pIdx = sliders_[i].paramIndex;
                    if (rightBtn) {
                        st.set(kParamMeta[pIdx].id, kParamMeta[pIdx].defVal);
                        act.changedLive = true;
                        act.commitSave = true;
                    } else {
                        draggingSlider_ = static_cast<int>(i);
                        applySliderX(static_cast<int>(i), mx, st);
                        act.changedLive = true;
                    }
                    return true;
                }
            }
            return true;
        }

        if (ev.type == SDL_MOUSEMOTION && ev.motion.windowID == wid) {
            mouseX_ = ev.motion.x;
            mouseY_ = ev.motion.y;
            if (draggingHudBlock_ >= 0) {
                applyHudDrag(draggingHudBlock_, ev.motion.x, ev.motion.y, st);
                act.changedLive = true;
                return true;
            }
            if (draggingSlider_ >= 0 && draggingSlider_ < static_cast<int>(sliders_.size())) {
                applySliderX(draggingSlider_, ev.motion.x, st);
                act.changedLive = true;
                return true;
            }
            return false;
        }

        if (ev.type == SDL_MOUSEBUTTONUP && ev.button.windowID == wid) {
            if (draggingHudBlock_ >= 0) {
                applyHudDrag(draggingHudBlock_, ev.button.x, ev.button.y, st);
                draggingHudBlock_ = -1;
                act.changedLive = true;
                act.commitSave = true;
                return true;
            }
            if (draggingSlider_ >= 0 && draggingSlider_ < static_cast<int>(sliders_.size())) {
                applySliderX(draggingSlider_, ev.button.x, st);
                draggingSlider_ = -1;
                act.changedLive = true;
                act.commitSave = true;
                return true;
            }
            return false;
        }

        if (ev.type == SDL_MOUSEWHEEL && ev.wheel.windowID == wid) {
            for (size_t i = 0; i < sliders_.size(); ++i) {
                if (pointInRect(mouseX_, mouseY_, sliders_[i].hitRect)) {
                    const auto& m = kParamMeta[sliders_[i].paramIndex];
                    float step = m.integerStep ? 1.0f : (m.maxVal - m.minVal) * 0.02f;
                    st.set(m.id, st.get(m.id) + static_cast<float>(ev.wheel.y) * step);
                    act.changedLive = true;
                    act.commitSave = true;
                    return true;
                }
            }
            return true;
        }

        return false;
    }

    void render(const ControlState& st, const ConfigManager& cfg,
                const RenderSnapshot& snap, bool muted, bool paused,
                bool showHud, bool scanPreview, bool alignGrid, const char* chordName) {
        if (!ren_) return;

        SDL_SetRenderDrawColor(ren_, 14, 14, 15, 255);
        SDL_RenderClear(ren_);

        // Header
        fillRect(0, 0, kWinW, 40, 24, 24, 26);
        drawLine(0, 40, kWinW, 40, 56, 56, 60);
        drawString(12, 8, "LPF TOWER CONTROL", 240, 2);
        std::string telemetry = std::string(chordName) + "  S:" + fmtHex8(snap.seed) +
                                "  G:" + std::to_string(snap.activeGrains) +
                                "  P:" + fmt1(snap.pressure);
        drawString(12, 26, telemetry, 155, 1);

        // Status badge
        bool highlightStatus = (cfg.statusTimer > 0.0f) || cfg.morphEnabled;
        std::string badge = cfg.morphEnabled
                                ? ("MORPH->P" + std::to_string(cfg.morphTargetSlot() + 1) +
                                   " " + std::to_string(static_cast<int>(cfg.morphProgress() * 100.0f)) + "%")
                                : cfg.statusText;
        int badgeW = std::max(96, static_cast<int>(badge.size()) * 6 + 14);
        int badgeX = kWinW - badgeW - 10;
        fillRect(badgeX, 9, badgeW, 22, highlightStatus ? 215 : 36, highlightStatus ? 215 : 36, highlightStatus ? 215 : 40);
        drawRect(badgeX, 9, badgeW, 22, 95, 95, 100);
        drawString(badgeX + 7, 16, badge, highlightStatus ? 16 : 195, 1);

        // Action buttons
        for (const auto& btn : buttons_) {
            bool active = false;
            if (btn.id == BtnId::Mute) active = muted;
            else if (btn.id == BtnId::Pause) active = paused;
            else if (btn.id == BtnId::Hud) active = showHud;
            else if (btn.id == BtnId::Scan) active = scanPreview;
            else if (btn.id == BtnId::Align) active = alignGrid;

            bool hover = pointInRect(mouseX_, mouseY_, btn.rect);
            uint8_t bg = active ? 220 : (hover ? 52 : 30);
            uint8_t fg = active ? 14 : 215;
            fillRect(btn.rect.x, btn.rect.y, btn.rect.w, btn.rect.h, bg, bg, bg);
            drawRect(btn.rect.x, btn.rect.y, btn.rect.w, btn.rect.h, active ? 245 : 80, active ? 245 : 80, active ? 245 : 85);
            int tx = btn.rect.x + (btn.rect.w - static_cast<int>(btn.label.size()) * 6) / 2;
            drawString(tx, btn.rect.y + 7, btn.label, fg, 1);
        }

        // Presets + Morph
        for (int i = 0; i < kPresetSlots; ++i) {
            const SDL_Rect& r = presetRects_[i];
            bool stored = cfg.hasPreset[i];
            bool selected = (cfg.activePreset == i);
            bool hover = pointInRect(mouseX_, mouseY_, r);
            uint8_t bg = selected ? 225 : (stored ? (hover ? 72 : 52) : (hover ? 36 : 22));
            uint8_t fg = selected ? 14 : (stored ? 235 : 105);
            fillRect(r.x, r.y, r.w, r.h, bg, bg, bg);
            drawRect(r.x, r.y, r.w, r.h, stored ? 160 : 58, stored ? 160 : 58, stored ? 160 : 62);
            std::string lbl = "P" + std::to_string(i + 1) + (stored ? "*" : "");
            int tx = r.x + (r.w - static_cast<int>(lbl.size()) * 6) / 2;
            drawString(tx, r.y + 7, lbl, fg, 1);
        }
        {
            const SDL_Rect& r = morphRect_;
            bool on = cfg.morphEnabled;
            bool hover = pointInRect(mouseX_, mouseY_, r);
            uint8_t bg = on ? 225 : (hover ? 54 : 32);
            uint8_t fg = on ? 14 : 215;
            fillRect(r.x, r.y, r.w, r.h, bg, bg, bg);
            drawRect(r.x, r.y, r.w, r.h, on ? 255 : 95, on ? 255 : 95, on ? 255 : 100);
            std::string lbl = on ? "MORPH:ON" : "MORPH:OFF";
            int tx = r.x + (r.w - static_cast<int>(lbl.size()) * 6) / 2;
            drawString(tx, r.y + 7, lbl, fg, 1);
        }

        // Tabs: [MAIN] [LAYOUT] [HUD]
        const char* tabLabels[3] = {"MAIN: SFX/GFX", "LAYOUT: 3-CRT", "HUD: CRT1 POS"};
        for (int t = 0; t < 3; ++t) {
            const SDL_Rect& r = tabRects_[t];
            bool sel = (activeTab == t);
            bool hover = pointInRect(mouseX_, mouseY_, r);
            uint8_t bg = sel ? 225 : (hover ? 46 : 26);
            uint8_t fg = sel ? 14 : 185;
            fillRect(r.x, r.y, r.w, r.h, bg, bg, bg);
            drawRect(r.x, r.y, r.w, r.h, sel ? 255 : 70, sel ? 255 : 70, sel ? 255 : 74);
            std::string lbl = tabLabels[t];
            int tx = r.x + (r.w - static_cast<int>(lbl.size()) * 6) / 2;
            drawString(tx, r.y + 7, lbl, fg, 1);
        }

        // Group headers
        for (const auto& gh : groupHeaders_) {
            drawLine(12, gh.y + 4, kWinW - 12, gh.y + 4, 44, 44, 48);
            fillRect(12, gh.y - 1, static_cast<int>(gh.title.size()) * 6 + 10, 11, 14, 14, 15);
            drawString(14, gh.y + 1, gh.title, 155, 1);
        }

        // Sliders
        for (size_t i = 0; i < sliders_.size(); ++i) {
            const auto& sl = sliders_[i];
            const auto& m = kParamMeta[sl.paramIndex];
            const SDL_Rect& bar = sl.barRect;
            bool active = (draggingSlider_ == static_cast<int>(i)) || pointInRect(mouseX_, mouseY_, sl.hitRect);

            drawString(14, bar.y + 3, m.label, active ? 250 : 185, 1);

            fillRect(bar.x, bar.y, bar.w, bar.h, 26, 26, 29);
            drawRect(bar.x, bar.y, bar.w, bar.h, active ? 130 : 58, active ? 130 : 58, active ? 130 : 62);

            float norm = st.getNorm(m.id);
            float defNorm = (m.defVal - m.minVal) / std::max(1e-6f, m.maxVal - m.minVal);
            int defX = bar.x + 1 + static_cast<int>(std::lround(defNorm * static_cast<float>(bar.w - 2)));

            // Bipolar offsets fill from center tick; unipolar fill from left
            if (m.minVal < 0.0f && m.maxVal > 0.0f) {
                int valX = bar.x + 1 + static_cast<int>(std::lround(norm * static_cast<float>(bar.w - 2)));
                int x0 = std::min(defX, valX);
                int w = std::max(2, std::abs(valX - defX));
                uint8_t c = active ? 235 : 165;
                fillRect(x0, bar.y + 1, w, bar.h - 2, c, c, c);
            } else {
                int fillW = static_cast<int>(std::lround(norm * static_cast<float>(bar.w - 2)));
                if (fillW > 0) {
                    uint8_t c = active ? 235 : 165;
                    fillRect(bar.x + 1, bar.y + 1, fillW, bar.h - 2, c, c, c);
                }
            }
            drawLine(defX, bar.y, defX, bar.y + bar.h - 1, 95, 95, 100);

            std::string valStr = formatParamValue(m, st.get(m.id));
            drawString(bar.x + bar.w + 10, bar.y + 3, valStr, active ? 255 : 195, 1);
        }

        // In LAYOUT tab, draw live schematic diagram of the 3 stacked CRTs + bezel gaps
        if (activeTab == 1) {
            drawLayoutDiagram(st, alignGrid);
        } else if (activeTab == 2) {
            drawHudDragEditor(st, showHud);
        }

        // Footer
        drawLine(0, kWinH - 24, kWinW, kWinH - 24, 46, 46, 50);
        std::string cfgName = cfg.configPath.filename().string();
        if (cfgName.empty()) cfgName = "params.cfg";
        drawString(12, kWinH - 16, "CFG: " + cfgName + "  (DRAG=AUTO SAVE / FILE EDIT=HOT RELOAD)", 125, 1);

        SDL_RenderPresent(ren_);
    }

private:
    enum class BtnId { Kick, Mute, Pause, Hud, Scan, Align, Reset, SaveCfg };
    struct Button {
        BtnId id;
        std::string label;
        SDL_Rect rect;
    };
    struct GroupHeader {
        std::string title;
        int y;
    };
    struct SliderRow {
        int paramIndex;
        SDL_Rect barRect;
        SDL_Rect hitRect;
    };

    void buildLayout() {
        buttons_.clear();
        const std::array<std::pair<BtnId, const char*>, 8> defs = {{
            {BtnId::Kick,    "KICK"},
            {BtnId::Mute,    "MUTE"},
            {BtnId::Pause,   "PAUS"},
            {BtnId::Hud,     "HUD"},
            {BtnId::Scan,    "SCAN"},
            {BtnId::Align,   "ALGN"},
            {BtnId::Reset,   "RST"},
            {BtnId::SaveCfg, "SAVE"},
        }};
        int bx = 12;
        int bw = 53;
        for (const auto& d : defs) {
            buttons_.push_back({d.first, d.second, {bx, 46, bw, 20}});
            bx += bw + 4;
        }

        int px = 12;
        int pw = 58;
        for (int i = 0; i < kPresetSlots; ++i) {
            presetRects_[i] = {px, 71, pw, 20};
            px += pw + 5;
        }
        morphRect_ = {px + 4, 71, kWinW - (px + 4) - 12, 20};

        int tabW = (kWinW - 32) / 3;
        tabRects_[0] = {12, 97, tabW, 21};
        tabRects_[1] = {16 + tabW, 97, tabW, 21};
        tabRects_[2] = {20 + tabW * 2, 97, kWinW - (20 + tabW * 2) - 12, 21};

        hudCanvasRect_ = {(kWinW - 320) / 2, 464, 320, 240};

        buildSlidersForTab();
    }

    void buildSlidersForTab() {
        sliders_.clear();
        groupHeaders_.clear();

        int y = 126;
        ParamGroup lastGroup = static_cast<ParamGroup>(-1);
        const int barX = 114;
        const int barW = 266;
        const int barH = 14;
        const int rowPitch = (activeTab == 0) ? 23 : 25;

        for (int i = 0; i < kParamCount; ++i) {
            ParamGroup g = kParamMeta[i].group;
            bool inTab = (activeTab == 0) ? (g != ParamGroup::Layout && g != ParamGroup::Hud)
                                          : (activeTab == 1 ? (g == ParamGroup::Layout)
                                                            : (g == ParamGroup::Hud));
            if (!inTab) continue;

            if (g != lastGroup) {
                lastGroup = g;
                if (g == ParamGroup::Audio) groupHeaders_.push_back({"AUDIO", y});
                else if (g == ParamGroup::Visual) groupHeaders_.push_back({"VISUAL", y});
                else if (g == ParamGroup::CrtMorph) groupHeaders_.push_back({"CRT GAIN / MORPH", y});
                else if (g == ParamGroup::Layout) groupHeaders_.push_back({"BEZEL GAPS & PER-CRT ALIGNMENT", y});
                else groupHeaders_.push_back({"HUD BRIGHTNESS & BLOCK POSITIONS (CRT1)", y});
                y += 15;
            }
            sliders_.push_back({i, {barX, y, barW, barH}, {10, y - 3, kWinW - 20, barH + 6}});
            y += rowPitch;
        }
    }

    static constexpr std::array<ParamId, 4> kHudXIds = {
        ParamId::HudSysX, ParamId::HudDspX, ParamId::HudPhyX, ParamId::HudGfxX
    };
    static constexpr std::array<ParamId, 4> kHudYIds = {
        ParamId::HudSysY, ParamId::HudDspY, ParamId::HudPhyY, ParamId::HudGfxY
    };
    static constexpr std::array<int, 4> kHudBlockW = {144, 150, 144, 150};
    static constexpr std::array<int, 4> kHudBlockH = {28, 37, 28, 37};

    SDL_Rect getHudBlockRect(int b, const ControlState& st) const {
        int bx = hudCanvasRect_.x + static_cast<int>(std::lround(st.get(kHudXIds[b])));
        int by = hudCanvasRect_.y + static_cast<int>(std::lround(st.get(kHudYIds[b])));
        return SDL_Rect{bx, by, kHudBlockW[b], kHudBlockH[b]};
    }

    void applyHudDrag(int b, int mx, int my, ControlState& st) {
        int nx = (mx - hudDragOffX_) - hudCanvasRect_.x;
        int ny = (my - hudDragOffY_) - hudCanvasRect_.y;
        st.set(kHudXIds[b], static_cast<float>(nx));
        st.set(kHudYIds[b], static_cast<float>(ny));
    }

    void drawHudDragEditor(const ControlState& st, bool showHud) {
        int boxX = 12;
        int boxY = 396;
        int boxW = kWinW - 24;
        int boxH = 342;
        fillRect(boxX, boxY, boxW, boxH, 20, 20, 22);
        drawRect(boxX, boxY, boxW, boxH, 58, 58, 62);

        drawString(boxX + 10, boxY + 10, "CRT1 HUD DRAG MAP (1:1 320X240 PIXELS)", 190, 1);
        drawString(boxX + 10, boxY + 24, "DRAG BLOCKS BELOW TO MOVE / R-CLICK TO RESET BLOCK", 130, 1);
        drawString(boxX + 10, boxY + 38, showHud ? "HUD OUTPUT: ON (TOGGLE: H OR [HUD])"
                                                 : "HUD OUTPUT: OFF (CLICK [HUD] OR PRESS H)",
                   showHud ? 235 : 145, 1);

        // 1:1 320x240 CRT1 preview canvas
        fillRect(hudCanvasRect_.x, hudCanvasRect_.y, hudCanvasRect_.w, hudCanvasRect_.h, 8, 8, 9);
        drawRect(hudCanvasRect_.x, hudCanvasRect_.y, hudCanvasRect_.w, hudCanvasRect_.h, 90, 90, 96);
        // Subtle center crosshairs inside canvas
        drawLine(hudCanvasRect_.x + 160, hudCanvasRect_.y, hudCanvasRect_.x + 160, hudCanvasRect_.y + 240, 32, 32, 36);
        drawLine(hudCanvasRect_.x, hudCanvasRect_.y + 120, hudCanvasRect_.x + 320, hudCanvasRect_.y + 120, 32, 32, 36);

        const std::array<const char*, 4> names = {"1:SYS (SEED/TIME/BAR)", "2:DSP (FC/Q/RMS/PK)",
                                                  "3:PHY (GRN/PRS/SED)", "4:GFX (INV/TRL/DISP)"};
        for (int b = 0; b < 4; ++b) {
            SDL_Rect r = getHudBlockRect(b, st);
            // Clip visual preview inside canvas bounds gently
            bool active = (draggingHudBlock_ == b) || pointInRect(mouseX_, mouseY_, r);
            fillRect(r.x, r.y, r.w, r.h, active ? 72 : 36, active ? 72 : 36, active ? 76 : 40);
            drawRect(r.x, r.y, r.w, r.h, active ? 245 : 170, active ? 245 : 170, active ? 245 : 175);
            drawString(r.x + 4, r.y + 4, names[b], active ? 255 : 210, 1);
            std::string xy = "(" + std::to_string(static_cast<int>(st.get(kHudXIds[b]))) + "," +
                             std::to_string(static_cast<int>(st.get(kHudYIds[b]))) + ")";
            drawString(r.x + 4, r.y + 15, xy, 155, 1);
        }

        drawString(boxX + 10, boxY + boxH - 18, "HUD POSITIONS AUTO-SAVE TO params.cfg", 115, 1);
    }

    void drawLayoutDiagram(const ControlState& st, bool alignGrid) {
        int boxX = 12;
        int boxY = 434;
        int boxW = kWinW - 24;
        int boxH = 304;
        fillRect(boxX, boxY, boxW, boxH, 20, 20, 22);
        drawRect(boxX, boxY, boxW, boxH, 58, 58, 62);

        drawString(boxX + 10, boxY + 10, "3-CRT STACK PREVIEW (LIVE GEOMETRY)", 185, 1);
        drawString(boxX + 10, boxY + 24, "1. TURN ON [ALGN] OR PRESS L KEY", 130, 1);
        drawString(boxX + 10, boxY + 36, "2. ALIGN VERTICAL CENTER LINE WITH OFF X", 130, 1);
        drawString(boxX + 10, boxY + 48, "3. MATCH SCREEN SIZES WITH SCALE / OFF Y", 130, 1);
        drawString(boxX + 10, boxY + 60, "4. ADJUST BEZEL 1-2 & 2-3 UNTIL X-DIAGONALS", 130, 1);
        drawString(boxX + 10, boxY + 72, "   FORM STRAIGHT LINES ACROSS ALL 3 CRTS", 130, 1);
        drawString(boxX + 10, boxY + 88, alignGrid ? "ALIGN GRID: ACTIVE" : "ALIGN GRID: OFF (CLICK ALGN)", alignGrid ? 245 : 145, 1);

        // Mini physical stack visualization on the right side of the box
        float gap12 = st.get(ParamId::Gap12);
        float gap23 = st.get(ParamId::Gap23);
        float totalH = 3.0f + gap12 + gap23;
        int availH = boxH - 32;
        float unitH = static_cast<float>(availH) / totalH;
        float unitW = unitH * (4.0f / 3.0f);
        int centerX = boxX + boxW - 86;
        int topY = boxY + 16;

        const std::array<float, 3> crtTops = {0.0f, 1.0f + gap12, 2.0f + gap12 + gap23};
        const std::array<ParamId, 3> oxIds = {ParamId::Crt1OffX, ParamId::Crt2OffX, ParamId::Crt3OffX};
        const std::array<ParamId, 3> oyIds = {ParamId::Crt1OffY, ParamId::Crt2OffY, ParamId::Crt3OffY};
        const std::array<ParamId, 3> scIds = {ParamId::Crt1Scale, ParamId::Crt2Scale, ParamId::Crt3Scale};

        // Continuous X-diagonals behind mini screens
        int xLeft = centerX - static_cast<int>(unitW * 0.5f);
        int xRight = centerX + static_cast<int>(unitW * 0.5f);
        drawLine(xLeft, topY, xRight, topY + availH, 68, 68, 72);
        drawLine(xRight, topY, xLeft, topY + availH, 68, 68, 72);
        drawLine(centerX, topY, centerX, topY + availH, 76, 76, 80);

        for (int z = 0; z < 3; ++z) {
            int frameW = static_cast<int>(unitW);
            int frameH = static_cast<int>(unitH);
            int fx = centerX - frameW / 2;
            int fy = topY + static_cast<int>(crtTops[z] * unitH);
            drawRect(fx, fy, frameW, frameH, 90, 90, 95);

            // Inner transformed image rect
            float sc = st.get(scIds[z]);
            float ox = st.get(oxIds[z]);
            float oy = st.get(oyIds[z]);
            int iw = static_cast<int>(frameW * sc);
            int ih = static_cast<int>(frameH * sc);
            int ix = fx + (frameW - iw) / 2 + static_cast<int>(ox * frameW);
            int iy = fy + (frameH - ih) / 2 + static_cast<int>(oy * frameH);
            drawRect(ix, iy, iw, ih, 225, 225, 230);
            drawString(fx + 4, fy + 4, "C" + std::to_string(z + 1), 190, 1);
        }

        // Note that layout calibration stays locked during preset morphing
        drawString(boxX + 10, boxY + boxH - 18, "NOTE: LAYOUT STAYS LOCKED DURING PRESET MORPH", 115, 1);
    }

    void triggerButton(BtnId id, PanelActions& act) {
        switch (id) {
            case BtnId::Kick:    act.requestKick = true; break;
            case BtnId::Mute:    act.toggleMute = true; break;
            case BtnId::Pause:   act.togglePause = true; break;
            case BtnId::Hud:     act.toggleHud = true; break;
            case BtnId::Scan:    act.toggleScan = true; break;
            case BtnId::Align:   act.toggleAlign = true; break;
            case BtnId::Reset:
                act.resetCurrentTab = true;
                act.resetTabIndex = activeTab;
                break;
            case BtnId::SaveCfg: act.commitSave = true; break;
        }
    }

    void applySliderX(int sliderIdx, int mx, ControlState& st) {
        const auto& sl = sliders_[sliderIdx];
        float t = static_cast<float>(mx - sl.barRect.x) / static_cast<float>(std::max(1, sl.barRect.w));
        st.setNorm(kParamMeta[sl.paramIndex].id, t);
    }

    static bool pointInRect(int x, int y, const SDL_Rect& r) {
        return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
    }

    static std::string fmt1(float v) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << v;
        return oss.str();
    }

    static std::string fmtHex8(uint32_t v) {
        std::ostringstream oss;
        oss << std::uppercase << std::hex << std::setw(8) << std::setfill('0') << v;
        return oss.str();
    }

    static std::string formatParamValue(const ParamMeta& m, float val) {
        if (m.id == ParamId::InvertMode) {
            int mode = static_cast<int>(std::lround(val));
            if (mode == 0) return "0:OVL";
            if (mode == 1) return "1:SOL";
            return "2:KCK";
        }
        if (m.integerStep) {
            return std::to_string(static_cast<int>(std::lround(val)));
        }
        std::ostringstream oss;
        int prec = (m.group == ParamGroup::Layout) ? 3 : 2;
        if (m.minVal < 0.0f && val >= 0.0f) oss << "+";
        oss << std::fixed << std::setprecision(prec) << val;
        return oss.str();
    }

    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
        SDL_SetRenderDrawColor(ren_, r, g, b, 255);
        SDL_Rect rc{x, y, w, h};
        SDL_RenderFillRect(ren_, &rc);
    }

    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
        SDL_SetRenderDrawColor(ren_, r, g, b, 255);
        SDL_Rect rc{x, y, w, h};
        SDL_RenderDrawRect(ren_, &rc);
    }

    void drawLine(int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b) {
        SDL_SetRenderDrawColor(ren_, r, g, b, 255);
        SDL_RenderDrawLine(ren_, x0, y0, x1, y1);
    }

    void drawString(int x, int y, const std::string& text, uint8_t shade, int scale) {
        SDL_SetRenderDrawColor(ren_, shade, shade, shade, 255);
        int cx = x;
        for (char c : text) {
            drawGlyph(cx, y, c, scale);
            cx += 6 * scale;
        }
    }

    void drawGlyph(int x, int y, char c, int scale) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        const uint8_t* rows = getGlyph(c);
        for (int r = 0; r < 7; ++r) {
            uint8_t bits = rows[r];
            for (int col = 0; col < 5; ++col) {
                if (bits & (1u << (4 - col))) {
                    SDL_Rect px{x + col * scale, y + r * scale, scale, scale};
                    SDL_RenderFillRect(ren_, &px);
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
            {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
            {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
            {'*', {0x00,0x15,0x0E,0x1F,0x0E,0x15,0x00}},
            {'%', {0x18,0x19,0x02,0x04,0x08,0x13,0x03}},
            {'>', {0x10,0x08,0x04,0x02,0x04,0x08,0x10}},
            {'&', {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}},
            {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
            {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
            {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
            {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
        };
        for (const auto& e : table) {
            if (e.ch == c) return e.rows;
        }
        return blank;
    }

    SDL_Window* win_ = nullptr;
    SDL_Renderer* ren_ = nullptr;
    std::vector<Button> buttons_;
    std::array<SDL_Rect, 3> tabRects_{};
    std::vector<GroupHeader> groupHeaders_;
    std::vector<SliderRow> sliders_;
    std::array<SDL_Rect, kPresetSlots> presetRects_{};
    SDL_Rect morphRect_{};
    SDL_Rect hudCanvasRect_{};

    int draggingSlider_ = -1;
    int draggingHudBlock_ = -1;
    int hudDragOffX_ = 0;
    int hudDragOffY_ = 0;
    int mouseX_ = 0;
    int mouseY_ = 0;
};

}  // namespace lpf
