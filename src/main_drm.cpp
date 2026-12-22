#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <termios.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "engine.hpp"
#include "params.hpp"
#include "renderer.hpp"

using namespace lpf;

namespace {

std::atomic<bool> gStopRequested{false};

void handleSignal(int) {
    gStopRequested.store(true, std::memory_order_relaxed);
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

std::string fmtHex8(uint32_t v) {
    std::ostringstream oss;
    oss << std::uppercase << std::hex << std::setw(8) << std::setfill('0') << v;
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

uint32_t makeRandomSeed() {
    std::random_device rd;
    uint32_t s = rd() ^ (rd() << 16);
    return (s != 0) ? s : 0x5EED1234u;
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

void audioCallback(void* userdata, Uint8* stream, int len) {
    auto* engine = static_cast<SedimentEngine*>(userdata);
    auto* out = reinterpret_cast<float*>(stream);
    int frames = len / static_cast<int>(sizeof(float) * 2);
    engine->processAudio(out, frames);
}

const char* connectorTypeName(uint32_t type) {
    switch (type) {
        case DRM_MODE_CONNECTOR_VGA:         return "VGA";
        case DRM_MODE_CONNECTOR_DVII:        return "DVI-I";
        case DRM_MODE_CONNECTOR_DVID:        return "DVI-D";
        case DRM_MODE_CONNECTOR_DVIA:        return "DVI-A";
        case DRM_MODE_CONNECTOR_Composite:   return "Composite";
        case DRM_MODE_CONNECTOR_SVIDEO:      return "SVIDEO";
        case DRM_MODE_CONNECTOR_LVDS:        return "LVDS";
        case DRM_MODE_CONNECTOR_Component:   return "Component";
        case DRM_MODE_CONNECTOR_DisplayPort: return "DP";
        case DRM_MODE_CONNECTOR_HDMIA:       return "HDMI-A";
        case DRM_MODE_CONNECTOR_HDMIB:       return "HDMI-B";
        case DRM_MODE_CONNECTOR_TV:          return "TV";
        case DRM_MODE_CONNECTOR_eDP:         return "eDP";
        case DRM_MODE_CONNECTOR_DSI:         return "DSI";
        default:                             return "Unknown";
    }
}

std::string formatConnectorName(const drmModeConnector* conn) {
    return std::string(connectorTypeName(conn->connector_type)) + "-" +
           std::to_string(conn->connector_type_id);
}

std::vector<std::string> splitComma(const std::string& s) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        std::string t = trimStr(item);
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

// Fast nearest-neighbor blit from 320x240 ARGB buffer into XRGB8888 dumb buffer
// with per-CRT offset & scale transform (black border outside transformed rect)
void blitZoneToBuffer(const uint32_t* src, uint32_t* dst, int dstW, int dstH,
                      int dstStridePixels, float offX, float offY, float scale) {
    int scaledW = std::max(16, static_cast<int>(std::lround(dstW * scale)));
    int scaledH = std::max(16, static_cast<int>(std::lround(dstH * scale)));
    int startX = (dstW - scaledW) / 2 + static_cast<int>(std::lround(offX * dstW));
    int startY = (dstH - scaledH) / 2 + static_cast<int>(std::lround(offY * dstH));

    int visX0 = std::max(0, startX);
    int visX1 = std::min(dstW, startX + scaledW);
    int visY0 = std::max(0, startY);
    int visY1 = std::min(dstH, startY + scaledH);

    // Precompute source X lookup for visible span
    std::vector<int> srcXMap;
    if (visX1 > visX0) {
        srcXMap.resize(static_cast<size_t>(visX1 - visX0));
        for (int x = visX0; x < visX1; ++x) {
            int sx = ((x - startX) * kCrtW) / scaledW;
            srcXMap[static_cast<size_t>(x - visX0)] = std::max(0, std::min(kCrtW - 1, sx));
        }
    }

    for (int y = 0; y < dstH; ++y) {
        uint32_t* row = dst + static_cast<size_t>(y) * static_cast<size_t>(dstStridePixels);
        if (y < visY0 || y >= visY1 || visX1 <= visX0) {
            std::memset(row, 0, static_cast<size_t>(dstW) * sizeof(uint32_t));
            continue;
        }
        if (visX0 > 0) {
            std::memset(row, 0, static_cast<size_t>(visX0) * sizeof(uint32_t));
        }
        int sy = ((y - startY) * kCrtH) / scaledH;
        sy = std::max(0, std::min(kCrtH - 1, sy));
        const uint32_t* srcRow = src + static_cast<size_t>(sy) * kCrtW;
        for (int x = visX0; x < visX1; ++x) {
            row[x] = srcRow[srcXMap[static_cast<size_t>(x - visX0)]] & 0x00FFFFFFu;
        }
        if (visX1 < dstW) {
            std::memset(row + visX1, 0, static_cast<size_t>(dstW - visX1) * sizeof(uint32_t));
        }
    }
}

struct DumbBuffer {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    uint32_t size = 0;
    uint32_t handle = 0;
    uint32_t fbId = 0;
    uint8_t* map = nullptr;

    bool create(int fd, uint32_t w, uint32_t h) {
        width = w;
        height = h;
        drm_mode_create_dumb creq{};
        creq.width = w;
        creq.height = h;
        creq.bpp = 32;
        if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) return false;

        handle = creq.handle;
        stride = creq.pitch;
        size = creq.size;

        if (drmModeAddFB(fd, w, h, 24, 32, stride, handle, &fbId) != 0) {
            destroy(fd);
            return false;
        }

        drm_mode_map_dumb mreq{};
        mreq.handle = handle;
        if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
            destroy(fd);
            return false;
        }

        void* ptr = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);
        if (ptr == MAP_FAILED) {
            destroy(fd);
            return false;
        }
        map = static_cast<uint8_t*>(ptr);
        std::memset(map, 0, size);
        return true;
    }

    void destroy(int fd) {
        if (map && size > 0) {
            munmap(map, size);
            map = nullptr;
        }
        if (fbId != 0) {
            drmModeRmFB(fd, fbId);
            fbId = 0;
        }
        if (handle != 0) {
            drm_mode_destroy_dumb dreq{};
            dreq.handle = handle;
            drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
            handle = 0;
        }
        size = stride = width = height = 0;
    }
};

struct DrmOutput {
    int zone = 0;  // 0=Top(CRT1), 1=Mid(CRT2), 2=Bot(CRT3)
    std::string name;
    uint32_t connId = 0;
    uint32_t crtcId = 0;
    drmModeModeInfo mode{};
    drmModeCrtc* savedCrtc = nullptr;
    std::array<DumbBuffer, 2> bufs{};
    int backIdx = 0;
    bool modeSet = false;
    bool flipPending = false;
};

class DrmTowerRig {
public:
    ~DrmTowerRig() { shutdown(); }

    static int listConnectors(const std::string& cardPath) {
        int fd = open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            std::perror(("Failed to open " + cardPath).c_str());
            return 1;
        }
        drmModeRes* res = drmModeGetResources(fd);
        if (!res) {
            std::cerr << "drmModeGetResources failed on " << cardPath << "\n";
            close(fd);
            return 1;
        }

        std::cout << "DRM card: " << cardPath << " (CRTCs=" << res->count_crtcs
                  << ", Connectors=" << res->count_connectors << ")\n";
        for (int i = 0; i < res->count_connectors; ++i) {
            drmModeConnector* conn = drmModeGetConnector(fd, res->connectors[i]);
            if (!conn) continue;
            std::string name = formatConnectorName(conn);
            const char* st = (conn->connection == DRM_MODE_CONNECTED) ? "CONNECTED" : "disconnected";
            std::cout << "  " << std::left << std::setw(12) << name << " id=" << conn->connector_id
                      << " " << st;
            if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
                std::cout << "  preferred=" << conn->modes[0].hdisplay << "x" << conn->modes[0].vdisplay
                          << "@" << conn->modes[0].vrefresh << "Hz (" << conn->count_modes << " modes)";
            }
            std::cout << "\n";
            drmModeFreeConnector(conn);
        }

        drmModeFreeResources(res);
        close(fd);
        return 0;
    }

    bool init(const std::string& cardPath, const std::vector<std::string>& requestedNames,
              int reqModeW, int reqModeH) {
        fd_ = open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
        if (fd_ < 0) {
            std::perror(("Failed to open " + cardPath).c_str());
            return false;
        }

        uint64_t hasDumb = 0;
        if (drmGetCap(fd_, DRM_CAP_DUMB_BUFFER, &hasDumb) < 0 || !hasDumb) {
            std::cerr << "DRM device does not support dumb buffers: " << cardPath << "\n";
            shutdown();
            return false;
        }

        drmModeRes* res = drmModeGetResources(fd_);
        if (!res) {
            std::cerr << "drmModeGetResources failed\n";
            shutdown();
            return false;
        }

        // Gather all connected connectors
        struct Cand {
            std::string name;
            drmModeConnector* conn;
        };
        std::vector<Cand> connected;
        for (int i = 0; i < res->count_connectors; ++i) {
            drmModeConnector* c = drmModeGetConnector(fd_, res->connectors[i]);
            if (!c) continue;
            if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) {
                connected.push_back({formatConnectorName(c), c});
            } else {
                drmModeFreeConnector(c);
            }
        }

        if (connected.empty()) {
            std::cerr << "No connected DRM outputs found on " << cardPath << "\n";
            drmModeFreeResources(res);
            shutdown();
            return false;
        }

        // Resolve requested connector order (up to 3: Top, Mid, Bot) or auto-assign connected outputs
        std::vector<std::pair<int, drmModeConnector*>> selected;
        if (!requestedNames.empty()) {
            for (size_t z = 0; z < requestedNames.size() && z < 3; ++z) {
                drmModeConnector* found = nullptr;
                for (auto& cand : connected) {
                    if (cand.name == requestedNames[z]) {
                        found = cand.conn;
                        break;
                    }
                }
                if (!found) {
                    std::cerr << "Warning: requested connector '" << requestedNames[z]
                              << "' not connected (zone " << (z + 1) << " skipped)\n";
                } else {
                    selected.push_back({static_cast<int>(z), found});
                }
            }
        } else {
            for (size_t z = 0; z < connected.size() && z < 3; ++z) {
                selected.push_back({static_cast<int>(z), connected[z].conn});
            }
        }

        // Allocate unique CRTCs for each selected output
        std::vector<uint32_t> usedCrtcs;
        for (auto& [zone, conn] : selected) {
            uint32_t crtcId = pickCrtcForConnector(res, conn, usedCrtcs);
            if (crtcId == 0) {
                std::cerr << "Warning: no free CRTC for " << formatConnectorName(conn) << "\n";
                continue;
            }

            DrmOutput out;
            out.zone = zone;
            out.name = formatConnectorName(conn);
            out.connId = conn->connector_id;
            out.crtcId = crtcId;
            out.mode = pickMode(conn, reqModeW, reqModeH);
            out.savedCrtc = drmModeGetCrtc(fd_, crtcId);

            if (!out.bufs[0].create(fd_, out.mode.hdisplay, out.mode.vdisplay) ||
                !out.bufs[1].create(fd_, out.mode.hdisplay, out.mode.vdisplay)) {
                std::cerr << "Failed to allocate dumb buffers for " << out.name << "\n";
                out.bufs[0].destroy(fd_);
                out.bufs[1].destroy(fd_);
                if (out.savedCrtc) drmModeFreeCrtc(out.savedCrtc);
                continue;
            }

            usedCrtcs.push_back(crtcId);
            std::cout << "  CRT" << (zone + 1) << " -> " << out.name
                      << " (CRTC " << crtcId << ", "
                      << out.mode.hdisplay << "x" << out.mode.vdisplay
                      << "@" << out.mode.vrefresh << "Hz)\n";
            outputs_.push_back(std::move(out));
        }

        for (auto& cand : connected) {
            drmModeFreeConnector(cand.conn);
        }
        drmModeFreeResources(res);

        if (outputs_.empty()) {
            std::cerr << "No usable DRM outputs initialized.\n";
            shutdown();
            return false;
        }
        return true;
    }

    size_t outputCount() const { return outputs_.size(); }

    std::string summaryTag() const {
        std::string s;
        for (size_t i = 0; i < outputs_.size(); ++i) {
            if (i > 0) s += ",";
            s += outputs_[i].name;
        }
        return s;
    }

    void present(const MonochromeCrtRenderer& renderer, const ControlState& st) {
        if (fd_ < 0 || outputs_.empty()) return;

        // Wait briefly for any pending VSync page flips to complete
        waitPendingFlips(25);

        const std::array<float, 3> offX = {
            st.get(ParamId::Crt1OffX), st.get(ParamId::Crt2OffX), st.get(ParamId::Crt3OffX)
        };
        const std::array<float, 3> offY = {
            st.get(ParamId::Crt1OffY), st.get(ParamId::Crt2OffY), st.get(ParamId::Crt3OffY)
        };
        const std::array<float, 3> sc = {
            st.get(ParamId::Crt1Scale), st.get(ParamId::Crt2Scale), st.get(ParamId::Crt3Scale)
        };

        for (auto& out : outputs_) {
            if (out.flipPending) continue;  // Still waiting for previous VSync on this CRTC

            auto& buf = out.bufs[out.backIdx];
            int stridePx = static_cast<int>(buf.stride / sizeof(uint32_t));
            blitZoneToBuffer(renderer.pixels(out.zone),
                             reinterpret_cast<uint32_t*>(buf.map),
                             static_cast<int>(buf.width),
                             static_cast<int>(buf.height),
                             stridePx, offX[out.zone], offY[out.zone], sc[out.zone]);

            if (!out.modeSet) {
                if (drmModeSetCrtc(fd_, out.crtcId, buf.fbId, 0, 0, &out.connId, 1, &out.mode) == 0) {
                    out.modeSet = true;
                    out.backIdx ^= 1;
                }
            } else {
                int ret = drmModePageFlip(fd_, out.crtcId, buf.fbId, DRM_MODE_PAGE_FLIP_EVENT, &out);
                if (ret == 0) {
                    out.flipPending = true;
                    out.backIdx ^= 1;
                } else {
                    // Fallback to direct SetCrtc if driver rejects async page flip
                    drmModeSetCrtc(fd_, out.crtcId, buf.fbId, 0, 0, &out.connId, 1, &out.mode);
                    out.backIdx ^= 1;
                }
            }
        }
    }

    void shutdown() {
        if (fd_ >= 0) {
            waitPendingFlips(50);
            for (auto& out : outputs_) {
                if (out.savedCrtc) {
                    drmModeSetCrtc(fd_, out.savedCrtc->crtc_id, out.savedCrtc->buffer_id,
                                   out.savedCrtc->x, out.savedCrtc->y,
                                   &out.connId, 1, &out.savedCrtc->mode);
                    drmModeFreeCrtc(out.savedCrtc);
                    out.savedCrtc = nullptr;
                }
                out.bufs[0].destroy(fd_);
                out.bufs[1].destroy(fd_);
            }
            outputs_.clear();
            close(fd_);
            fd_ = -1;
        }
    }

private:
    static void onPageFlip(int /*fd*/, unsigned int /*frame*/, unsigned int /*sec*/,
                           unsigned int /*usec*/, void* data) {
        auto* out = static_cast<DrmOutput*>(data);
        if (out) out->flipPending = false;
    }

    bool anyFlipPending() const {
        for (const auto& o : outputs_) {
            if (o.flipPending) return true;
        }
        return false;
    }

    void waitPendingFlips(int maxWaitMs) {
        if (!anyFlipPending()) return;
        drmEventContext ev{};
        ev.version = DRM_EVENT_CONTEXT_VERSION;
        ev.page_flip_handler = onPageFlip;

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxWaitMs);
        while (anyFlipPending()) {
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            int remMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            pollfd pfd{};
            pfd.fd = fd_;
            pfd.events = POLLIN;
            int pr = poll(&pfd, 1, std::max(1, remMs));
            if (pr > 0 && (pfd.revents & POLLIN)) {
                drmHandleEvent(fd_, &ev);
            } else {
                break;
            }
        }
    }

    uint32_t pickCrtcForConnector(const drmModeRes* res, const drmModeConnector* conn,
                                  const std::vector<uint32_t>& usedCrtcs) {
        auto isUsed = [&](uint32_t id) {
            return std::find(usedCrtcs.begin(), usedCrtcs.end(), id) != usedCrtcs.end();
        };

        // Prefer currently attached encoder/CRTC if free
        if (conn->encoder_id != 0) {
            drmModeEncoder* enc = drmModeGetEncoder(fd_, conn->encoder_id);
            if (enc) {
                uint32_t cur = enc->crtc_id;
                drmModeFreeEncoder(enc);
                if (cur != 0 && !isUsed(cur)) return cur;
            }
        }

        // Otherwise search all compatible encoders & CRTCs
        for (int e = 0; e < conn->count_encoders; ++e) {
            drmModeEncoder* enc = drmModeGetEncoder(fd_, conn->encoders[e]);
            if (!enc) continue;
            uint32_t mask = enc->possible_crtcs;
            drmModeFreeEncoder(enc);
            for (int c = 0; c < res->count_crtcs; ++c) {
                if ((mask & (1u << c)) && !isUsed(res->crtcs[c])) {
                    return res->crtcs[c];
                }
            }
        }
        return 0;
    }

    static drmModeModeInfo pickMode(const drmModeConnector* conn, int reqW, int reqH) {
        auto findSize = [&](int w, int h, drmModeModeInfo& out) -> bool {
            int bestIdx = -1;
            for (int i = 0; i < conn->count_modes; ++i) {
                const auto& m = conn->modes[i];
                if (m.hdisplay == w && m.vdisplay == h) {
                    if (bestIdx < 0 || (m.vrefresh == 60 && conn->modes[bestIdx].vrefresh != 60)) {
                        bestIdx = i;
                    }
                }
            }
            if (bestIdx >= 0) {
                out = conn->modes[bestIdx];
                return true;
            }
            return false;
        };

        drmModeModeInfo chosen{};
        if (reqW > 0 && reqH > 0 && findSize(reqW, reqH, chosen)) {
            return chosen;
        }
        // Default: 480p (720x480 -> fallback 640x480 -> preferred -> first mode)
        if (findSize(720, 480, chosen)) return chosen;
        if (findSize(640, 480, chosen)) return chosen;
        for (int i = 0; i < conn->count_modes; ++i) {
            if (conn->modes[i].type & DRM_MODE_TYPE_PREFERRED) {
                return conn->modes[i];
            }
        }
        return conn->modes[0];
    }

    int fd_ = -1;
    std::vector<DrmOutput> outputs_;
};

// Non-blocking TTY keyboard reader (works over SSH or local console; ignored under systemd)
class TtyKeyReader {
public:
    ~TtyKeyReader() { restore(); }

    void enable() {
        if (!isatty(STDIN_FILENO)) return;
        if (tcgetattr(STDIN_FILENO, &orig_) != 0) return;
        termios raw = orig_;
        raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
            active_ = true;
            int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
            if (flags >= 0) fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
        }
    }

    int pollKey() {
        if (!active_) return -1;
        unsigned char ch = 0;
        ssize_t n = read(STDIN_FILENO, &ch, 1);
        return (n == 1) ? static_cast<int>(ch) : -1;
    }

    void restore() {
        if (active_) {
            tcsetattr(STDIN_FILENO, TCSANOW, &orig_);
            active_ = false;
        }
    }

private:
    termios orig_{};
    bool active_ = false;
};

int runSmokeTest() {
    SedimentEngine engine;
    MonochromeCrtRenderer renderer;
    renderer.scanlinePreview = false;
    ControlState state;
    RenderSnapshot snap;
    std::array<float, 512 * 2> audioBuf{};
    std::vector<uint32_t> fakeFb(640 * 480, 0u);

    float peak = 0.0f;
    for (int step = 0; step < 240; ++step) {
        if (step == 60) engine.requestKick();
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
        blitZoneToBuffer(renderer.pixels(step % 3), fakeFb.data(), 640, 480, 640, 0.0f, 0.0f, 1.0f);
    }
    std::cout << "SMOKE_DRM_OK peak=" << peak
              << " grains=" << snap.activeGrains
              << " pressure=" << snap.pressure
              << " chord=" << kChords[snap.chordIndex].name << "\n";
    return (peak > 0.001f && peak <= 1.05f) ? 0 : 3;
}

}  // namespace

int main(int argc, char** argv) {
    std::string cardPath = "/dev/dri/card0";
    std::vector<std::string> connectorNames;
    int reqModeW = 0, reqModeH = 0;
    bool listConnectors = false;
    bool smokeTest = false;
    bool showHud = true;
    bool hasCustomSeed = false;
    uint32_t customSeed = 0;
    std::filesystem::path configPath = resolveDefaultConfigPath(argc > 0 ? argv[0] : nullptr);

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--smoke") == 0) {
            smokeTest = true;
        } else if (std::strcmp(argv[i], "--list-connectors") == 0) {
            listConnectors = true;
        } else if (std::strcmp(argv[i], "--no-hud") == 0) {
            showHud = false;
        } else if (std::strcmp(argv[i], "--card") == 0 && i + 1 < argc) {
            cardPath = argv[++i];
        } else if (std::strcmp(argv[i], "--connectors") == 0 && i + 1 < argc) {
            connectorNames = splitComma(argv[++i]);
        } else if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            std::sscanf(argv[++i], "%dx%d", &reqModeW, &reqModeH);
        } else if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            configPath = argv[++i];
        } else if (std::strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            unsigned long parsed = std::strtoul(argv[++i], nullptr, 0);
            customSeed = static_cast<uint32_t>(parsed != 0 ? parsed : 1ul);
            hasCustomSeed = true;
        }
    }

    if (smokeTest) return runSmokeTest();
    if (listConnectors) return DrmTowerRig::listConnectors(cardPath);

    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);

    DrmTowerRig rig;
    std::cout << "Initializing DRM/KMS outputs on " << cardPath << " ...\n";
    if (!rig.init(cardPath, connectorNames, reqModeW, reqModeH)) {
        return 1;
    }

    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_AUDIO) != 0) {
        std::cerr << "Warning: SDL_Init(AUDIO) failed: " << SDL_GetError() << "\n";
    }

    uint32_t initialSeed = hasCustomSeed ? customSeed : makeRandomSeed();
    SedimentEngine engine(initialSeed);
    std::cout << "SEED=0x" << fmtHex8(initialSeed) << "  CFG=" << configPath.string() << "\n";

    MonochromeCrtRenderer renderer;
    renderer.scanlinePreview = false;  // Real CRT output: raw monochrome signal

    ControlState state;
    ConfigManager cfg;
    cfg.init(configPath);
    cfg.loadOrCreateMain(state);
    syncStateToEngineAndRenderer(state, engine, renderer);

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

    TtyKeyReader tty;
    tty.enable();
    std::cout << "Running (" << rig.outputCount() << " DRM output(s)). Keys: [k]ick [h]ud [l]align "
                 "[e]reseed [m]ute [1-5]preset [n]morph [q/Ctrl+C]quit. Edit params.cfg for live hot-reload.\n";

    RenderSnapshot snap;
    auto prevTime = std::chrono::steady_clock::now();
    float fpsSmooth = 60.0f;
    uint32_t frameCounter = 0;

    while (!gStopRequested.load(std::memory_order_relaxed)) {
        bool stateDirty = false;
        int key = tty.pollKey();
        while (key >= 0) {
            switch (key) {
                case 'q':
                case 'Q':
                case 27:  // Esc
                    gStopRequested.store(true);
                    break;
                case 'k':
                case 'K':
                    engine.requestKick();
                    break;
                case 'h':
                case 'H':
                    showHud = !showHud;
                    break;
                case 'l':
                case 'L':
                    renderer.alignmentGrid = !renderer.alignmentGrid;
                    break;
                case 'm':
                case 'M':
                    engine.params.muted.store(!engine.params.muted.load());
                    break;
                case ' ':
                case 'p':
                case 'P':
                    engine.params.paused.store(!engine.params.paused.load());
                    break;
                case 'e':
                case 'E': {
                    uint32_t ns = makeRandomSeed();
                    engine.requestReseed(ns);
                    std::cout << "RESEED=0x" << fmtHex8(ns) << "\n";
                    break;
                }
                case 'n':
                case 'N':
                    cfg.toggleMorph(state);
                    break;
                case '1':
                case '2':
                case '3':
                case '4':
                case '5':
                    if (cfg.recallPreset(key - '1', state, true)) stateDirty = true;
                    break;
                default:
                    break;
            }
            key = tty.pollKey();
        }

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - prevTime).count();
        prevTime = now;
        dt = clampf(dt, 0.001f, 0.05f);
        fpsSmooth = fpsSmooth * 0.90f + (1.0f / dt) * 0.10f;
        ++frameCounter;

        if (cfg.pollHotReload(state, dt)) stateDirty = true;
        if (cfg.stepMorph(state, dt)) stateDirty = true;
        if (stateDirty) syncStateToEngineAndRenderer(state, engine, renderer);

        if (audioDev == 0) {
            std::array<float, 512 * 2> dummy{};
            engine.processAudio(dummy.data(), 512);
        }

        engine.copySnapshot(snap);
        renderer.render(snap, dt);

        if (showHud) {
            uint8_t hiShade = static_cast<uint8_t>(clampf(state.get(ParamId::HudBright), 0.15f, 1.0f) * 255.0f);
            uint8_t midShade = static_cast<uint8_t>(hiShade * 0.78f);

            int invMode = static_cast<int>(std::lround(state.get(ParamId::InvertMode)));
            const char* invLbl = (invMode == 0) ? "OVL" : (invMode == 1 ? "SOL" : "KCK");
            std::string runTag = engine.params.paused.load() ? "PAUS"
                                 : (engine.params.muted.load() ? "MUTE"
                                    : (cfg.morphEnabled ? ("M->P" + std::to_string(cfg.morphTargetSlot() + 1)) : "DRM"));

            uint32_t barNum = (snap.stepIndex / 16) + 1;
            uint32_t beatNum = ((snap.stepIndex % 16) / 4) + 1;
            int bpmInt = static_cast<int>(std::lround(state.get(ParamId::Bpm)));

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
                              "DRM:" + rig.summaryTag() + " F:" + fmtPadInt(frameCounter % 1000000u, 6), hiShade);
        }

        rig.present(renderer, state);

        // Cap loop gracefully (~60fps) if page flips aren't blocking
        auto elapsed = std::chrono::steady_clock::now() - now;
        if (elapsed < std::chrono::milliseconds(15)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15) - elapsed);
        }
    }

    tty.restore();
    if (audioDev != 0) SDL_CloseAudioDevice(audioDev);
    rig.shutdown();
    SDL_Quit();
    std::cout << "\nExited cleanly.\n";
    return 0;
}
