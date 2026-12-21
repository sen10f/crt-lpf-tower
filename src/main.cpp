#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>

#include "engine.hpp"
#include "panel.hpp"
#include "params.hpp"
#include "renderer.hpp"

using namespace lpf;

namespace {

struct WindowSlot {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    bool fullscreen = false;
};

int clampDisplayIndex(int idx, int numDisplays) {
    if (numDisplays <= 0) return 0;
    return idx < 0 ? 0 : (idx >= numDisplays ? numDisplays - 1 : idx);
}

void moveWindowToDisplay(SDL_Window* win, int displayIdx, bool fullscreen) {
    if (!win) return;
    int numDisplays = SDL_GetNumVideoDisplays();
    int d = clampDisplayIndex(displayIdx, numDisplays);
    SDL_Rect b{};
    if (SDL_GetDisplayBounds(d, &b) != 0) return;

    SDL_SetWindowFullscreen(win, 0);
    if (fullscreen) {
        SDL_SetWindowPosition(win, b.x + 20, b.y + 20);
        SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
    } else {
        int w = std::min(480, std::max(240, b.w - 80));
        int h = (w * 3) / 4;
        SDL_SetWindowSize(win, w, h);
        SDL_SetWindowPosition(win, b.x + (b.w - w) / 2, b.y + (b.h - h) / 2);
    }
}

void syncStateToEngineAndRenderer(const ControlState& st, SedimentEngine& engine,
                                  MonochromeCrtRenderer& renderer) {
    engine.params.bpm.store(st.get(ParamId::Bpm), std::memory_order_relaxed);
    engine.params.gravity.store(st.get(ParamId::Gravity), std::memory_order_relaxed);
    engine.params.density.store(st.get(ParamId::Density), std::memory_order_relaxed);
    engine.params.resonance.store(st.get(ParamId::Resonance), std::memory_order_relaxed);
    engine.params.spaceMix.store(st.get(ParamId::SpaceMix), std::memory_order_relaxed);
    engine.params.droneGain.store(st.get(ParamId::DroneGain), std::memory_order_relaxed);
    engine.params.kickGain.store(st.get(ParamId::KickGain), std::memory_order_relaxed);
    engine.params.masterGain.store(st.get(ParamId::MasterGain), std::memory_order_relaxed);
    engine.params.gap12.store(st.get(ParamId::Gap12), std::memory_order_relaxed);
    engine.params.gap23.store(st.get(ParamId::Gap23), std::memory_order_relaxed);
    engine.params.depthAmt.store(st.get(ParamId::DepthAmt), std::memory_order_relaxed);
    renderer.applyParams(st);
}

std::filesystem::path resolveDefaultConfigPath(const char* argv0) {
    std::error_code ec;
    std::filesystem::path exePath = std::filesystem::weakly_canonical(argv0 ? argv0 : ".", ec);
    if (!ec && exePath.has_parent_path()) {
        auto dir = exePath.parent_path();
        if (dir.filename() == "build" && dir.has_parent_path()) {
            return dir.parent_path() / "params.cfg";
        }
        return dir / "params.cfg";
    }
    return std::filesystem::path("params.cfg");
}

class DisplayRig {
public:
    bool multiMode = false;
    int previewDisplay = 0;
    std::array<int, 3> displayMap = {0, 1, 2};

    ~DisplayRig() { destroy(); }

    void sanitizeDisplayMap() {
        int n = std::max(1, SDL_GetNumVideoDisplays());
        previewDisplay = clampDisplayIndex(previewDisplay, n);
        for (int z = 0; z < 3; ++z) {
            displayMap[z] = clampDisplayIndex(displayMap[z], n);
        }
    }

    bool ownsWindow(Uint32 wid) const {
        if (previewWin_ && SDL_GetWindowID(previewWin_) == wid) return true;
        for (const auto& s : slots_) {
            if (s.win && SDL_GetWindowID(s.win) == wid) return true;
        }
        return false;
    }

    bool create(bool multi, bool startFullscreen = false) {
        destroy();
        multiMode = multi;
        sanitizeDisplayMap();

        if (!multiMode) {
            SDL_Rect b{};
            if (SDL_GetDisplayBounds(previewDisplay, &b) != 0) {
                b = {0, 0, 1280, 960};
            }
            int winH = std::min(930, std::max(540, b.h - 80));
            int winW = static_cast<int>(winH * 0.45f);

            previewWin_ = SDL_CreateWindow(
                "LPF TOWER // 3x MONOCHROME CRT ENGINE",
                b.x + std::max(520, (b.w - winW) / 2), b.y + (b.h - winH) / 2,
                winW, winH, SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
            if (!previewWin_) return false;

            if (startFullscreen) {
                moveWindowToDisplay(previewWin_, previewDisplay, true);
            }

            previewRen_ = SDL_CreateRenderer(
                previewWin_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
            if (!previewRen_) previewRen_ = SDL_CreateRenderer(previewWin_, -1, SDL_RENDERER_SOFTWARE);
            if (!previewRen_) return false;

            SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
            for (int z = 0; z < 3; ++z) {
                previewTex_[z] = SDL_CreateTexture(
                    previewRen_, SDL_PIXELFORMAT_ARGB8888,
                    SDL_TEXTUREACCESS_STREAMING, kCrtW, kCrtH);
                if (!previewTex_[z]) return false;
            }
            return true;
        }

        const char* titles[3] = {
            "CRT 1 [TOP / HIGH]",
            "CRT 2 [MID / LPF]",
            "CRT 3 [BOT / SUB]"
        };

        for (int z = 0; z < 3; ++z) {
            SDL_Rect b{};
            if (SDL_GetDisplayBounds(displayMap[z], &b) != 0) {
                b = {0, 0, 1280, 720};
            }
            int offset = z * 36;
            int posX = b.x + std::max(20, (b.w - 400) / 2 - 40 + offset);
            int posY = b.y + std::max(20, (b.h - 300) / 2 - 40 + offset);

            slots_[z].win = SDL_CreateWindow(
                titles[z], posX, posY, 400, 300,
                SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
            if (!slots_[z].win) return false;

            if (startFullscreen) {
                moveWindowToDisplay(slots_[z].win, displayMap[z], true);
                slots_[z].fullscreen = true;
            }

            slots_[z].ren = SDL_CreateRenderer(
                slots_[z].win, -1,
                SDL_RENDERER_ACCELERATED | (z == 0 ? SDL_RENDERER_PRESENTVSYNC : 0));
            if (!slots_[z].ren) {
                slots_[z].ren = SDL_CreateRenderer(slots_[z].win, -1, SDL_RENDERER_SOFTWARE);
            }
            if (!slots_[z].ren) return false;

            slots_[z].tex = SDL_CreateTexture(
                slots_[z].ren, SDL_PIXELFORMAT_ARGB8888,
                SDL_TEXTUREACCESS_STREAMING, kCrtW, kCrtH);
            if (!slots_[z].tex) return false;
        }
        return true;
    }

    void cycleCrtDisplay(int zone) {
        if (zone < 0 || zone > 2) return;
        int n = std::max(1, SDL_GetNumVideoDisplays());
        displayMap[zone] = (displayMap[zone] + 1) % n;
        if (multiMode && slots_[zone].win) {
            moveWindowToDisplay(slots_[zone].win, displayMap[zone], slots_[zone].fullscreen);
        }
    }

    void cyclePreviewDisplay() {
        int n = std::max(1, SDL_GetNumVideoDisplays());
        previewDisplay = (previewDisplay + 1) % n;
        if (!multiMode && previewWin_) {
            bool isFs = (SDL_GetWindowFlags(previewWin_) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
            moveWindowToDisplay(previewWin_, previewDisplay, isFs);
        }
    }

    void toggleFullscreenForWindow(Uint32 windowID) {
        if (!multiMode) {
            if (!previewWin_) return;
            bool isFs = (SDL_GetWindowFlags(previewWin_) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
            moveWindowToDisplay(previewWin_, previewDisplay, !isFs);
            return;
        }
        for (int z = 0; z < 3; ++z) {
            auto& s = slots_[z];
            if (s.win && SDL_GetWindowID(s.win) == windowID) {
                s.fullscreen = !s.fullscreen;
                moveWindowToDisplay(s.win, displayMap[z], s.fullscreen);
                break;
            }
        }
    }

    void deployAllFullscreen(bool enable) {
        if (!multiMode) {
            if (enable) create(true, true);
            return;
        }
        sanitizeDisplayMap();
        for (int z = 0; z < 3; ++z) {
            if (!slots_[z].win) continue;
            slots_[z].fullscreen = enable;
            moveWindowToDisplay(slots_[z].win, displayMap[z], enable);
        }
    }

    static SDL_Rect applyCrtTransform(const SDL_Rect& base, float offX, float offY, float scale) {
        int dstW = std::max(16, static_cast<int>(std::lround(base.w * scale)));
        int dstH = std::max(16, static_cast<int>(std::lround(base.h * scale)));
        int dstX = base.x + (base.w - dstW) / 2 + static_cast<int>(std::lround(offX * base.w));
        int dstY = base.y + (base.h - dstH) / 2 + static_cast<int>(std::lround(offY * base.h));
        return SDL_Rect{dstX, dstY, dstW, dstH};
    }

    void present(const MonochromeCrtRenderer& renderer, const ControlState& st) {
        const std::array<float, 3> offX = {
            st.get(ParamId::Crt1OffX), st.get(ParamId::Crt2OffX), st.get(ParamId::Crt3OffX)
        };
        const std::array<float, 3> offY = {
            st.get(ParamId::Crt1OffY), st.get(ParamId::Crt2OffY), st.get(ParamId::Crt3OffY)
        };
        const std::array<float, 3> sc = {
            st.get(ParamId::Crt1Scale), st.get(ParamId::Crt2Scale), st.get(ParamId::Crt3Scale)
        };

        if (!multiMode) {
            int w = 0, h = 0;
            SDL_GetRendererOutputSize(previewRen_, &w, &h);
            SDL_SetRenderDrawColor(previewRen_, 8, 8, 8, 255);
            SDL_RenderClear(previewRen_);

            float gap12 = st.get(ParamId::Gap12);
            float gap23 = st.get(ParamId::Gap23);
            float totalUnits = 3.0f + gap12 + gap23;

            int outerPad = 14;
            int availH = std::max(60, h - outerPad * 2);
            int crtH = std::max(40, static_cast<int>(availH / totalUnits));
            int crtW = (crtH * 4) / 3;
            if (crtW > w - outerPad * 2) {
                crtW = std::max(80, w - outerPad * 2);
                crtH = (crtW * 3) / 4;
            }

            int g12Px = static_cast<int>(std::lround(gap12 * crtH));
            int g23Px = static_cast<int>(std::lround(gap23 * crtH));
            int totalH = crtH * 3 + g12Px + g23Px;
            int startX = (w - crtW) / 2;
            int startY = (h - totalH) / 2;
            const std::array<int, 3> yStarts = {
                startY,
                startY + crtH + g12Px,
                startY + crtH * 2 + g12Px + g23Px
            };

            for (int z = 0; z < 3; ++z) {
                SDL_UpdateTexture(previewTex_[z], nullptr, renderer.pixels(z), kCrtW * sizeof(uint32_t));
                SDL_Rect slot{startX, yStarts[z], crtW, crtH};

                SDL_Rect chassis{slot.x - 4, slot.y - 4, slot.w + 8, slot.h + 8};
                SDL_SetRenderDrawColor(previewRen_, 26, 26, 26, 255);
                SDL_RenderFillRect(previewRen_, &chassis);
                SDL_SetRenderDrawColor(previewRen_, 64, 64, 64, 255);
                SDL_RenderDrawRect(previewRen_, &chassis);

                SDL_RenderSetClipRect(previewRen_, &slot);
                SDL_SetRenderDrawColor(previewRen_, 0, 0, 0, 255);
                SDL_RenderFillRect(previewRen_, &slot);
                SDL_Rect dst = applyCrtTransform(slot, offX[z], offY[z], sc[z]);
                SDL_RenderCopy(previewRen_, previewTex_[z], nullptr, &dst);
                SDL_RenderSetClipRect(previewRen_, nullptr);
            }
            SDL_RenderPresent(previewRen_);
            return;
        }

        for (int z = 0; z < 3; ++z) {
            if (!slots_[z].ren || !slots_[z].tex) continue;
            int ow = 0, oh = 0;
            SDL_GetRendererOutputSize(slots_[z].ren, &ow, &oh);
            SDL_Rect full{0, 0, ow, oh};
            SDL_Rect dst = applyCrtTransform(full, offX[z], offY[z], sc[z]);

            SDL_UpdateTexture(slots_[z].tex, nullptr, renderer.pixels(z), kCrtW * sizeof(uint32_t));
            SDL_SetRenderDrawColor(slots_[z].ren, 0, 0, 0, 255);
            SDL_RenderClear(slots_[z].ren);
            SDL_RenderCopy(slots_[z].ren, slots_[z].tex, nullptr, &dst);
            SDL_RenderPresent(slots_[z].ren);
        }
    }

    void destroy() {
        for (int z = 0; z < 3; ++z) {
            if (previewTex_[z]) { SDL_DestroyTexture(previewTex_[z]); previewTex_[z] = nullptr; }
            if (slots_[z].tex) { SDL_DestroyTexture(slots_[z].tex); slots_[z].tex = nullptr; }
            if (slots_[z].ren) { SDL_DestroyRenderer(slots_[z].ren); slots_[z].ren = nullptr; }
            if (slots_[z].win) { SDL_DestroyWindow(slots_[z].win); slots_[z].win = nullptr; }
            slots_[z].fullscreen = false;
        }
        if (previewRen_) { SDL_DestroyRenderer(previewRen_); previewRen_ = nullptr; }
        if (previewWin_) { SDL_DestroyWindow(previewWin_); previewWin_ = nullptr; }
    }

private:
    SDL_Window* previewWin_ = nullptr;
    SDL_Renderer* previewRen_ = nullptr;
    std::array<SDL_Texture*, 3> previewTex_{nullptr, nullptr, nullptr};
    std::array<WindowSlot, 3> slots_{};
};

void audioCallback(void* userdata, Uint8* stream, int len) {
    auto* engine = static_cast<SedimentEngine*>(userdata);
    auto* out = reinterpret_cast<float*>(stream);
    int frames = len / static_cast<int>(sizeof(float) * 2);
    engine->processAudio(out, frames);
}

std::string fmt1(float v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << v;
    return oss.str();
}

std::string fmt2(float v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << v;
    return oss.str();
}

std::string fmtPadInt(uint32_t v, int width) {
    std::ostringstream oss;
    oss << std::setw(width) << std::setfill('0') << v;
    return oss.str();
}

std::string fmtTimeMMSS(float sec) {
    int totalTenths = std::max(0, static_cast<int>(sec * 10.0f));
    int tenths = totalTenths % 10;
    int totalSec = totalTenths / 10;
    int mins = (totalSec / 60) % 100;
    int secs = totalSec % 60;
    return fmtPadInt(static_cast<uint32_t>(mins), 2) + ":" +
           fmtPadInt(static_cast<uint32_t>(secs), 2) + "." +
           std::to_string(tenths);
}

std::string fmtHex8(uint32_t v) {
    std::ostringstream oss;
    oss << std::uppercase << std::hex << std::setw(8) << std::setfill('0') << v;
    return oss.str();
}

uint32_t makeRandomSeed() {
    std::random_device rd;
    uint32_t s = rd() ^ (rd() << 16);
    return (s != 0) ? s : 0x5EED1234u;
}

bool parseDisplayTriple(const char* arg, std::array<int, 3>& out) {
    int a = 0, b = 0, c = 0;
    if (std::sscanf(arg, "%d,%d,%d", &a, &b, &c) == 3) {
        out = {a, b, c};
        return true;
    }
    return false;
}

void printDisplayList() {
    int n = SDL_GetNumVideoDisplays();
    std::cout << "Connected displays (" << n << "):\n";
    for (int i = 0; i < n; ++i) {
        SDL_Rect b{};
        SDL_GetDisplayBounds(i, &b);
        const char* name = SDL_GetDisplayName(i);
        std::cout << "  [" << i << "] " << (name ? name : "Display")
                  << "  " << b.w << "x" << b.h
                  << " @(" << b.x << "," << b.y << ")\n";
    }
}

int runSmokeTest() {
    SedimentEngine engine;
    MonochromeCrtRenderer renderer;
    ControlState state;
    RenderSnapshot snap;
    std::array<float, 512 * 2> audioBuf{};

    // 1. Test config save/load + layout preservation during preset morph
    std::error_code ec;
    auto tmpDir = std::filesystem::temp_directory_path(ec) / "lpf_tower_smoke";
    auto tmpCfg = tmpDir / "params.cfg";
    ConfigManager cfg;
    cfg.init(tmpCfg);
    state.set(ParamId::Bpm, 108.0f);
    state.set(ParamId::InvertMode, 1.0f);
    state.set(ParamId::Gap12, 0.25f);
    state.set(ParamId::Crt2OffX, 0.06f);
    if (!cfg.saveMain(state)) {
        std::cerr << "FAIL: config save\n";
        return 4;
    }
    ControlState reloaded;
    if (!loadConfigFile(tmpCfg, reloaded) ||
        std::abs(reloaded.get(ParamId::Bpm) - 108.0f) > 0.1f ||
        std::abs(reloaded.get(ParamId::Gap12) - 0.25f) > 0.005f ||
        std::abs(reloaded.get(ParamId::Crt2OffX) - 0.06f) > 0.005f) {
        std::cerr << "FAIL: config reload mismatch\n";
        return 5;
    }
    cfg.storePreset(0, state);
    state.set(ParamId::Bpm, 132.0f);
    state.set(ParamId::ScopeGain, 1.4f);
    cfg.storePreset(1, state);
    // Change physical layout after storing presets and verify morph preserves it
    state.set(ParamId::Gap12, 0.31f);
    if (!cfg.toggleMorph(state)) {
        std::cerr << "FAIL: morph activation\n";
        return 6;
    }
    cfg.stepMorph(state, 5.0f);
    if (std::abs(state.get(ParamId::Gap12) - 0.31f) > 0.001f) {
        std::cerr << "FAIL: morph overwrote physical layout\n";
        return 7;
    }
    std::filesystem::remove_all(tmpDir, ec);

    // 2. Audio + all 3 invert modes + alignment grid rendering smoke test
    state.resetDefaults();
    float peak = 0.0f;
    for (int step = 0; step < 240; ++step) {
        if (step == 60) engine.requestKick();
        if (step == 100) state.set(ParamId::InvertMode, 1.0f);
        if (step == 160) state.set(ParamId::InvertMode, 2.0f);
        renderer.alignmentGrid = (step >= 200);
        syncStateToEngineAndRenderer(state, engine, renderer);
        engine.processAudio(audioBuf.data(), 512);
        for (float s : audioBuf) {
            if (!std::isfinite(s)) {
                std::cerr << "FAIL: non-finite audio sample\n";
                return 2;
            }
            peak = std::max(peak, std::abs(s));
        }
        engine.copySnapshot(snap);
        renderer.render(snap, 1.0f / 60.0f);
    }
    std::cout << "SMOKE_OK peak=" << peak
              << " grains=" << snap.activeGrains
              << " pressure=" << snap.pressure
              << " chord=" << kChords[snap.chordIndex].name << "\n";
    return (peak > 0.001f && peak <= 1.05f) ? 0 : 3;
}

}  // namespace

int main(int argc, char** argv) {
    bool startMulti = false;
    bool startFullscreen = false;
    bool smokeTest = false;
    bool listDisplays = false;
    bool rawCrt = false;
    bool customMap = false;
    bool openPanelOnStart = true;
    bool startHudOn = true;
    bool hasCustomSeed = false;
    uint32_t customSeed = 0;
    int previewDispArg = 0;
    int panelDispArg = 0;
    std::array<int, 3> mapArg = {0, 1, 2};
    std::filesystem::path configPath = resolveDefaultConfigPath(argc > 0 ? argv[0] : nullptr);

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--multi") == 0) {
            startMulti = true;
        } else if (std::strcmp(argv[i], "--fullscreen") == 0 || std::strcmp(argv[i], "--fs") == 0) {
            startFullscreen = true;
        } else if (std::strcmp(argv[i], "--smoke") == 0) {
            smokeTest = true;
        } else if (std::strcmp(argv[i], "--list-displays") == 0) {
            listDisplays = true;
        } else if (std::strcmp(argv[i], "--raw") == 0) {
            rawCrt = true;
        } else if (std::strcmp(argv[i], "--no-panel") == 0) {
            openPanelOnStart = false;
        } else if (std::strcmp(argv[i], "--no-hud") == 0) {
            startHudOn = false;
        } else if (std::strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            unsigned long parsed = std::strtoul(argv[++i], nullptr, 0);
            customSeed = static_cast<uint32_t>(parsed != 0 ? parsed : 1ul);
            hasCustomSeed = true;
        } else if (std::strcmp(argv[i], "--panel-display") == 0 && i + 1 < argc) {
            panelDispArg = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            configPath = argv[++i];
        } else if (std::strcmp(argv[i], "--displays") == 0 && i + 1 < argc) {
            if (parseDisplayTriple(argv[++i], mapArg)) {
                customMap = true;
                startMulti = true;
                startFullscreen = true;
            } else {
                std::cerr << "Invalid --displays format. Use: --displays 1,2,3\n";
                return 1;
            }
        } else if (std::strcmp(argv[i], "--display") == 0 && i + 1 < argc) {
            previewDispArg = std::atoi(argv[++i]);
            startFullscreen = true;
        } else if (std::strcmp(argv[i], "--windowed") == 0) {
            startFullscreen = false;
        }
    }

    if (smokeTest) {
        return runSmokeTest();
    }

    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        std::cerr << "SDL_Init error: " << SDL_GetError() << "\n";
        return 1;
    }

    if (listDisplays) {
        printDisplayList();
        SDL_Quit();
        return 0;
    }

    uint32_t initialSeed = hasCustomSeed ? customSeed : makeRandomSeed();
    SedimentEngine engine(initialSeed);
    std::cout << "SEED=0x" << fmtHex8(initialSeed) << "\n";
    MonochromeCrtRenderer renderer;
    renderer.scanlinePreview = !rawCrt;

    ControlState state;
    ConfigManager cfg;
    cfg.init(configPath);
    cfg.loadOrCreateMain(state);
    syncStateToEngineAndRenderer(state, engine, renderer);

    DisplayRig rig;
    rig.previewDisplay = previewDispArg;
    if (customMap) {
        rig.displayMap = mapArg;
    } else {
        int n = SDL_GetNumVideoDisplays();
        if (n >= 4) {
            rig.displayMap = {1, 2, 3};
        } else {
            rig.displayMap = {0, std::min(1, n - 1), std::min(2, n - 1)};
        }
    }

    if (!rig.create(startMulti, startFullscreen)) {
        std::cerr << "Window/Renderer creation failed: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 1;
    }

    ControlPanel panel;
    if (openPanelOnStart) {
        panel.open(panelDispArg);
    }

    SDL_AudioSpec want{}, have{};
    want.freq = kSampleRate;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = audioCallback;
    want.userdata = &engine;

    SDL_AudioDeviceID audioDev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (audioDev == 0) {
        std::cerr << "Warning: SDL_OpenAudioDevice failed (" << SDL_GetError()
                  << "). Running visuals without audio.\n";
    } else {
        SDL_PauseAudioDevice(audioDev, 0);
    }

    bool running = true;
    bool showHud = startHudOn;
    RenderSnapshot snap;
    Uint64 prevCounter = SDL_GetPerformanceCounter();
    const double invFreq = 1.0 / static_cast<double>(SDL_GetPerformanceFrequency());
    float fpsSmooth = 60.0f;
    uint32_t frameCounter = 0;

    while (running) {
        PanelActions pAct;
        bool stateDirty = false;
        bool saveAfterKeys = false;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                running = false;
                continue;
            }
            if (panel.handleEvent(ev, state, pAct)) {
                continue;
            }
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                if (rig.ownsWindow(ev.window.windowID)) {
                    running = false;
                }
            } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                bool shift = (ev.key.keysym.mod & KMOD_SHIFT) != 0;
                bool ctrl = (ev.key.keysym.mod & KMOD_CTRL) != 0;
                switch (ev.key.keysym.sym) {
                    case SDLK_ESCAPE:
                        running = false;
                        break;
                    case SDLK_SPACE: {
                        bool p = engine.params.paused.load();
                        engine.params.paused.store(!p);
                        break;
                    }
                    case SDLK_k:
                        engine.requestKick();
                        break;
                    case SDLK_e: {
                        uint32_t ns = makeRandomSeed();
                        engine.requestReseed(ns);
                        std::cout << "RESEED=0x" << fmtHex8(ns) << "\n";
                        break;
                    }
                    case SDLK_m: {
                        bool m = engine.params.muted.load();
                        engine.params.muted.store(!m);
                        break;
                    }
                    case SDLK_h:
                        showHud = !showHud;
                        break;
                    case SDLK_l:
                        renderer.alignmentGrid = !renderer.alignmentGrid;
                        break;
                    case SDLK_p:
                        if (panel.isOpen()) panel.destroy();
                        else panel.open(panelDispArg);
                        break;
                    case SDLK_s:
                        if (ctrl) {
                            saveAfterKeys = true;
                        } else {
                            renderer.scanlinePreview = !renderer.scanlinePreview;
                        }
                        break;
                    case SDLK_g:
                        state.set(ParamId::Gravity, state.get(ParamId::Gravity) + (shift ? -0.2f : 0.2f));
                        stateDirty = saveAfterKeys = true;
                        break;
                    case SDLK_d:
                        state.set(ParamId::Density, state.get(ParamId::Density) + (shift ? -0.2f : 0.2f));
                        stateDirty = saveAfterKeys = true;
                        break;
                    case SDLK_r:
                        state.set(ParamId::Resonance, state.get(ParamId::Resonance) + (shift ? -0.4f : 0.4f));
                        stateDirty = saveAfterKeys = true;
                        break;
                    case SDLK_w:
                        state.set(ParamId::SpaceMix, state.get(ParamId::SpaceMix) + (shift ? -0.1f : 0.1f));
                        stateDirty = saveAfterKeys = true;
                        break;
                    case SDLK_t: {
                        float delta = shift ? -0.15f : 0.15f;
                        state.set(ParamId::TrailTop, state.get(ParamId::TrailTop) + delta);
                        state.set(ParamId::TrailMid, state.get(ParamId::TrailMid) + delta);
                        state.set(ParamId::TrailBot, state.get(ParamId::TrailBot) + delta);
                        stateDirty = saveAfterKeys = true;
                        break;
                    }
                    case SDLK_TAB:
                        rig.create(!rig.multiMode, false);
                        break;
                    case SDLK_f:
                        rig.toggleFullscreenForWindow(ev.key.windowID);
                        break;
                    case SDLK_a:
                        rig.deployAllFullscreen(!shift);
                        break;
                    case SDLK_0:
                        rig.cyclePreviewDisplay();
                        break;
                    case SDLK_1:
                        rig.cycleCrtDisplay(0);
                        break;
                    case SDLK_2:
                        rig.cycleCrtDisplay(1);
                        break;
                    case SDLK_3:
                        rig.cycleCrtDisplay(2);
                        break;
                    case SDLK_F1:
                    case SDLK_F2:
                    case SDLK_F3:
                    case SDLK_F4:
                    case SDLK_F5: {
                        int slot = static_cast<int>(ev.key.keysym.sym - SDLK_F1);
                        if (shift) cfg.storePreset(slot, state);
                        else if (cfg.recallPreset(slot, state, true)) stateDirty = true;
                        break;
                    }
                    default:
                        break;
                }
            }
        }

        // Apply control panel actions
        if (pAct.requestKick) engine.requestKick();
        if (pAct.requestReseed) {
            uint32_t ns = makeRandomSeed();
            engine.requestReseed(ns);
            std::cout << "RESEED=0x" << fmtHex8(ns) << "\n";
        }
        if (pAct.toggleMute) engine.params.muted.store(!engine.params.muted.load());
        if (pAct.togglePause) engine.params.paused.store(!engine.params.paused.load());
        if (pAct.toggleHud) showHud = !showHud;
        if (pAct.toggleScan) renderer.scanlinePreview = !renderer.scanlinePreview;
        if (pAct.toggleAlign) renderer.alignmentGrid = !renderer.alignmentGrid;
        if (pAct.resetCurrentTab) {
            if (pAct.resetTabIndex == 1) {
                state.resetGroup(ParamGroup::Layout);
            } else if (pAct.resetTabIndex == 2) {
                state.resetGroup(ParamGroup::Hud);
            } else {
                state.resetGroup(ParamGroup::Audio);
                state.resetGroup(ParamGroup::Visual);
                state.resetGroup(ParamGroup::CrtMorph);
                cfg.morphEnabled = false;
            }
            stateDirty = true;
            saveAfterKeys = true;
        }
        if (pAct.storePreset >= 0) cfg.storePreset(pAct.storePreset, state);
        if (pAct.recallPreset >= 0 && cfg.recallPreset(pAct.recallPreset, state, true)) {
            stateDirty = true;
        }
        if (pAct.toggleMorph) cfg.toggleMorph(state);
        if (pAct.changedLive) {
            cfg.morphEnabled = false;
            stateDirty = true;
        }
        if (pAct.commitSave) saveAfterKeys = true;

        Uint64 now = SDL_GetPerformanceCounter();
        float dt = static_cast<float>((now - prevCounter) * invFreq);
        prevCounter = now;
        dt = clampf(dt, 0.001f, 0.05f);
        float instFps = 1.0f / std::max(0.001f, dt);
        fpsSmooth = fpsSmooth * 0.90f + instFps * 0.10f;
        ++frameCounter;

        // Hot-reload params.cfg if edited externally
        if (cfg.pollHotReload(state, dt)) {
            stateDirty = true;
        }

        // Step smooth preset auto-morphing if enabled
        if (cfg.stepMorph(state, dt)) {
            stateDirty = true;
        }

        if (stateDirty) {
            syncStateToEngineAndRenderer(state, engine, renderer);
        }
        if (saveAfterKeys) {
            cfg.saveMain(state);
        }

        if (audioDev == 0) {
            std::array<float, 512 * 2> dummy{};
            engine.processAudio(dummy.data(), 512);
        }

        engine.copySnapshot(snap);
        renderer.render(snap, dt);

        // Full telemetry HUD rendered strictly on the top monitor (CRT 1) with user-configurable block positions
        if (showHud) {
            int nDisp = SDL_GetNumVideoDisplays();
            uint8_t hiShade = static_cast<uint8_t>(clampf(state.get(ParamId::HudBright), 0.15f, 1.0f) * 255.0f);
            uint8_t midShade = static_cast<uint8_t>(hiShade * 0.78f);

            int invMode = static_cast<int>(std::lround(state.get(ParamId::InvertMode)));
            const char* invLbl = (invMode == 0) ? "OVL" : (invMode == 1 ? "SOL" : "KCK");
            std::string runTag = engine.params.paused.load() ? "PAUS"
                                 : (engine.params.muted.load() ? "MUTE"
                                    : (cfg.morphEnabled ? ("M->P" + std::to_string(cfg.morphTargetSlot() + 1)) : "RUN"));

            uint32_t barNum = (snap.stepIndex / 16) + 1;
            uint32_t beatNum = ((snap.stepIndex % 16) / 4) + 1;
            int bpmInt = static_cast<int>(std::lround(state.get(ParamId::Bpm)));

            // Block 1: SYS (Seed, Time, Bar.Beat, Chord, BPM, FPS, Mode/State)
            int sx = static_cast<int>(std::lround(state.get(ParamId::HudSysX)));
            int sy = static_cast<int>(std::lround(state.get(ParamId::HudSysY)));
            renderer.drawText(0, sx, sy,
                              "SEED:" + fmtHex8(snap.seed) + " " + fmtTimeMMSS(snap.simTime), hiShade);
            renderer.drawText(0, sx, sy + 9,
                              "BAR:" + fmtPadInt(barNum, 3) + "." + std::to_string(beatNum) + " " +
                              std::string(kChords[snap.chordIndex].name) + " " + std::to_string(bpmInt) + "BPM", hiShade);
            renderer.drawText(0, sx, sy + 18,
                              "FPS:" + fmtPadInt(static_cast<uint32_t>(std::lround(fpsSmooth)), 2) +
                              " " + invLbl + " [" + runTag + "]", midShade);

            // Block 2: DSP (Cutoff, Q, Peak, Drone Hz, Duck, Band RMS, Audio Params)
            int dx = static_cast<int>(std::lround(state.get(ParamId::HudDspX)));
            int dy = static_cast<int>(std::lround(state.get(ParamId::HudDspY)));
            int fcInt = static_cast<int>(std::lround(snap.avgCutoffHz));
            renderer.drawText(0, dx, dy,
                              "FC:" + std::to_string(fcInt) + "HZ Q:" + fmt1(state.get(ParamId::Resonance)) +
                              " PK:" + fmt2(snap.masterPeak), hiShade);
            renderer.drawText(0, dx, dy + 9,
                              "DRN:" + fmt1(snap.droneFreqHz) + "HZ DCK:" + fmt2(snap.duckEnv), midShade);
            renderer.drawText(0, dx, dy + 18,
                              "H:" + fmt2(snap.rms[0]) + " M:" + fmt2(snap.rms[1]) + " L:" + fmt2(snap.rms[2]), hiShade);
            renderer.drawText(0, dx, dy + 27,
                              "G:" + fmt1(state.get(ParamId::Gravity)) + " D:" + fmt1(state.get(ParamId::Density)) +
                              " W:" + fmt2(state.get(ParamId::SpaceMix)) + " K:" + fmt1(state.get(ParamId::KickGain)), midShade);

            // Block 3: PHY (Grains, Falling/Vapor, Pressure, Sediment Avg/Max, Kick, Bezel Gaps)
            int px = static_cast<int>(std::lround(state.get(ParamId::HudPhyX)));
            int py = static_cast<int>(std::lround(state.get(ParamId::HudPhyY)));
            renderer.drawText(0, px, py,
                              "GRN:" + fmtPadInt(static_cast<uint32_t>(snap.activeGrains), 2) + "/" +
                              std::to_string(kMaxGrains) + " F:" + fmtPadInt(static_cast<uint32_t>(snap.fallingGrains), 2) +
                              " V:" + fmtPadInt(static_cast<uint32_t>(snap.vaporGrains), 2), hiShade);
            renderer.drawText(0, px, py + 9,
                              "PRS:" + fmt2(snap.pressure) + " SED:" + fmt2(snap.sedimentAvg) + "/" + fmt2(snap.sedimentMax), midShade);
            renderer.drawText(0, px, py + 18,
                              "KCK:" + fmt2(snap.kickImpact) + " GAP:" + fmt2(state.get(ParamId::Gap12)) + "/" + fmt2(state.get(ParamId::Gap23)), midShade);

            // Block 4: GFX (Layer Gains, Invert, Trails, Gamma, Displays, Frame)
            int gx = static_cast<int>(std::lround(state.get(ParamId::HudGfxX)));
            int gy = static_cast<int>(std::lround(state.get(ParamId::HudGfxY)));
            renderer.drawText(0, gx, gy,
                              "WV:" + fmt1(state.get(ParamId::ScopeGain)) + " GR:" + fmt1(state.get(ParamId::GrainGain)) +
                              "/" + fmt1(state.get(ParamId::GrainSize)) + " SD:" + fmt1(state.get(ParamId::SedimentGain)), midShade);
            renderer.drawText(0, gx, gy + 9,
                              "SH:" + fmt1(state.get(ParamId::ShockGain)) + " IN:" + fmt1(state.get(ParamId::InvertAmt)) +
                              " DP:" + fmt1(state.get(ParamId::DepthAmt)) + " GM:" + fmt1(state.get(ParamId::Gamma)), midShade);
            renderer.drawText(0, gx, gy + 18,
                              "TR:" + fmt1(state.get(ParamId::TrailTop)) + "/" + fmt1(state.get(ParamId::TrailMid)) +
                              "/" + fmt1(state.get(ParamId::TrailBot)) + " C:" + fmt1(state.get(ParamId::Crt1Gain)) +
                              "/" + fmt1(state.get(ParamId::Crt2Gain)) + "/" + fmt1(state.get(ParamId::Crt3Gain)), midShade);
            renderer.drawText(0, gx, gy + 27,
                              "D[" + std::to_string(rig.displayMap[0]) + "," + std::to_string(rig.displayMap[1]) + "," +
                              std::to_string(rig.displayMap[2]) + "]/" + std::to_string(nDisp) +
                              " F:" + fmtPadInt(frameCounter % 1000000u, 6), hiShade);
        }

        rig.present(renderer, state);
        if (panel.isOpen()) {
            panel.render(state, cfg, snap,
                         engine.params.muted.load(),
                         engine.params.paused.load(),
                         showHud, renderer.scanlinePreview,
                         renderer.alignmentGrid,
                         kChords[snap.chordIndex].name);
        }
        SDL_Delay(1);
    }

    if (audioDev != 0) SDL_CloseAudioDevice(audioDev);
    panel.destroy();
    rig.destroy();
    SDL_Quit();
    return 0;
}
