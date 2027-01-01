#include "icons.h"
#include "gfx.h"
#include <map>
#include <tuple>

using namespace Gdiplus;

namespace {

constexpr int kFine = 4;  // shapes are drawn this many times larger, then averaged

// Draws shapes in white on transparent. One unit is the side of the symbol, (0, 0) its centre.
class Sketch {
public:
    explicit Sketch(Graphics& g) : g_(g) {}

    void Disc(float x, float y, float r) { Oval(x, y, r, r); }
    void Oval(float x, float y, float rx, float ry) {
        SolidBrush b(ink_);
        g_.FillEllipse(&b, x - rx, y - ry, rx * 2, ry * 2);
    }
    void Line(std::initializer_list<PointF> points, float width) {
        Pen pen(ink_, width);
        Round(pen);
        g_.DrawLines(&pen, points.begin(), static_cast<int>(points.size()));
    }
    void Arc(float x, float y, float r, float from, float sweep, float width) {
        Pen pen(ink_, width);
        Round(pen);
        g_.DrawArc(&pen, x - r, y - r, r * 2, r * 2, from, sweep);
    }
    // A filled shape whose corners are rounded by half of `soft`.
    void Shape(const GraphicsPath& path, float soft) {
        SolidBrush b(ink_);
        g_.FillPath(&b, &path);
        Pen pen(ink_, soft);
        Round(pen);
        g_.DrawPath(&pen, &path);
    }
    void Shape(std::initializer_list<PointF> points, float soft) {
        GraphicsPath path;
        path.AddPolygon(points.begin(), static_cast<int>(points.size()));
        Shape(path, soft);
    }
    void Box(float x, float y, float w, float h, float r) {
        GraphicsPath path;
        RoundRectPath(path, x, y, w, h, r);
        SolidBrush b(ink_);
        g_.FillPath(&b, &path);
    }
    // While erasing, shapes cut holes instead.
    void Erase(bool on) {
        ink_ = on ? Color(0, 0, 0, 0) : Color(255, 255, 255, 255);
        g_.SetCompositingMode(on ? CompositingModeSourceCopy : CompositingModeSourceOver);
        g_.SetSmoothingMode(on ? SmoothingModeNone : SmoothingModeAntiAlias);
    }
    void Faint(bool on) { ink_ = Color(on ? 80 : 255, 255, 255, 255); }

private:
    static void Round(Pen& pen) {
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        pen.SetLineJoin(LineJoinRound);
    }
    Graphics& g_;
    Color ink_{255, 255, 255, 255};
};

using P = PointF;

void Rays(Sketch& k, float from, float to, float width) {
    for (int i = 0; i < 8; ++i) {
        const float a = i * 0.785398f, x = std::cos(a), y = std::sin(a);
        k.Line({P(x * from, y * from), P(x * to, y * to)}, width);
    }
}

void Speaker(Sketch& k, float x, float size = 1) {
    auto at = [&](float px, float py) { return P(x + px * size, py * size); };
    k.Shape({at(-.31f, -.09f), at(-.2f, -.09f), at(-.01f, -.25f), at(-.01f, .25f), at(-.2f, .09f), at(-.31f, .09f)}, .09f);
}

void Plane(Sketch& k) {
    // Flying to the right; the lower half mirrors the upper one.
    GraphicsPath path;
    for (int side = 0; side < 2; ++side) {
        const float m = side ? 1.f : -1.f;
        GraphicsPath half;
        half.AddBezier(P(.46f, 0), P(.46f, .035f * m), P(.38f, .06f * m), P(.28f, .06f * m));
        half.AddLine(P(.28f, .06f * m), P(.13f, .06f * m));
        half.AddLine(P(.13f, .06f * m), P(-.1f, .43f * m));
        half.AddLine(P(-.1f, .43f * m), P(-.17f, .43f * m));
        half.AddLine(P(-.17f, .43f * m), P(-.07f, .06f * m));
        half.AddLine(P(-.07f, .06f * m), P(-.28f, .05f * m));
        half.AddLine(P(-.28f, .05f * m), P(-.37f, .16f * m));
        half.AddLine(P(-.37f, .16f * m), P(-.42f, .16f * m));
        half.AddLine(P(-.42f, .16f * m), P(-.38f, 0));
        half.CloseFigure();
        k.Shape(half, .045f);
    }
}

void Paint(Sketch& k, Icon icon, int level) {
    switch (icon) {
        case Icon::Wifi:
            // Three bands of a quarter circle, ending along its straight sides.
            for (int i = 2; i >= 0; --i) {
                constexpr float inner[] = {0, .28f, .525f}, outer[] = {.16f, .405f, .65f};
                GraphicsPath band;
                const float r = outer[i], q = inner[i], y = .29f;
                band.AddArc(-r, y - r, r * 2, r * 2, -135.f, 90.f);
                if (q > 0) band.AddArc(-q, y - q, q * 2, q * 2, -45.f, -90.f);
                else band.AddLine(P(0, y), P(0, y));
                band.CloseFigure();
                k.Faint(i >= level);
                // A faint band must not be painted over itself, so it goes without rounding.
                k.Shape(band, i >= level ? .001f : .035f);
            }
            break;
        case Icon::Bluetooth:
            k.Line({P(-.2f, -.2f), P(.2f, .19f), P(0, .4f), P(0, -.4f), P(.2f, -.19f), P(-.2f, .2f)}, .085f);
            break;
        case Icon::Plane: Plane(k); break;
        case Icon::Moon:
            k.Disc(0, 0, .41f);
            k.Erase(true);
            k.Disc(.19f, -.17f, .33f);
            break;
        case Icon::Night:  // the moon inside the sun
            k.Disc(0, 0, .29f);
            Rays(k, .385f, .455f, .085f);
            k.Erase(true);
            k.Disc(-.01f, .01f, .195f);
            k.Erase(false);
            k.Disc(.075f, -.07f, .155f);
            break;
        case Icon::Sun:
            k.Disc(0, 0, .2f);
            Rays(k, .33f, .435f, .09f);
            break;
        case Icon::Speaker:
            for (int i = 2; i >= 0; --i) {
                k.Faint(i >= level);
                k.Arc(-.1f, 0, .19f + .15f * i, -40.f, 80.f, .075f);
            }
            k.Faint(false);
            Speaker(k, -.12f);
            break;
        case Icon::Muted:
            Speaker(k, .24f, 1.45f);
            k.Erase(true);
            k.Line({P(-.36f, -.36f), P(.36f, .36f)}, .19f);
            k.Erase(false);
            k.Line({P(-.36f, -.36f), P(.36f, .36f)}, .08f);
            break;
        case Icon::Play: k.Shape({P(-.22f, -.29f), P(.3f, 0), P(-.22f, .29f)}, .11f); break;
        case Icon::Pause:
            k.Box(-.28f, -.34f, .2f, .68f, .06f);
            k.Box(.08f, -.34f, .2f, .68f, .06f);
            break;
        case Icon::Prev:
        case Icon::Next: {
            const float m = icon == Icon::Next ? 1.f : -1.f;
            k.Shape({P(-.4f * m, -.2f), P(-.05f * m, 0), P(-.4f * m, .2f)}, .1f);
            k.Shape({P(.05f * m, -.2f), P(.4f * m, 0), P(.05f * m, .2f)}, .1f);
            break;
        }
        case Icon::Note:
            k.Oval(-.23f, .29f, .145f, .115f);
            k.Oval(.23f, .2f, .145f, .115f);
            k.Line({P(-.12f, .28f), P(-.12f, -.26f)}, .07f);
            k.Line({P(.34f, .19f), P(.34f, -.35f)}, .07f);
            k.Shape({P(-.12f, -.27f), P(.34f, -.36f), P(.34f, -.24f), P(-.12f, -.15f)}, .07f);
            break;
        case Icon::Chevron: k.Line({P(-.12f, -.26f), P(.14f, 0), P(-.12f, .26f)}, .11f); break;
        case Icon::Back: k.Line({P(.12f, -.26f), P(-.14f, 0), P(.12f, .26f)}, .11f); break;
        case Icon::Lock:
            k.Line({P(-.18f, 0), P(-.18f, -.2f)}, .09f);
            k.Line({P(.18f, 0), P(.18f, -.2f)}, .09f);
            k.Arc(0, -.2f, .18f, 180.f, 180.f, .09f);
            k.Box(-.3f, -.06f, .6f, .48f, .1f);
            break;
        case Icon::Check: k.Line({P(-.32f, .03f), P(-.09f, .27f), P(.32f, -.27f)}, .11f); break;
        case Icon::Bolt:
            k.Shape({P(.08f, -.42f), P(-.24f, .06f), P(-.02f, .06f), P(-.08f, .42f), P(.24f, -.08f), P(.02f, -.08f)}, .05f);
            break;
    }
}

// A finished symbol: n x n pixels in its colour. Averaging by hand keeps overlapping parts of a
// see-through symbol even, and a cached picture is quicker to draw than its shapes.
std::shared_ptr<Bitmap> Make(Icon icon, int n, float cx, float cy, float size, Color color, int level) {
    Surface fine;
    if (!fine.Resize(n * kFine, n * kFine)) return nullptr;
    fine.Clear();
    {
        Graphics g(fine.Image());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.TranslateTransform(cx * kFine, cy * kFine);
        g.ScaleTransform(size * kFine, size * kFine);
        Sketch sketch(g);
        Paint(sketch, icon, level);
    }
    auto result = std::make_shared<Bitmap>(n, n, PixelFormat32bppPARGB);
    BitmapData data{};
    Rect all(0, 0, n, n);
    if (result->LockBits(&all, ImageLockModeWrite, PixelFormat32bppPARGB, &data) != Ok) return nullptr;
    for (int y = 0; y < n; ++y) {
        auto* out = reinterpret_cast<uint32_t*>(static_cast<BYTE*>(data.Scan0) + static_cast<ptrdiff_t>(y) * data.Stride);
        for (int x = 0; x < n; ++x) {
            uint32_t sum = 0;
            for (int j = 0; j < kFine; ++j)
                for (int i = 0; i < kFine; ++i)
                    sum += fine.Pixels()[static_cast<size_t>(y * kFine + j) * n * kFine + x * kFine + i] >> 24;
            const float a = sum / (255.f * kFine * kFine) * color.GetA() / 255;
            auto part = [a](BYTE c) { return static_cast<uint32_t>(c * a + 0.5f); };
            out[x] = part(255) << 24 | part(color.GetR()) << 16 | part(color.GetG()) << 8 | part(color.GetB());
        }
    }
    result->UnlockBits(&data);
    return result;
}

}  // namespace

void DrawIcon(Graphics& g, Icon icon, float cx, float cy, float size, const Color& color, int level) {
    // Placed to a quarter of a pixel, so a symbol stays sharp and still moves smoothly.
    const int n = static_cast<int>(std::ceil(size * 1.1f)) + 2;
    const float left = std::floor(cx - n / 2.f), top = std::floor(cy - n / 2.f);
    const int fx = static_cast<int>((cx - left - n / 2.f) * 4), fy = static_cast<int>((cy - top - n / 2.f) * 4);
    if (icon != Icon::Wifi && icon != Icon::Speaker) level = 3;
    using Key = std::tuple<int, int, int, int, int, ARGB>;
    static std::map<Key, std::shared_ptr<Bitmap>> known;
    if (known.size() > 400) known.clear();  // sizes and colours that are no longer used
    auto& picture = known[Key(static_cast<int>(icon), static_cast<int>(size * 16), fx, fy, level, color.GetValue())];
    if (!picture) picture = Make(icon, n, n / 2.f + fx / 4.f, n / 2.f + fy / 4.f, size, color, level);
    if (picture) g.DrawImage(picture.get(), RectF(left, top, static_cast<float>(n), static_cast<float>(n)));
}

void DrawBattery(Graphics& g, float x, float y, float w, float h, int percent, bool charging, const Color& c) {
    const Color faint(static_cast<BYTE>(c.GetA() * 0.45f), c.GetR(), c.GetG(), c.GetB());
    const float line = std::max(1.f, h * 0.09f), body = w - h * 0.22f;
    Pen pen(faint, line);
    GraphicsPath shell;
    RoundRectPath(shell, x + line / 2, y + line / 2, body - line, h - line, h * 0.32f);
    g.DrawPath(&pen, &shell);
    FillRound(g, faint, x + body + h * 0.07f, y + h * 0.33f, h * 0.13f, h * 0.34f, h * 0.065f);
    const float gap = line + h * 0.09f, inner = (body - gap * 2) * std::clamp(percent, 0, 100) / 100.f;
    const Color fill = charging ? Color(255, 52, 199, 89) : percent <= 20 ? Color(255, 255, 69, 58) : c;
    if (inner > 0) FillRound(g, fill, x + gap, y + gap, inner, h - gap * 2, h * 0.2f);
    if (charging) DrawIcon(g, Icon::Bolt, x + body / 2, y + h / 2, h * 0.95f, c);
}
