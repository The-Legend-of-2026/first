// image.h —— 极简图像容器（RGB8 紧密排列），零第三方依赖
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <algorithm>

// ---------------------------------------------------------------- 矩形
struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    Rect() = default;
    Rect(int X, int Y, int W, int H) : x(X), y(Y), w(W), h(H) {}
    bool empty()  const { return w <= 0 || h <= 0; }
    long long area() const { return (long long)w * h; }
    int right()   const { return x + w; }
    int bottom()  const { return y + h; }
    bool contains(int px, int py) const {
        return px >= x && py >= y && px < x + w && py < y + h;
    }
    Rect intersect(const Rect& o) const {
        int x0 = std::max(x, o.x), y0 = std::max(y, o.y);
        int x1 = std::min(right(), o.right()), y1 = std::min(bottom(), o.bottom());
        return Rect(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
    }
    Rect clampTo(int W, int H) const {
        int x0 = std::max(0, x), y0 = std::max(0, y);
        int x1 = std::min(right(), W), y1 = std::min(bottom(), H);
        return Rect(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
    }
    // 向内收缩 margin 像素
    Rect shrink(int m) const {
        return Rect(x + m, y + m, std::max(0, w - 2 * m), std::max(0, h - 2 * m));
    }
};

// ---------------------------------------------------------------- 图像
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;   // RGB 三通道，行优先

    Image() = default;
    Image(int W, int H) { resize(W, H); }

    void resize(int W, int H) {
        w = std::max(0, W); h = std::max(0, H);
        px.assign((size_t)w * h * 3, 0);
    }
    bool empty() const { return w <= 0 || h <= 0; }
    size_t pixels() const { return (size_t)w * h; }

    uint8_t*       at(int x, int y)       { return &px[((size_t)y * w + x) * 3]; }
    const uint8_t* at(int x, int y) const { return &px[((size_t)y * w + x) * 3]; }

    void setPixel(int x, int y, int r, int g, int b) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint8_t* p = at(x, y);
        p[0] = (uint8_t)std::clamp(r, 0, 255);
        p[1] = (uint8_t)std::clamp(g, 0, 255);
        p[2] = (uint8_t)std::clamp(b, 0, 255);
    }

    // alpha 混合写入，用于调试图叠加
    void blend(int x, int y, int r, int g, int b, double alpha) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint8_t* p = at(x, y);
        p[0] = (uint8_t)std::clamp((int)std::lround(p[0] * (1 - alpha) + r * alpha), 0, 255);
        p[1] = (uint8_t)std::clamp((int)std::lround(p[1] * (1 - alpha) + g * alpha), 0, 255);
        p[2] = (uint8_t)std::clamp((int)std::lround(p[2] * (1 - alpha) + b * alpha), 0, 255);
    }

    // 画空心矩形
    void drawRect(const Rect& rc, int r, int g, int b, int thickness = 2) {
        for (int t = 0; t < thickness; ++t) {
            int x0 = rc.x + t, y0 = rc.y + t, x1 = rc.right() - 1 - t, y1 = rc.bottom() - 1 - t;
            for (int x = x0; x <= x1; ++x) { setPixel(x, y0, r, g, b); setPixel(x, y1, r, g, b); }
            for (int y = y0; y <= y1; ++y) { setPixel(x0, y, r, g, b); setPixel(x1, y, r, g, b); }
        }
    }
    void fillRect(const Rect& rc, int r, int g, int b) {
        Rect c = rc.clampTo(w, h);
        for (int y = c.y; y < c.bottom(); ++y)
            for (int x = c.x; x < c.right(); ++x) setPixel(x, y, r, g, b);
    }

    static Image solid(int W, int H, int r, int g, int b) {
        Image im(W, H);
        for (size_t i = 0; i < im.px.size(); i += 3) {
            im.px[i] = (uint8_t)r; im.px[i + 1] = (uint8_t)g; im.px[i + 2] = (uint8_t)b;
        }
        return im;
    }
};

// 面积平均降采样，使最长边不超过 maxSide。
// 手机照片动辄 4000×3000，颜色识别用不上这么多像素，
// 缩到 1600 长边既快又几乎不掉精度（面积平均本身就是一次降噪）。
inline Image downscale(const Image& in, int maxSide) {
    int longSide = std::max(in.w, in.h);
    if (longSide <= maxSide || in.empty()) return in;
    double s = (double)maxSide / longSide;
    int W = std::max(1, (int)std::lround(in.w * s));
    int H = std::max(1, (int)std::lround(in.h * s));
    Image out(W, H);
    double sx = (double)in.w / W, sy = (double)in.h / H;
    for (int y = 0; y < H; ++y) {
        int y0 = (int)(y * sy), y1 = std::min(in.h, std::max(y0 + 1, (int)((y + 1) * sy)));
        for (int x = 0; x < W; ++x) {
            int x0 = (int)(x * sx), x1 = std::min(in.w, std::max(x0 + 1, (int)((x + 1) * sx)));
            long long r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx) {
                    const uint8_t* p = in.at(xx, yy);
                    r += p[0]; g += p[1]; b += p[2]; ++n;
                }
            if (n == 0) n = 1;
            out.setPixel(x, y, (int)(r / n), (int)(g / n), (int)(b / n));
        }
    }
    return out;
}
