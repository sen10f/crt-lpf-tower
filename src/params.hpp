#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace lpf {

enum class ParamId : int {
    // Audio
    Bpm = 0,
    Gravity,
    Density,
    Resonance,
    SpaceMix,
    DroneGain,
    KickGain,
    MasterGain,
    // Visual
    ScopeGain,
    GrainGain,
    GrainSize,
    SedimentGain,
    ShockGain,
    InvertAmt,
    InvertMode,  // 0=Overlap, 1=Solarize, 2=Overlap+KickInvert
    DepthAmt,    // 0=Flat 2D .. 1=3D Parallax/Spiral/Focus .. 1.8=Deep
    TrailTop,
    TrailMid,
    TrailBot,
    // CRT Calibration & Morph
    Crt1Gain,
    Crt2Gain,
    Crt3Gain,
    Gamma,
    MorphSec,
    // Physical 3-CRT Layout & Bezel Calibration (preserved across preset morphs)
    Gap12,
    Gap23,
    Crt1OffX,
    Crt1OffY,
    Crt1Scale,
    Crt2OffX,
    Crt2OffY,
    Crt2Scale,
    Crt3OffX,
    Crt3OffY,
    Crt3Scale,
    // HUD Layout (CRT1 only; preserved across preset morphs)
    HudBright,
    HudSysX,
    HudSysY,
    HudDspX,
    HudDspY,
    HudPhyX,
    HudPhyY,
    HudGfxX,
    HudGfxY,
    Count
};

constexpr int kParamCount = static_cast<int>(ParamId::Count);
constexpr int kPresetSlots = 5;

enum class ParamGroup : int {
    Audio = 0,
    Visual = 1,
    CrtMorph = 2,
    Layout = 3,
    Hud = 4
};

struct ParamMeta {
    ParamId id;
    const char* key;
    const char* label;
    ParamGroup group;
    float minVal;
    float maxVal;
    float defVal;
    bool integerStep;
};

constexpr std::array<ParamMeta, kParamCount> kParamMeta = {{
    {ParamId::Bpm,          "bpm",           "BPM",          ParamGroup::Audio,    60.0f,  160.0f, 120.0f, true},
    {ParamId::Gravity,      "gravity",       "GRAVITY",      ParamGroup::Audio,     0.3f,   2.5f,   1.0f, false},
    {ParamId::Density,      "density",       "DENSITY",      ParamGroup::Audio,     0.0f,   2.5f,   1.0f, false},
    {ParamId::Resonance,    "resonance",     "RESONANCE",    ParamGroup::Audio,     0.7f,   5.5f,   2.1f, false},
    {ParamId::SpaceMix,     "space_mix",     "SPACE WET",    ParamGroup::Audio,     0.0f,   0.85f,  0.42f, false},
    {ParamId::DroneGain,    "drone_gain",    "DRONE",        ParamGroup::Audio,     0.0f,   2.0f,   1.0f, false},
    {ParamId::KickGain,     "kick_gain",     "KICK",         ParamGroup::Audio,     0.0f,   1.8f,   1.0f, false},
    {ParamId::MasterGain,   "master_gain",   "MASTER",       ParamGroup::Audio,     0.0f,   1.0f,   0.82f, false},

    {ParamId::ScopeGain,    "scope_gain",    "WAVEFORM",     ParamGroup::Visual,    0.0f,   2.0f,   1.0f, false},
    {ParamId::GrainGain,    "grain_gain",    "GRAIN BRT",    ParamGroup::Visual,    0.0f,   2.0f,   1.0f, false},
    {ParamId::GrainSize,    "grain_size",    "GRAIN SIZE",   ParamGroup::Visual,    0.3f,   2.5f,   1.0f, false},
    {ParamId::SedimentGain, "sediment_gain", "SEDIMENT",     ParamGroup::Visual,    0.0f,   2.0f,   1.0f, false},
    {ParamId::ShockGain,    "shock_gain",    "SHOCKWAVE",    ParamGroup::Visual,    0.0f,   2.0f,   1.0f, false},
    {ParamId::InvertAmt,    "invert_amt",    "INVERT AMT",   ParamGroup::Visual,    0.0f,   1.5f,   1.0f, false},
    {ParamId::InvertMode,   "invert_mode",   "INV MODE",     ParamGroup::Visual,    0.0f,   2.0f,   0.0f, true},
    {ParamId::DepthAmt,     "depth_amt",     "DEPTH 3D",     ParamGroup::Visual,    0.0f,   1.8f,   1.0f, false},
    {ParamId::TrailTop,     "trail_top",     "TRAIL TOP",    ParamGroup::Visual,    0.2f,   2.5f,   1.0f, false},
    {ParamId::TrailMid,     "trail_mid",     "TRAIL MID",    ParamGroup::Visual,    0.2f,   2.5f,   1.0f, false},
    {ParamId::TrailBot,     "trail_bot",     "TRAIL BOT",    ParamGroup::Visual,    0.2f,   2.5f,   1.0f, false},

    {ParamId::Crt1Gain,     "crt1_gain",     "CRT1 GAIN",    ParamGroup::CrtMorph,  0.2f,   1.8f,   1.0f, false},
    {ParamId::Crt2Gain,     "crt2_gain",     "CRT2 GAIN",    ParamGroup::CrtMorph,  0.2f,   1.8f,   1.0f, false},
    {ParamId::Crt3Gain,     "crt3_gain",     "CRT3 GAIN",    ParamGroup::CrtMorph,  0.2f,   1.8f,   1.0f, false},
    {ParamId::Gamma,        "gamma",         "GAMMA",        ParamGroup::CrtMorph,  0.5f,   2.0f,   1.0f, false},
    {ParamId::MorphSec,     "morph_sec",     "MORPH SEC",    ParamGroup::CrtMorph,  4.0f, 120.0f,  24.0f, false},

    {ParamId::Gap12,        "gap_12",        "BEZEL 1-2",    ParamGroup::Layout,    0.0f,   0.60f,  0.12f, false},
    {ParamId::Gap23,        "gap_23",        "BEZEL 2-3",    ParamGroup::Layout,    0.0f,   0.60f,  0.12f, false},
    {ParamId::Crt1OffX,     "crt1_off_x",    "CRT1 OFF X",   ParamGroup::Layout,   -0.25f,  0.25f,  0.0f, false},
    {ParamId::Crt1OffY,     "crt1_off_y",    "CRT1 OFF Y",   ParamGroup::Layout,   -0.25f,  0.25f,  0.0f, false},
    {ParamId::Crt1Scale,    "crt1_scale",    "CRT1 SCALE",   ParamGroup::Layout,    0.65f,  1.35f,  1.0f, false},
    {ParamId::Crt2OffX,     "crt2_off_x",    "CRT2 OFF X",   ParamGroup::Layout,   -0.25f,  0.25f,  0.0f, false},
    {ParamId::Crt2OffY,     "crt2_off_y",    "CRT2 OFF Y",   ParamGroup::Layout,   -0.25f,  0.25f,  0.0f, false},
    {ParamId::Crt2Scale,    "crt2_scale",    "CRT2 SCALE",   ParamGroup::Layout,    0.65f,  1.35f,  1.0f, false},
    {ParamId::Crt3OffX,     "crt3_off_x",    "CRT3 OFF X",   ParamGroup::Layout,   -0.25f,  0.25f,  0.0f, false},
    {ParamId::Crt3OffY,     "crt3_off_y",    "CRT3 OFF Y",   ParamGroup::Layout,   -0.25f,  0.25f,  0.0f, false},
    {ParamId::Crt3Scale,    "crt3_scale",    "CRT3 SCALE",   ParamGroup::Layout,    0.65f,  1.35f,  1.0f, false},

    {ParamId::HudBright,    "hud_bright",    "HUD BRIGHT",   ParamGroup::Hud,       0.15f,  1.00f,  0.85f, false},
    {ParamId::HudSysX,      "hud_sys_x",     "SYS POS X",    ParamGroup::Hud,       0.0f, 300.0f,    6.0f, true},
    {ParamId::HudSysY,      "hud_sys_y",     "SYS POS Y",    ParamGroup::Hud,       0.0f, 230.0f,    6.0f, true},
    {ParamId::HudDspX,      "hud_dsp_x",     "DSP POS X",    ParamGroup::Hud,       0.0f, 300.0f,  164.0f, true},
    {ParamId::HudDspY,      "hud_dsp_y",     "DSP POS Y",    ParamGroup::Hud,       0.0f, 230.0f,    6.0f, true},
    {ParamId::HudPhyX,      "hud_phy_x",     "PHY POS X",    ParamGroup::Hud,       0.0f, 300.0f,    6.0f, true},
    {ParamId::HudPhyY,      "hud_phy_y",     "PHY POS Y",    ParamGroup::Hud,       0.0f, 230.0f,  206.0f, true},
    {ParamId::HudGfxX,      "hud_gfx_x",     "GFX POS X",    ParamGroup::Hud,       0.0f, 300.0f,  164.0f, true},
    {ParamId::HudGfxY,      "hud_gfx_y",     "GFX POS Y",    ParamGroup::Hud,       0.0f, 230.0f,  198.0f, true},
}};

inline bool isHardwareCalibrationParam(ParamId id) {
    const auto g = kParamMeta[static_cast<int>(id)].group;
    if (g == ParamGroup::Layout || g == ParamGroup::Hud) return true;
    return id == ParamId::Crt1Gain || id == ParamId::Crt2Gain || id == ParamId::Crt3Gain;
}

struct ControlState {
    std::array<float, kParamCount> v{};

    ControlState() { resetDefaults(); }

    void resetDefaults() {
        for (int i = 0; i < kParamCount; ++i) {
            v[i] = kParamMeta[i].defVal;
        }
    }

    void resetGroup(ParamGroup group) {
        for (int i = 0; i < kParamCount; ++i) {
            if (kParamMeta[i].group == group) {
                v[i] = kParamMeta[i].defVal;
            }
        }
    }

    float get(ParamId id) const { return v[static_cast<int>(id)]; }

    void set(ParamId id, float val) {
        int idx = static_cast<int>(id);
        const auto& m = kParamMeta[idx];
        if (!std::isfinite(val)) return;
        float clamped = std::max(m.minVal, std::min(m.maxVal, val));
        if (m.integerStep) clamped = std::round(clamped);
        v[idx] = clamped;
    }

    void setNorm(ParamId id, float norm01) {
        int idx = static_cast<int>(id);
        const auto& m = kParamMeta[idx];
        float t = std::max(0.0f, std::min(1.0f, norm01));
        set(id, m.minVal + (m.maxVal - m.minVal) * t);
    }

    float getNorm(ParamId id) const {
        int idx = static_cast<int>(id);
        const auto& m = kParamMeta[idx];
        float span = m.maxVal - m.minVal;
        if (span <= 1e-6f) return 0.0f;
        return std::max(0.0f, std::min(1.0f, (v[idx] - m.minVal) / span));
    }

    // Apply preset artistic params while preserving physical CRT calibration/layout
    void applyPresetPreservingLayout(const ControlState& preset) {
        for (int i = 0; i < kParamCount; ++i) {
            if (!isHardwareCalibrationParam(kParamMeta[i].id)) {
                v[i] = preset.v[i];
            }
        }
    }

    static ControlState lerpPreservingLayout(const ControlState& curLayoutOwner,
                                             const ControlState& a, const ControlState& b, float t) {
        ControlState out = curLayoutOwner;
        float s = std::max(0.0f, std::min(1.0f, t));
        float e = s * s * (3.0f - 2.0f * s);
        for (int i = 0; i < kParamCount; ++i) {
            if (isHardwareCalibrationParam(kParamMeta[i].id)) continue;
            if (kParamMeta[i].integerStep && i == static_cast<int>(ParamId::InvertMode)) {
                out.v[i] = (e < 0.5f) ? a.v[i] : b.v[i];
            } else {
                out.v[i] = a.v[i] + (b.v[i] - a.v[i]) * e;
            }
        }
        return out;
    }
};

inline std::string trimStr(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline bool saveConfigFile(const std::filesystem::path& path, const ControlState& st) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::out | std::ios::trunc);
    if (!ofs.is_open()) return false;

    ofs << "# LPF TOWER live configuration (auto hot-reloaded on save)\n";
    ofs << "# invert_mode: 0=Overlap, 1=Solarize, 2=Overlap+KickInvert\n";
    ofs << "# gap_12 / gap_23: physical bezel gap ratio relative to 1 CRT screen height\n\n";

    ParamGroup curGroup = static_cast<ParamGroup>(-1);
    for (int i = 0; i < kParamCount; ++i) {
        const auto& m = kParamMeta[i];
        if (m.group != curGroup) {
            curGroup = m.group;
            if (curGroup == ParamGroup::Audio) ofs << "# --- AUDIO ---\n";
            else if (curGroup == ParamGroup::Visual) ofs << "\n# --- VISUAL ---\n";
            else if (curGroup == ParamGroup::CrtMorph) ofs << "\n# --- CRT GAIN & MORPH ---\n";
            else if (curGroup == ParamGroup::Layout) ofs << "\n# --- 3-CRT BEZEL & ALIGNMENT LAYOUT ---\n";
            else ofs << "\n# --- HUD LAYOUT (CRT1) ---\n";
        }
        ofs << std::left << std::setw(15) << m.key << "= ";
        if (m.integerStep) {
            ofs << static_cast<int>(std::lround(st.v[i])) << "\n";
        } else {
            ofs << std::fixed << std::setprecision(3) << st.v[i] << "\n";
        }
    }
    ofs.flush();
    return ofs.good();
}

inline bool loadConfigFile(const std::filesystem::path& path, ControlState& st) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;

    ControlState parsed = st;
    std::string line;
    int loadedKeys = 0;
    while (std::getline(ifs, line)) {
        size_t hashPos = line.find('#');
        if (hashPos != std::string::npos) line = line.substr(0, hashPos);
        size_t eqPos = line.find('=');
        if (eqPos == std::string::npos) continue;

        std::string key = trimStr(line.substr(0, eqPos));
        std::string valStr = trimStr(line.substr(eqPos + 1));
        if (key.empty() || valStr.empty()) continue;

        try {
            float val = std::stof(valStr);
            // Back-compat: map old bezel_gap to both gap_12 and gap_23
            if (key == "bezel_gap") {
                parsed.set(ParamId::Gap12, val * 2.0f);
                parsed.set(ParamId::Gap23, val * 2.0f);
                ++loadedKeys;
                continue;
            }
            for (int i = 0; i < kParamCount; ++i) {
                if (key == kParamMeta[i].key) {
                    parsed.set(kParamMeta[i].id, val);
                    ++loadedKeys;
                    break;
                }
            }
        } catch (...) {
            // Ignore malformed lines safely during live edits
        }
    }
    if (loadedKeys == 0) return false;
    st = parsed;
    return true;
}

class ConfigManager {
public:
    std::filesystem::path configPath;
    std::filesystem::path presetDir;
    std::array<bool, kPresetSlots> hasPreset{};
    std::array<ControlState, kPresetSlots> presets{};

    bool morphEnabled = false;
    int activePreset = -1;
    std::string statusText = "READY";
    float statusTimer = 0.0f;

    void init(const std::filesystem::path& cfgPath) {
        configPath = cfgPath;
        presetDir = cfgPath.has_parent_path() ? (cfgPath.parent_path() / "presets")
                                              : std::filesystem::path("presets");
        refreshPresets();
    }

    bool loadOrCreateMain(ControlState& st) {
        std::error_code ec;
        if (std::filesystem::exists(configPath, ec)) {
            if (loadConfigFile(configPath, st)) {
                lastWriteTime_ = std::filesystem::last_write_time(configPath, ec);
                hasLastWriteTime_ = !ec;
                setStatus("LOADED CFG");
                return true;
            }
        }
        return saveMain(st, "CREATED CFG");
    }

    bool saveMain(const ControlState& st, const char* msg = "SAVED CFG") {
        if (!saveConfigFile(configPath, st)) return false;
        std::error_code ec;
        lastWriteTime_ = std::filesystem::last_write_time(configPath, ec);
        hasLastWriteTime_ = !ec;
        setStatus(msg);
        return true;
    }

    bool pollHotReload(ControlState& st, float dt) {
        if (statusTimer > 0.0f) statusTimer = std::max(0.0f, statusTimer - dt);
        pollAccum_ += dt;
        if (pollAccum_ < 0.20f) return false;
        pollAccum_ = 0.0f;

        std::error_code ec;
        if (!std::filesystem::exists(configPath, ec)) return false;
        auto wt = std::filesystem::last_write_time(configPath, ec);
        if (ec) return false;

        if (!hasLastWriteTime_ || wt != lastWriteTime_) {
            if (loadConfigFile(configPath, st)) {
                lastWriteTime_ = wt;
                hasLastWriteTime_ = true;
                morphEnabled = false;
                setStatus("HOT RELOAD");
                return true;
            }
        }
        return false;
    }

    std::filesystem::path presetPath(int slot) const {
        return presetDir / ("preset" + std::to_string(slot + 1) + ".cfg");
    }

    void refreshPresets() {
        std::error_code ec;
        for (int i = 0; i < kPresetSlots; ++i) {
            auto p = presetPath(i);
            if (std::filesystem::exists(p, ec)) {
                ControlState tmp;
                hasPreset[i] = loadConfigFile(p, tmp);
                if (hasPreset[i]) presets[i] = tmp;
            } else {
                hasPreset[i] = false;
            }
        }
    }

    bool storePreset(int slot, const ControlState& st) {
        if (slot < 0 || slot >= kPresetSlots) return false;
        if (!saveConfigFile(presetPath(slot), st)) return false;
        presets[slot] = st;
        hasPreset[slot] = true;
        activePreset = slot;
        setStatus("STORED P" + std::to_string(slot + 1));
        return true;
    }

    bool recallPreset(int slot, ControlState& st, bool writeToMainCfg = true) {
        if (slot < 0 || slot >= kPresetSlots || !hasPreset[slot]) return false;
        st.applyPresetPreservingLayout(presets[slot]);
        activePreset = slot;
        morphEnabled = false;
        if (writeToMainCfg) {
            saveMain(st, ("RECALL P" + std::to_string(slot + 1)).c_str());
        } else {
            setStatus("RECALL P" + std::to_string(slot + 1));
        }
        return true;
    }

    int countStoredPresets() const {
        int c = 0;
        for (bool h : hasPreset) if (h) ++c;
        return c;
    }

    bool toggleMorph(const ControlState& cur) {
        refreshPresets();
        if (countStoredPresets() < 2) {
            morphEnabled = false;
            setStatus("NEED 2+ PRESETS");
            return false;
        }
        morphEnabled = !morphEnabled;
        if (morphEnabled) {
            morphFrom_ = cur;
            morphTargetSlot_ = nextStoredSlot(activePreset);
            morphT_ = 0.0f;
            setStatus("MORPH ON");
        } else {
            setStatus("MORPH OFF");
        }
        return morphEnabled;
    }

    bool stepMorph(ControlState& st, float dt) {
        if (!morphEnabled) return false;
        if (countStoredPresets() < 2) {
            morphEnabled = false;
            return false;
        }
        if (morphTargetSlot_ < 0 || !hasPreset[morphTargetSlot_]) {
            morphTargetSlot_ = nextStoredSlot(-1);
        }
        float dur = std::max(2.0f, st.get(ParamId::MorphSec));
        morphT_ += dt / dur;
        if (morphT_ >= 1.0f) {
            morphT_ = 0.0f;
            morphFrom_ = presets[morphTargetSlot_];
            activePreset = morphTargetSlot_;
            morphTargetSlot_ = nextStoredSlot(morphTargetSlot_);
        }
        st = ControlState::lerpPreservingLayout(st, morphFrom_, presets[morphTargetSlot_], morphT_);
        return true;
    }

    int morphTargetSlot() const { return morphTargetSlot_; }
    float morphProgress() const { return morphT_; }

private:
    int nextStoredSlot(int after) const {
        for (int step = 1; step <= kPresetSlots; ++step) {
            int idx = (after + step + kPresetSlots) % kPresetSlots;
            if (hasPreset[idx]) return idx;
        }
        return -1;
    }

    void setStatus(const std::string& msg) {
        statusText = msg;
        statusTimer = 2.5f;
    }

    std::filesystem::file_time_type lastWriteTime_{};
    bool hasLastWriteTime_ = false;
    float pollAccum_ = 0.0f;

    ControlState morphFrom_;
    int morphTargetSlot_ = -1;
    float morphT_ = 0.0f;
};

}  // namespace lpf
