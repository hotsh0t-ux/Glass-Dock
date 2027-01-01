#include "gfx.h"
#include <map>

using namespace Gdiplus;

bool Surface::Resize(int w, int h) {
    w = std::max(w, 1);
    h = std::max(h, 1);
    if (w == w_ && h == h_ && px_) return true;
    Release();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc_ = CreateCompatibleDC(nullptr);
    bmp_ = CreateDIBSection(dc_, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px_), nullptr, 0);
    if (!dc_ || !bmp_ || !px_) { Release(); return false; }
    old_ = SelectObject(dc_, bmp_);
    w_ = w;
    h_ = h;
    image_.reset(new Bitmap(w, h, w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(px_)));
    return true;
}

void Surface::Release() {
    image_.reset();
    if (dc_ && old_) SelectObject(dc_, old_);
    if (bmp_) DeleteObject(bmp_);
    if (dc_) DeleteDC(dc_);
    dc_ = nullptr; bmp_ = nullptr; old_ = nullptr; px_ = nullptr;
    w_ = h_ = 0;
}

void Surface::Clear() {
    if (px_) memset(px_, 0, static_cast<size_t>(w_) * h_ * 4);
}

// ---- Wallpaper fallback ---------------------------------------------------

namespace {
Surface g_wall;
bool g_wallValid = false;

void BuildWallpaper() {
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (!g_wall.Resize(sw, sh)) return;
    Graphics g(g_wall.Image());
    LinearGradientBrush grad(Point(0, 0), Point(sw, sh), Color(255, 58, 88, 150), Color(255, 128, 80, 140));
    g.FillRectangle(&grad, 0, 0, sw, sh);
    wchar_t path[MAX_PATH] = L"";
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    if (path[0]) {
        Image img(path);
        if (img.GetLastStatus() == Ok && img.GetWidth() && img.GetHeight()) {
            // Same as the Windows "Fill" wallpaper mode.
            float k = std::max(sw / float(img.GetWidth()), sh / float(img.GetHeight()));
            float w = img.GetWidth() * k, h = img.GetHeight() * k;
            g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
            g.DrawImage(&img, (sw - w) / 2, (sh - h) / 2, w, h);
        }
    }
    g_wallValid = true;
}

// One horizontal box-blur pass; reads src rows and writes them transposed into dst.
void BoxPass(const uint32_t* src, uint32_t* dst, int w, int h, int r) {
    const int n = r * 2 + 1;
    const uint32_t mul = (1u << 16) / n;
    for (int y = 0; y < h; ++y) {
        const uint32_t* row = src + static_cast<size_t>(y) * w;
        uint32_t sr = 0, sg = 0, sb = 0;
        for (int i = -r; i <= r; ++i) {
            uint32_t c = row[std::clamp(i, 0, w - 1)];
            sr += (c >> 16) & 255; sg += (c >> 8) & 255; sb += c & 255;
        }
        for (int x = 0; x < w; ++x) {
            dst[static_cast<size_t>(x) * h + y] =
                (((sr * mul) >> 16) << 16) | (((sg * mul) >> 16) << 8) | ((sb * mul) >> 16);
            uint32_t a = row[std::min(x + r + 1, w - 1)], b = row[std::max(x - r, 0)];
            sr += ((a >> 16) & 255) - ((b >> 16) & 255);
            sg += ((a >> 8) & 255) - ((b >> 8) & 255);
            sb += (a & 255) - (b & 255);
        }
    }
}
}  // namespace

void ReloadWallpaper() { g_wallValid = false; }

bool Backdrop::Update(const RECT& rc, bool live, int blurRadius) {
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || !raw_.Resize(w, h)) return false;
    bool copied = false;
    if (live) {
        HDC screen = GetDC(nullptr);
        copied = BitBlt(raw_.Dc(), 0, 0, w, h, screen, rc.left, rc.top, SRCCOPY) != 0;
        ReleaseDC(nullptr, screen);
    }
    if (!copied) {
        if (!g_wallValid) BuildWallpaper();
        BitBlt(raw_.Dc(), 0, 0, w, h, g_wall.Dc(), rc.left, rc.top, SRCCOPY);
    }
    GdiFlush();

    const size_t count = static_cast<size_t>(w) * h;
    uint64_t hash = 1469598103934665603ull;
    const uint32_t* p = raw_.Pixels();
    size_t i = 0;
    for (; i + 1 < count; i += 2) {  // two pixels at a time
        const uint64_t two = (static_cast<uint64_t>(p[i + 1] & 0xffffff) << 32) | (p[i] & 0xffffff);
        hash = (hash ^ two) * 1099511628211ull;
        hash ^= hash >> 32;
    }
    if (i < count) hash = (hash ^ (p[i] & 0xffffff)) * 1099511628211ull;
    bool same = valid_ && hash == hash_ && blurRadius == radius_ && EqualRect(&rc, &rect_);
    if (same) return false;

    hash_ = hash; rect_ = rc; radius_ = blurRadius; valid_ = true;
    blurred_.assign(p, p + count);
    temp_.resize(count);
    if (blurRadius > 0) {
        for (int pass = 0; pass < 2; ++pass) {
            BoxPass(blurred_.data(), temp_.data(), w, h, blurRadius);
            BoxPass(temp_.data(), blurred_.data(), h, w, blurRadius);
        }
    }
    return true;
}

// ---- Glass -----------------------------------------------------------------

void DrawGlass(Surface& dst, const Backdrop& bg, POINT origin,
               float x, float y, float w, float h, float radius,
               float scale, bool liquid, bool light, bool shadow) {
    const float hw = w / 2, hh = h / 2, cx = x + hw, cy = y + hh;
    radius = std::min(radius, std::min(hw, hh));
    const float shadowSize = shadow ? 16 * scale : 0;
    const int x0 = std::max(0, static_cast<int>(x - shadowSize - 1));
    const int y0 = std::max(0, static_cast<int>(y - shadowSize - 1));
    const int x1 = std::min(dst.Width(), static_cast<int>(x + w + shadowSize + 2));
    // Under the dock, two rows stay empty so the auto-hidden taskbar can still be summoned.
    const int y1 = std::min(dst.Height() - (shadow ? 2 : 0), static_cast<int>(y + h + shadowSize + 2));

    const float bezel = 22 * scale, strength = 20 * scale;
    // 50% transparency is the original look; 100% removes the tint altogether.
    const float tint = std::min(0.85f, (light ? 0.42f : 0.34f) * (100 - g_settings.clear) / 50.f);
    const float tr = light ? 250.f : 28.f, tg = light ? 250.f : 30.f, tb = light ? 255.f : 40.f;

    // Everything about a pixel that depends on its place in the slab, not on what is behind it.
    struct Place { float cover, sa, edge, add; int rx, ry, gx, gy, bx, by; };

    for (int py = y0; py < y1; ++py) {
        uint32_t* out = dst.Pixels() + static_cast<size_t>(py) * dst.Width();
        auto place = [&](int px) {
            Place at{};
            float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            float qx = std::fabs(dx) - (hw - radius), qy = std::fabs(dy) - (hh - radius);
            float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
            float corner = std::sqrt(ox * ox + oy * oy);
            float d = corner + std::min(std::max(qx, qy), 0.f) - radius;  // < 0 inside
            at.cover = std::clamp(0.5f - d, 0.f, 1.f);
            if (shadow && d > -1 && d < shadowSize) {
                float t = 1 - std::max(d, 0.f) / shadowSize;
                at.sa = 0.22f * t * t;
            }
            if (at.cover <= 0) return at;

            float nx, ny;
            if (qx > 0 && qy > 0) { nx = ox / corner; ny = oy / corner; }
            else if (qx > qy) { nx = 1; ny = 0; }
            else { nx = 0; ny = 1; }
            if (dx < 0) nx = -nx;
            if (dy < 0) ny = -ny;

            float depth = std::max(-d, 0.f);
            const float edge = at.edge = depth < bezel ? 1 - depth / bezel : 0;
            if (liquid && edge > 0) {
                // Lens: bend the background near the rim, red and blue slightly differently.
                float disp = strength * edge * edge;
                at.rx = static_cast<int>(std::lround(nx * disp * 1.04f));
                at.ry = static_cast<int>(std::lround(ny * disp * 1.04f));
                at.gx = static_cast<int>(std::lround(nx * disp));
                at.gy = static_cast<int>(std::lround(ny * disp));
                at.bx = static_cast<int>(std::lround(nx * disp * 0.96f));
                at.by = static_cast<int>(std::lround(ny * disp * 0.96f));
            }
            // Specular rim lit from the top-left (and its reflection bottom-right).
            float rim = std::max(0.f, 1 - depth / (1.6f * scale));
            float facing = std::fabs(nx * -0.45f + ny * -0.89f);
            at.add = rim * (30 + 150 * facing * facing * facing);
            if (liquid) at.add += 26 * edge * edge * edge;
            return at;
        };

        // Between the rounded ends a whole row has the same distance to the rim.
        const float above = std::fabs(py + 0.5f - cy) - (hh - radius);
        const float reach = hw - radius + std::min(0.f, above) - 1;
        const int same0 = static_cast<int>(std::ceil(cx - reach)), same1 = static_cast<int>(std::floor(cx + reach));
        Place at{};
        for (int px = x0; px < x1; ++px) {
            if (px == x0 || px <= same0 || px >= same1) at = place(px);
            const float cover = at.cover, sa = at.sa;
            if (cover <= 0) {
                if (sa > 0) out[px] = static_cast<uint32_t>(sa * 255) << 24;
                continue;
            }
            int sx = origin.x + px, sy = origin.y + py;
            float r, g, b;
            if (liquid && at.edge > 0) {
                uint32_t cr = bg.Sample(sx + at.rx, sy + at.ry);
                uint32_t cg = bg.Sample(sx + at.gx, sy + at.gy);
                uint32_t cb = bg.Sample(sx + at.bx, sy + at.by);
                r = static_cast<float>((cr >> 16) & 255);
                g = static_cast<float>((cg >> 8) & 255);
                b = static_cast<float>(cb & 255);
            } else {
                uint32_t c = bg.Sample(sx, sy);
                r = static_cast<float>((c >> 16) & 255);
                g = static_cast<float>((c >> 8) & 255);
                b = static_cast<float>(c & 255);
            }

            // Boost colour, then tint for contrast.
            float lum = 0.299f * r + 0.587f * g + 0.114f * b;
            const float sat = liquid ? 1.45f : 1.2f;
            r = lum + (r - lum) * sat;
            g = lum + (g - lum) * sat;
            b = lum + (b - lum) * sat;
            r += (tr - r) * tint;
            g += (tg - g) * tint;
            b += (tb - b) * tint;

            r = std::clamp(r + at.add, 0.f, 255.f);
            g = std::clamp(g + at.add, 0.f, 255.f);
            b = std::clamp(b + at.add, 0.f, 255.f);

            float a = cover + sa * (1 - cover);
            out[px] = (static_cast<uint32_t>(a * 255 + 0.5f) << 24) |
                      (static_cast<uint32_t>(r * cover) << 16) |
                      (static_cast<uint32_t>(g * cover) << 8) |
                      static_cast<uint32_t>(b * cover);
        }
    }
}

// ---- Contrast --------------------------------------------------------------

bool DarkBehind(const Backdrop& bg, POINT origin, float x, float y, float w, float h, bool lightTheme, bool wasDark) {
    float sum = 0;
    for (int j = 0; j < 5; ++j)
        for (int i = 0; i < 9; ++i) {
            uint32_t c = bg.Sample(origin.x + static_cast<int>(x + w * (i + 0.5f) / 9),
                                   origin.y + static_cast<int>(y + h * (j + 0.5f) / 5));
            sum += 0.299f * ((c >> 16) & 255) + 0.587f * ((c >> 8) & 255) + 0.114f * (c & 255);
        }
    const float tint = std::min(0.85f, (lightTheme ? 0.42f : 0.34f) * (100 - g_settings.clear) / 50.f);
    const float seen = sum / 45 * (1 - tint) + (lightTheme ? 250.f : 30.f) * tint;
    return seen < (wasDark ? 145.f : 125.f);
}

namespace {
bool IsBlackLogo(Bitmap& icon) {
    BitmapData data{};
    Rect all(0, 0, icon.GetWidth(), icon.GetHeight());
    if (icon.LockBits(&all, ImageLockModeRead, PixelFormat32bppARGB, &data) != Ok) return false;
    int opaque = 0, black = 0;
    for (int y = 0; y < all.Height; ++y) {
        const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const BYTE*>(data.Scan0) +
                                                               static_cast<ptrdiff_t>(y) * data.Stride);
        for (int x = 0; x < all.Width; ++x) {
            uint32_t c = row[x];
            if ((c >> 24) < 160) continue;
            int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            int high = std::max({r, g, b}), low = std::min({r, g, b});
            ++opaque;
            if (high < 80 && high - low < 30) ++black;
        }
    }
    icon.UnlockBits(&data);
    // Mostly black, and a shape on transparency rather than a solid tile.
    return opaque > 0 && black > opaque * 0.85f && opaque < all.Width * all.Height * 0.7f;
}
}  // namespace

void DrawIconOn(Graphics& g, const std::shared_ptr<Bitmap>& icon, const RectF& to, bool dark) {
    static std::map<Bitmap*, std::pair<std::weak_ptr<Bitmap>, bool>> known;
    auto& entry = known[icon.get()];
    if (entry.first.lock() != icon) entry = {icon, IsBlackLogo(*icon)};
    if (!dark || !entry.second) {
        g.DrawImage(icon.get(), to);
        return;
    }
    ColorMatrix white = {{{0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 1, 0}, {0.96f, 0.96f, 0.96f, 0, 1}}};
    ImageAttributes attributes;
    attributes.SetColorMatrix(&white);
    g.DrawImage(icon.get(), to, 0, 0, static_cast<REAL>(icon->GetWidth()), static_cast<REAL>(icon->GetHeight()),
                UnitPixel, &attributes);
}

// ---- Drawing helpers -------------------------------------------------------

void RoundRectPath(GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = std::min(r * 2, std::min(w, h));
    if (d <= 0) { path.AddRectangle(RectF(x, y, w, h)); return; }
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

void FillRound(Graphics& g, const Color& c, float x, float y, float w, float h, float r) {
    GraphicsPath path;
    RoundRectPath(path, x, y, w, h, r);
    SolidBrush brush(c);
    g.FillPath(&brush, &path);
}

void DrawLabel(Graphics& g, const std::wstring& text, float x, float y, float w, float h,
               float size, const Color& color, bool bold, StringAlignment align) {
    FontFamily segoe(L"Segoe UI");
    const FontFamily* family = segoe.IsAvailable() ? &segoe : FontFamily::GenericSansSerif();
    Font font(family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat format;
    format.SetAlignment(align);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush brush(color);
    g.DrawString(text.c_str(), -1, &font, RectF(x, y, w, h), &format, &brush);
}

void Present(HWND hwnd, const Surface& s, int screenX, int screenY, BYTE opacity) {
    POINT pos{screenX, screenY}, src{0, 0};
    SIZE size{s.Width(), s.Height()};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    GdiFlush();
    UpdateLayeredWindow(hwnd, nullptr, &pos, &size, s.Dc(), &src, 0, &blend, ULW_ALPHA);
}
