// Surfaces, backdrop capture and the glass renderer (all CPU, no GPU buffers).
#pragma once
#include "common.h"

// A 32-bit premultiplied top-down bitmap usable from both GDI and GDI+.
class Surface {
public:
    Surface() = default;
    ~Surface() { Release(); }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    bool Resize(int w, int h);
    void Clear();
    uint32_t* Pixels() const { return px_; }
    HDC Dc() const { return dc_; }
    int Width() const { return w_; }
    int Height() const { return h_; }
    Gdiplus::Bitmap* Image() const { return image_.get(); }
private:
    void Release();
    HDC dc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ old_ = nullptr;
    uint32_t* px_ = nullptr;
    int w_ = 0, h_ = 0;
    std::unique_ptr<Gdiplus::Bitmap> image_;
};

// Pixels behind a window, blurred. Coordinates are screen coordinates.
class Backdrop {
public:
    // Returns true when the content changed since the previous call.
    bool Update(const RECT& screenRect, bool live, int blurRadius);
    uint32_t Sample(int sx, int sy) const {
        if (!valid_) return 0x404050;
        const int w = rect_.right - rect_.left, h = rect_.bottom - rect_.top;
        const int x = std::clamp(sx - static_cast<int>(rect_.left), 0, w - 1);
        const int y = std::clamp(sy - static_cast<int>(rect_.top), 0, h - 1);
        return blurred_[static_cast<size_t>(y) * w + x];
    }
    void Invalidate() { valid_ = false; }
    bool Valid() const { return valid_; }
private:
    Surface raw_;
    std::vector<uint32_t> blurred_, temp_;
    RECT rect_{};
    int radius_ = -1;
    uint64_t hash_ = 0;
    bool valid_ = false;
};

// Draws a rounded glass slab into dst. origin = screen position of dst's (0,0).
void DrawGlass(Surface& dst, const Backdrop& bg, POINT origin,
               float x, float y, float w, float h, float radius,
               float scale, bool liquid, bool light, bool shadow);

// True when the glass over this area comes out dark, so text on it should be white.
// wasDark adds some hysteresis so a busy background does not make it flicker.
bool DarkBehind(const Backdrop& bg, POINT origin, float x, float y, float w, float h, bool lightTheme, bool wasDark);
// Draws an icon; black one-colour logos are turned white on dark glass.
void DrawIconOn(Gdiplus::Graphics& g, const std::shared_ptr<Gdiplus::Bitmap>& icon, const Gdiplus::RectF& to, bool dark);

void RoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r);
void FillRound(Gdiplus::Graphics& g, const Gdiplus::Color& c, float x, float y, float w, float h, float r);
void DrawLabel(Gdiplus::Graphics& g, const std::wstring& text, float x, float y, float w, float h,
               float size, const Gdiplus::Color& color, bool bold = false,
               Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear);
void Present(HWND hwnd, const Surface& s, int screenX, int screenY, BYTE opacity = 255);
void ReloadWallpaper();
