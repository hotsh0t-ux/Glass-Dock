// The shape and drawing of the genie effect. No Windows calls, so it can be tested anywhere.
//
// The curves in GenieShape are ported from src/genie.rs of Lumra
// (https://github.com/nylla8444/lumra), Copyright (c) 2026 Allyn Ralf Ledesma,
// MIT License. The full notice is in THIRD-PARTY.txt.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

struct GenieRect { float l, t, r, b; };
struct GenieBox { int l, t, r, b; };  // pixels, right and bottom excluded

inline float GenieMix(float a, float b, float k) { return a + (b - a) * k; }
// Starts and ends gently.
inline float GenieSoft(float k) {
    k = std::max(0.f, std::min(1.f, k));
    return k * k * (3 - 2 * k);
}

// p goes from 0 (window in its place) to 1 (inside the icon). First the lower end reaches for
// the icon and the sides bend, then everything slides down between them.
struct GenieShape {
    GenieRect from, icon;
    float reach, slide, goal, top, bottom;
    GenieShape(const GenieRect& f, const GenieRect& i, float p) : from(f), icon(i) {
        reach = GenieSoft(p / 0.5f);
        slide = GenieSoft((p - 0.12f) / 0.88f);
        goal = (i.t + i.b) / 2;
        top = GenieMix(f.t, goal, slide);
        bottom = GenieMix(f.b, goal, reach);
    }
    // Left and right end of the window's line at screen height y.
    void Ends(float y, float& l, float& r) const {
        const float bend = GenieSoft((y - from.t) / std::max(goal - from.t, 1.f)) * reach;
        l = GenieMix(from.l, icon.l, bend);
        r = GenieMix(from.r, icon.r, bend);
    }
    // The pixels it can touch in a picture of w x h whose top left is at (ox, oy) on screen.
    // The sides only ever bend one way, so the top and bottom lines are the widest.
    GenieBox Bounds(float ox, float oy, int w, int h) const {
        float l0, r0, l1, r1;
        Ends(top, l0, r0);
        Ends(bottom, l1, r1);
        return {std::max(0, static_cast<int>(std::floor(std::min(l0, l1) - ox)) - 1),
                std::max(0, static_cast<int>(std::floor(top - oy))),
                std::min(w, static_cast<int>(std::ceil(std::max(r0, r1) - ox)) + 1),
                std::min(h, static_cast<int>(std::ceil(bottom - oy)))};
    }
};

// A picture (premultiplied ARGB) with copies half as large each, so shrinking does not flicker.
struct GeniePicture {
    struct Level { int w, h; std::vector<uint32_t> px; };
    std::vector<Level> levels;

    size_t Bytes() const {
        size_t n = 0;
        for (const auto& l : levels) n += l.px.size() * 4;
        return n;
    }

    void Build(int w, int h, std::vector<uint32_t> px) {
        levels.clear();
        levels.push_back({w, h, std::move(px)});
        while (levels.size() < 7 && levels.back().w > 1 && levels.back().h > 1) {
            const Level& big = levels.back();
            Level s{(big.w + 1) / 2, (big.h + 1) / 2, {}};
            s.px.resize(static_cast<size_t>(s.w) * s.h);
            auto mean = [](uint32_t a, uint32_t b) { return (a & b) + (((a ^ b) & 0xfefefefeu) >> 1); };
            const int whole = big.w / 2;
            for (int y = 0; y < s.h; ++y) {
                const uint32_t* a = &big.px[static_cast<size_t>(2 * y) * big.w];
                const uint32_t* b = &big.px[static_cast<size_t>(std::min(2 * y + 1, big.h - 1)) * big.w];
                uint32_t* out = &s.px[static_cast<size_t>(y) * s.w];
                for (int x = 0; x < whole; ++x)
                    out[x] = mean(mean(a[2 * x], a[2 * x + 1]), mean(b[2 * x], b[2 * x + 1]));
                if (whole < s.w) out[whole] = mean(a[2 * whole], b[2 * whole]);
            }
            levels.push_back(std::move(s));
        }
    }
};

// `fraction` of 256 of a premultiplied pixel.
inline uint32_t GenieFade(uint32_t c, uint32_t fraction) {
    return ((((c >> 8) & 0x00ff00ffu) * fraction) & 0xff00ff00u) | ((((c & 0x00ff00ffu) * fraction) >> 8) & 0x00ff00ffu);
}
// From a to b, `fraction` of 256 of the way. Two equal colours stay exactly the same.
inline uint32_t GenieBlend(uint32_t a, uint32_t b, uint32_t fraction) {
    const uint32_t rest = 256 - fraction;
    return ((((a >> 8) & 0x00ff00ffu) * rest + ((b >> 8) & 0x00ff00ffu) * fraction) & 0xff00ff00u) |
           ((((a & 0x00ff00ffu) * rest + (b & 0x00ff00ffu) * fraction) >> 8) & 0x00ff00ffu);
}

// Draws rows [fromRow, toRow) of the bent picture into dst (dw x dh, already cleared), whose top
// left is at (ox, oy) on screen. Rows do not depend on each other. `line` is working space.
inline void GenieDraw(const GeniePicture& pic, const GenieShape& s, uint32_t* dst, int dw, int dh, float ox, float oy,
                      int fromRow, int toRow, std::vector<uint32_t>& line) {
    const float tall = s.bottom - s.top;
    if (pic.levels.empty() || tall < 0.5f) return;
    const int first = std::max({0, fromRow, static_cast<int>(std::floor(s.top - oy))});
    const int last = std::min({dh, toRow, static_cast<int>(std::ceil(s.bottom - oy))});
    for (int row = first; row < last; ++row) {
        const float y = row + oy + 0.5f;
        if (y < s.top || y >= s.bottom) continue;
        float l, r;
        s.Ends(y, l, r);
        const float wide = r - l;
        if (wide < 0.5f) continue;
        // A smaller copy once the picture is squeezed in either direction, so no lines are skipped.
        size_t level = 0;
        while (level + 1 < pic.levels.size() &&
               (pic.levels[level + 1].w >= wide || pic.levels[level + 1].h >= 1.5f * tall)) ++level;
        const GeniePicture::Level& src = pic.levels[level];

        const float left = l - ox, right = r - ox;
        const int x0 = std::max(0, static_cast<int>(std::floor(left)));
        const int x1 = std::min(dw, static_cast<int>(std::ceil(right)));
        if (x0 >= x1) continue;

        const float v = std::max(0.f, std::min(src.h - 1.f, (y - s.top) / tall * src.h - 0.5f));
        const int v256 = static_cast<int>(v * 256 + 0.5f);  // rounded, so an unbent picture is copied exactly
        const int sy = v256 >> 8;
        const uint32_t fy = v256 & 255;
        const uint32_t* in = &src.px[static_cast<size_t>(sy) * src.w];
        if (fy) {
            const uint32_t* below = &src.px[static_cast<size_t>(std::min(sy + 1, src.h - 1)) * src.w];
            if (line.size() < static_cast<size_t>(src.w)) line.resize(src.w);
            uint32_t* mixed = line.data();
            for (int x = 0; x < src.w; ++x) mixed[x] = GenieBlend(in[x], below[x], fy);
            in = mixed;
        }

        uint32_t* out = dst + static_cast<size_t>(row) * dw;
        // Position in the picture, in 1/65536 pixels.
        const double step = static_cast<double>(src.w) / wide;
        const int64_t du = static_cast<int64_t>(step * 65536);
        int64_t u = static_cast<int64_t>(((x0 + 0.5 - left) * step - 0.5) * 65536) + 128;
        const int64_t end = static_cast<int64_t>(src.w - 1) << 16;
        int x = x0;
        for (; x < x1 && u < 0; ++x, u += du) out[x] = in[0];
        for (; x < x1 && u < end; ++x, u += du) {
            const uint32_t* c = in + (u >> 16);
            out[x] = GenieBlend(c[0], c[1], static_cast<uint32_t>(u >> 8) & 255);
        }
        for (; x < x1; ++x) out[x] = in[src.w - 1];
        // Soft edges: only the covered part of the outermost pixels.
        auto edge = [&](int at) {
            const float cover = std::min(at + 1.f, right) - std::max(static_cast<float>(at), left);
            if (cover < 1) out[at] = GenieFade(out[at], static_cast<uint32_t>(std::max(0.f, cover) * 256));
        };
        edge(x0);
        if (x1 - 1 > x0) edge(x1 - 1);
    }
}
