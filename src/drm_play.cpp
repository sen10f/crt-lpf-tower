#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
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
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> gStop{false};

void onSignal(int) {
    gStop.store(true, std::memory_order_relaxed);
}

enum class WallLayout { Mirror, Grid2x2, VStack, HStack };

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

std::string connectorName(const drmModeConnector* c) {
    return std::string(connectorTypeName(c->connector_type)) + "-" + std::to_string(c->connector_type_id);
}

std::vector<std::string> splitComma(const std::string& s) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

struct DumbBuf {
    uint32_t w = 0, h = 0, stride = 0, size = 0, handle = 0, fbId = 0;
    uint8_t* map = nullptr;

    bool create(int fd, uint32_t width, uint32_t height) {
        w = width;
        h = height;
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
        void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);
        if (p == MAP_FAILED) {
            destroy(fd);
            return false;
        }
        map = static_cast<uint8_t*>(p);
        std::memset(map, 0, size);
        return true;
    }

    void destroy(int fd) {
        if (map && size > 0) { munmap(map, size); map = nullptr; }
        if (fbId != 0) { drmModeRmFB(fd, fbId); fbId = 0; }
        if (handle != 0) {
            drm_mode_destroy_dumb dreq{};
            dreq.handle = handle;
            drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
            handle = 0;
        }
        w = h = stride = size = 0;
    }
};

struct Output {
    std::string name;
    uint32_t connId = 0;
    uint32_t crtcId = 0;
    drmModeModeInfo mode{};
    drmModeCrtc* savedCrtc = nullptr;
    std::array<DumbBuf, 2> bufs{};
    int backIdx = 0;
    bool modeSet = false;
    bool flipPending = false;
    std::vector<int> srcXMap;
};

void onPageFlip(int, unsigned int, unsigned int, unsigned int, void* data) {
    auto* o = static_cast<Output*>(data);
    if (o) o->flipPending = false;
}

bool readExact(int fd, uint8_t* dst, size_t nbytes) {
    size_t got = 0;
    while (got < nbytes && !gStop.load(std::memory_order_relaxed)) {
        ssize_t r = read(fd, dst + got, nbytes - got);
        if (r == 0) return false;  // EOF
        if (r < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        got += static_cast<size_t>(r);
    }
    return got == nbytes;
}

const uint8_t* getGlyph5x7(char c) {
    static const uint8_t blank[7] = {0, 0, 0, 0, 0, 0, 0};
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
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
        {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
        {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
        {'N', {0x11,0x11,0x19,0x15,0x13,0x11,0x11}},
        {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
        {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
        {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
        {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
        {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
        {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
        {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
        {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
        {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
        {'@', {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}},
        {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00}},
    };
    for (const auto& e : table) {
        if (e.ch == c) return e.rows;
    }
    return blank;
}

void drawTextScaled(uint32_t* dst, int dstW, int dstH, int stridePx,
                    int x, int y, const std::string& text, int scale,
                    uint32_t fg, bool fillBg = false, uint32_t bg = 0x00000000u) {
    int textW = static_cast<int>(text.size()) * 6 * scale;
    int textH = 7 * scale;
    if (fillBg) {
        int pad = scale * 2;
        int x0 = std::max(0, x - pad);
        int y0 = std::max(0, y - pad);
        int x1 = std::min(dstW, x + textW + pad);
        int y1 = std::min(dstH, y + textH + pad);
        for (int py = y0; py < y1; ++py) {
            uint32_t* row = dst + static_cast<size_t>(py) * static_cast<size_t>(stridePx);
            for (int px = x0; px < x1; ++px) row[px] = bg;
        }
    }
    int cx = x;
    for (char c : text) {
        const uint8_t* rows = getGlyph5x7(c);
        for (int r = 0; r < 7; ++r) {
            uint8_t bits = rows[r];
            for (int col = 0; col < 5; ++col) {
                if (!(bits & (1u << (4 - col)))) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    int py = y + r * scale + sy;
                    if (py < 0 || py >= dstH) continue;
                    uint32_t* row = dst + static_cast<size_t>(py) * static_cast<size_t>(stridePx);
                    for (int sx = 0; sx < scale; ++sx) {
                        int px = cx + col * scale + sx;
                        if (px >= 0 && px < dstW) row[px] = fg;
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

void drawIdentifyScreen(uint32_t* dst, int w, int h, int stridePx,
                        const std::string& connName, int index, uint32_t vrefresh) {
    // Clear black
    for (int y = 0; y < h; ++y) {
        std::memset(dst + static_cast<size_t>(y) * static_cast<size_t>(stridePx),
                    0, static_cast<size_t>(w) * sizeof(uint32_t));
    }
    // Crisp 4px outer border (inset slightly so CRT overscan doesn't hide it completely)
    int m = std::max(8, std::min(w, h) / 24);
    for (int t = 0; t < 3; ++t) {
        for (int x = m; x < w - m; ++x) {
            dst[static_cast<size_t>(m + t) * stridePx + x] = 0x00FFFFFFu;
            dst[static_cast<size_t>(h - 1 - m - t) * stridePx + x] = 0x00FFFFFFu;
        }
        for (int y = m; y < h - m; ++y) {
            dst[static_cast<size_t>(y) * stridePx + (m + t)] = 0x00FFFFFFu;
            dst[static_cast<size_t>(y) * stridePx + (w - 1 - m - t)] = 0x00FFFFFFu;
        }
    }

    // Giant connector name centered on screen
    int bigScale = std::max(4, std::min(w / (static_cast<int>(connName.size()) * 7 + 4), h / 14));
    int bigW = static_cast<int>(connName.size()) * 6 * bigScale;
    int bigH = 7 * bigScale;
    drawTextScaled(dst, w, h, stridePx, (w - bigW) / 2, (h - bigH) / 2 - bigScale * 2,
                   connName, bigScale, 0x00FFFFFFu);

    // Sub-label: index + resolution
    std::string sub = "#" + std::to_string(index + 1) + "  " +
                      std::to_string(w) + "X" + std::to_string(h) + "@" + std::to_string(vrefresh) + "HZ";
    int subScale = std::max(2, bigScale / 3);
    int subW = static_cast<int>(sub.size()) * 6 * subScale;
    drawTextScaled(dst, w, h, stridePx, (w - subW) / 2, (h + bigH) / 2 + subScale * 3,
                   sub, subScale, 0x00C0C0C0u);
}

struct SubRect {
    int x = 0, y = 0, w = 1, h = 1;
    // Normalized UV coordinates inside the unified multi-screen virtual canvas (0..1)
    float u0 = 0.0f, u1 = 1.0f;
    float v0 = 0.0f, v1 = 1.0f;
};

void computeLayoutRects(WallLayout layout, int nOut, int inW, int inH,
                        float bezelX, float bezelY, std::vector<SubRect>& outRects) {
    outRects.resize(static_cast<size_t>(nOut));
    float bx = std::max(0.0f, std::min(1.5f, bezelX));
    float by = std::max(0.0f, std::min(1.5f, bezelY));

    for (int i = 0; i < nOut; ++i) {
        float u0 = 0.0f, u1 = 1.0f, v0 = 0.0f, v1 = 1.0f;
        if (layout == WallLayout::Grid2x2) {
            int col = i % 2;
            int row = (i / 2) % 2;
            float totalW = 2.0f + bx;
            float totalH = 2.0f + by;
            u0 = (col == 0) ? 0.0f : ((1.0f + bx) / totalW);
            u1 = (col == 0) ? (1.0f / totalW) : 1.0f;
            v0 = (row == 0) ? 0.0f : ((1.0f + by) / totalH);
            v1 = (row == 0) ? (1.0f / totalH) : 1.0f;
        } else if (layout == WallLayout::VStack) {
            float totalH = static_cast<float>(nOut) + static_cast<float>(std::max(0, nOut - 1)) * by;
            float top = static_cast<float>(i) * (1.0f + by);
            v0 = top / totalH;
            v1 = (top + 1.0f) / totalH;
        } else if (layout == WallLayout::HStack) {
            float totalW = static_cast<float>(nOut) + static_cast<float>(std::max(0, nOut - 1)) * bx;
            float left = static_cast<float>(i) * (1.0f + bx);
            u0 = left / totalW;
            u1 = (left + 1.0f) / totalW;
        }

        int x0 = std::max(0, std::min(inW - 1, static_cast<int>(std::lround(u0 * inW))));
        int x1 = std::max(x0 + 1, std::min(inW, static_cast<int>(std::lround(u1 * inW))));
        int y0 = std::max(0, std::min(inH - 1, static_cast<int>(std::lround(v0 * inH))));
        int y1 = std::max(y0 + 1, std::min(inH, static_cast<int>(std::lround(v1 * inH))));
        outRects[static_cast<size_t>(i)] = SubRect{x0, y0, x1 - x0, y1 - y0, u0, u1, v0, v1};
    }
}

void drawAlignWallScreen(uint32_t* dst, int w, int h, int stridePx,
                         const SubRect& sr, const std::string& connName, int index) {
    for (int y = 0; y < h; ++y) {
        std::memset(dst + static_cast<size_t>(y) * static_cast<size_t>(stridePx),
                    0, static_cast<size_t>(w) * sizeof(uint32_t));
    }

    // Outer 2px border of each display
    for (int t = 0; t < 2; ++t) {
        for (int x = 0; x < w; ++x) {
            dst[static_cast<size_t>(t) * stridePx + x] = 0x00808080u;
            dst[static_cast<size_t>(h - 1 - t) * stridePx + x] = 0x00808080u;
        }
        for (int y = 0; y < h; ++y) {
            dst[static_cast<size_t>(y) * stridePx + t] = 0x00808080u;
            dst[static_cast<size_t>(y) * stridePx + (w - 1 - t)] = 0x00808080u;
        }
    }

    // Draw continuous wall-spanning X-diagonals + big center circle in unified UV space (0..1)
    for (int y = 0; y < h; ++y) {
        float v = sr.v0 + (static_cast<float>(y) + 0.5f) / static_cast<float>(h) * (sr.v1 - sr.v0);
        uint32_t* row = dst + static_cast<size_t>(y) * static_cast<size_t>(stridePx);
        for (int x = 0; x < w; ++x) {
            float u = sr.u0 + (static_cast<float>(x) + 0.5f) / static_cast<float>(w) * (sr.u1 - sr.u0);

            bool onDiag1 = std::abs(u - v) < 0.006f;
            bool onDiag2 = std::abs(u - (1.0f - v)) < 0.006f;
            float du = u - 0.5f;
            float dv = v - 0.5f;
            float r = std::sqrt(du * du + dv * dv);
            bool onCircle = std::abs(r - 0.36f) < 0.006f;
            bool onCross = (std::abs(u - 0.5f) < 0.003f) || (std::abs(v - 0.5f) < 0.003f);

            if (onDiag1 || onDiag2 || onCircle) {
                row[x] = 0x00FFFFFFu;
            } else if (onCross) {
                row[x] = 0x00A0A0A0u;
            }
        }
    }

    int sc = std::max(3, h / 110);
    int pad = std::max(20, w / 20);
    drawTextScaled(dst, w, h, stridePx, pad, pad,
                   connName + " #" + std::to_string(index + 1), sc, 0x00FFFFFFu, true, 0x00000000u);
}

void blitSubRect(const uint32_t* src, int srcW, int srcH,
                 int subX, int subY, int subW, int subH,
                 uint32_t* dst, int dstW, int dstH, int dstStridePx,
                 const std::vector<int>& xMap) {
    for (int y = 0; y < dstH; ++y) {
        int sy = subY + (y * subH) / dstH;
        sy = std::max(0, std::min(srcH - 1, sy));
        const uint32_t* sRow = src + static_cast<size_t>(sy) * static_cast<size_t>(srcW);
        uint32_t* dRow = dst + static_cast<size_t>(y) * static_cast<size_t>(dstStridePx);
        for (int x = 0; x < dstW; ++x) {
            dRow[x] = sRow[xMap[static_cast<size_t>(x)]] & 0x00FFFFFFu;
        }
    }
    (void)subX;
    (void)subW;
}

drmModeModeInfo pickMode(const drmModeConnector* conn, int reqW, int reqH) {
    auto findSize = [&](int w, int h, drmModeModeInfo& out) -> bool {
        int best = -1;
        for (int i = 0; i < conn->count_modes; ++i) {
            const auto& m = conn->modes[i];
            if (m.hdisplay == w && m.vdisplay == h) {
                if (best < 0 || (m.vrefresh == 60 && conn->modes[best].vrefresh != 60)) best = i;
            }
        }
        if (best >= 0) { out = conn->modes[best]; return true; }
        return false;
    };
    drmModeModeInfo chosen{};
    if (reqW > 0 && reqH > 0 && findSize(reqW, reqH, chosen)) return chosen;
    if (findSize(720, 480, chosen)) return chosen;
    if (findSize(640, 480, chosen)) return chosen;
    for (int i = 0; i < conn->count_modes; ++i) {
        if (conn->modes[i].type & DRM_MODE_TYPE_PREFERRED) return conn->modes[i];
    }
    return conn->modes[0];
}

uint32_t pickCrtc(int fd, const drmModeRes* res, const drmModeConnector* conn,
                  const std::vector<uint32_t>& used) {
    auto isUsed = [&](uint32_t id) {
        return std::find(used.begin(), used.end(), id) != used.end();
    };
    if (conn->encoder_id != 0) {
        if (drmModeEncoder* enc = drmModeGetEncoder(fd, conn->encoder_id)) {
            uint32_t cur = enc->crtc_id;
            drmModeFreeEncoder(enc);
            if (cur != 0 && !isUsed(cur)) return cur;
        }
    }
    for (int e = 0; e < conn->count_encoders; ++e) {
        drmModeEncoder* enc = drmModeGetEncoder(fd, conn->encoders[e]);
        if (!enc) continue;
        uint32_t mask = enc->possible_crtcs;
        drmModeFreeEncoder(enc);
        for (int c = 0; c < res->count_crtcs; ++c) {
            if ((mask & (1u << c)) && !isUsed(res->crtcs[c])) return res->crtcs[c];
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string cardPath = "/dev/dri/card0";
    std::vector<std::string> reqConns;
    int inW = 640, inH = 480;
    int modeW = 0, modeH = 0;
    float bezelX = 0.0f, bezelY = 0.0f;
    bool identifyOnly = false;
    bool alignOnly = false;
    bool showLabel = false;
    WallLayout layout = WallLayout::Mirror;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--card") == 0 && i + 1 < argc) {
            cardPath = argv[++i];
        } else if (std::strcmp(argv[i], "--connectors") == 0 && i + 1 < argc) {
            reqConns = splitComma(argv[++i]);
        } else if (std::strcmp(argv[i], "--in") == 0 && i + 1 < argc) {
            std::sscanf(argv[++i], "%dx%d", &inW, &inH);
        } else if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            std::sscanf(argv[++i], "%dx%d", &modeW, &modeH);
        } else if (std::strcmp(argv[i], "--bezel") == 0 && i + 1 < argc) {
            float bx = 0.0f, by = 0.0f;
            int n = std::sscanf(argv[++i], "%f,%f", &bx, &by);
            if (n == 2) { bezelX = bx; bezelY = by; }
            else if (n == 1) { bezelX = bx; bezelY = bx; }
        } else if (std::strcmp(argv[i], "--identify") == 0 || std::strcmp(argv[i], "--id") == 0) {
            identifyOnly = true;
        } else if (std::strcmp(argv[i], "--align") == 0) {
            alignOnly = true;
        } else if (std::strcmp(argv[i], "--label") == 0) {
            showLabel = true;
        } else if (std::strcmp(argv[i], "--layout") == 0 && i + 1 < argc) {
            std::string l = argv[++i];
            if (l == "grid") layout = WallLayout::Grid2x2;
            else if (l == "vstack") layout = WallLayout::VStack;
            else if (l == "hstack") layout = WallLayout::HStack;
            else layout = WallLayout::Mirror;
        }
    }

    if (inW <= 0 || inH <= 0) {
        std::cerr << "Invalid --in size\n";
        return 1;
    }

    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);

    int fd = open(cardPath.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        std::perror(("open " + cardPath).c_str());
        return 1;
    }
    drmModeRes* res = drmModeGetResources(fd);
    if (!res) {
        std::cerr << "drmModeGetResources failed\n";
        close(fd);
        return 1;
    }

    std::vector<drmModeConnector*> connected;
    for (int i = 0; i < res->count_connectors; ++i) {
        drmModeConnector* c = drmModeGetConnector(fd, res->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) connected.push_back(c);
        else drmModeFreeConnector(c);
    }

    std::vector<drmModeConnector*> chosen;
    if (!reqConns.empty()) {
        for (const auto& name : reqConns) {
            for (auto* c : connected) {
                if (connectorName(c) == name) { chosen.push_back(c); break; }
            }
        }
    } else {
        for (size_t i = 0; i < connected.size() && i < 4; ++i) chosen.push_back(connected[i]);
    }

    std::vector<Output> outputs;
    std::vector<uint32_t> usedCrtcs;
    for (auto* c : chosen) {
        uint32_t crtc = pickCrtc(fd, res, c, usedCrtcs);
        if (crtc == 0) continue;
        Output o;
        o.name = connectorName(c);
        o.connId = c->connector_id;
        o.crtcId = crtc;
        o.mode = pickMode(c, modeW, modeH);
        o.savedCrtc = drmModeGetCrtc(fd, crtc);
        if (!o.bufs[0].create(fd, o.mode.hdisplay, o.mode.vdisplay) ||
            !o.bufs[1].create(fd, o.mode.hdisplay, o.mode.vdisplay)) {
            o.bufs[0].destroy(fd);
            o.bufs[1].destroy(fd);
            if (o.savedCrtc) drmModeFreeCrtc(o.savedCrtc);
            continue;
        }
        usedCrtcs.push_back(crtc);
        std::cerr << "  OUT[" << outputs.size() << "] -> " << o.name
                  << " (" << o.mode.hdisplay << "x" << o.mode.vdisplay
                  << "@" << o.mode.vrefresh << "Hz)\n";
        outputs.push_back(std::move(o));
    }

    for (auto* c : connected) drmModeFreeConnector(c);
    drmModeFreeResources(res);

    if (outputs.empty()) {
        std::cerr << "No connected DRM outputs available.\n";
        close(fd);
        return 1;
    }

    // Standalone connector identification / bezel alignment test screen (no stdin video required)
    if (identifyOnly || alignOnly) {
        std::vector<SubRect> alignRects;
        computeLayoutRects(layout, static_cast<int>(outputs.size()), inW, inH, bezelX, bezelY, alignRects);
        std::cerr << (alignOnly ? "Showing bezel alignment grid" : "Showing connector IDs")
                  << " on " << outputs.size() << " display(s) (bezel=" << bezelX << "," << bezelY
                  << "). Press Ctrl+C to exit.\n";
        for (size_t i = 0; i < outputs.size(); ++i) {
            auto& o = outputs[i];
            auto& b = o.bufs[0];
            int stridePx = static_cast<int>(b.stride / sizeof(uint32_t));
            if (alignOnly) {
                drawAlignWallScreen(reinterpret_cast<uint32_t*>(b.map),
                                    static_cast<int>(b.w), static_cast<int>(b.h),
                                    stridePx, alignRects[i], o.name, static_cast<int>(i));
            } else {
                drawIdentifyScreen(reinterpret_cast<uint32_t*>(b.map),
                                   static_cast<int>(b.w), static_cast<int>(b.h),
                                   stridePx, o.name, static_cast<int>(i), o.mode.vrefresh);
            }
            drmModeSetCrtc(fd, o.crtcId, b.fbId, 0, 0, &o.connId, 1, &o.mode);
            o.modeSet = true;
        }
        while (!gStop.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        for (auto& o : outputs) {
            if (o.savedCrtc) {
                drmModeSetCrtc(fd, o.savedCrtc->crtc_id, o.savedCrtc->buffer_id,
                               o.savedCrtc->x, o.savedCrtc->y, &o.connId, 1, &o.savedCrtc->mode);
                drmModeFreeCrtc(o.savedCrtc);
            }
            o.bufs[0].destroy(fd);
            o.bufs[1].destroy(fd);
        }
        close(fd);
        return 0;
    }

    // Precompute bezel-compensated sub-rect + X lookup table per output
    std::vector<SubRect> subRects;
    const int nOut = static_cast<int>(outputs.size());
    computeLayoutRects(layout, nOut, inW, inH, bezelX, bezelY, subRects);
    for (int i = 0; i < nOut; ++i) {
        const auto& sr = subRects[static_cast<size_t>(i)];
        auto& o = outputs[static_cast<size_t>(i)];
        int dw = static_cast<int>(o.mode.hdisplay);
        o.srcXMap.resize(static_cast<size_t>(dw));
        for (int x = 0; x < dw; ++x) {
            int sx = sr.x + (x * sr.w) / dw;
            o.srcXMap[static_cast<size_t>(x)] = std::max(0, std::min(inW - 1, sx));
        }
    }

    std::vector<uint32_t> frameBuf(static_cast<size_t>(inW) * static_cast<size_t>(inH));
    const size_t frameBytes = frameBuf.size() * sizeof(uint32_t);

    auto waitFlips = [&](int maxMs) {
        drmEventContext ev{};
        ev.version = DRM_EVENT_CONTEXT_VERSION;
        ev.page_flip_handler = onPageFlip;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxMs);
        while (true) {
            bool any = false;
            for (const auto& o : outputs) if (o.flipPending) any = true;
            if (!any) break;
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            int rem = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            pollfd pfd{fd, POLLIN, 0};
            if (poll(&pfd, 1, std::max(1, rem)) > 0 && (pfd.revents & POLLIN)) {
                drmHandleEvent(fd, &ev);
            } else {
                break;
            }
        }
    };

    while (!gStop.load(std::memory_order_relaxed)) {
        if (!readExact(STDIN_FILENO, reinterpret_cast<uint8_t*>(frameBuf.data()), frameBytes)) {
            break;
        }
        waitFlips(20);

        for (size_t i = 0; i < outputs.size(); ++i) {
            auto& o = outputs[i];
            if (o.flipPending) continue;
            auto& b = o.bufs[o.backIdx];
            const auto& sr = subRects[i];
            int stridePx = static_cast<int>(b.stride / sizeof(uint32_t));
            blitSubRect(frameBuf.data(), inW, inH, sr.x, sr.y, sr.w, sr.h,
                        reinterpret_cast<uint32_t*>(b.map),
                        static_cast<int>(b.w), static_cast<int>(b.h), stridePx, o.srcXMap);

            if (showLabel) {
                int sc = std::max(2, static_cast<int>(b.h) / 140);
                int pad = std::max(16, static_cast<int>(b.w) / 24);
                drawTextScaled(reinterpret_cast<uint32_t*>(b.map),
                               static_cast<int>(b.w), static_cast<int>(b.h), stridePx,
                               pad, pad, o.name, sc, 0x00FFFFFFu, true, 0x00000000u);
            }

            if (!o.modeSet) {
                if (drmModeSetCrtc(fd, o.crtcId, b.fbId, 0, 0, &o.connId, 1, &o.mode) == 0) {
                    o.modeSet = true;
                    o.backIdx ^= 1;
                }
            } else {
                if (drmModePageFlip(fd, o.crtcId, b.fbId, DRM_MODE_PAGE_FLIP_EVENT, &o) == 0) {
                    o.flipPending = true;
                    o.backIdx ^= 1;
                } else {
                    drmModeSetCrtc(fd, o.crtcId, b.fbId, 0, 0, &o.connId, 1, &o.mode);
                    o.backIdx ^= 1;
                }
            }
        }
    }

    waitFlips(50);
    for (auto& o : outputs) {
        if (o.savedCrtc) {
            drmModeSetCrtc(fd, o.savedCrtc->crtc_id, o.savedCrtc->buffer_id,
                           o.savedCrtc->x, o.savedCrtc->y, &o.connId, 1, &o.savedCrtc->mode);
            drmModeFreeCrtc(o.savedCrtc);
        }
        o.bufs[0].destroy(fd);
        o.bufs[1].destroy(fd);
    }
    close(fd);
    return 0;
}
