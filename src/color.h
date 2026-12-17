// color.h —— 色彩空间与色差。全部按 CIE 标准实现，不引入第三方库。
//
// 设计要点（为什么不用 RGB 直接比大小）：
//   sRGB 数值 = 场景辐亮度 × 光源光谱 × 传感器响应，三者耦合在一起。
//   日光下白衬衫 ≈ (245,248,255)，路灯下同一件 ≈ (255,200,120)。
//   任何固定的 RGB 阈值都无法同时覆盖这两种情况。
//   所以流程是：线性化 → 白平衡归一化 → CIELAB → CIEDE2000 比较。
#pragma once
#include <cmath>
#include <algorithm>

struct RGBd { double r = 0, g = 0, b = 0; };            // 线性光强度，0..1+
struct Lab  { double L = 0, a = 0, b = 0; };
struct LCh  { double L = 0, C = 0, h = 0; };            // h 单位：度
struct Labf { float  L = 0, a = 0, b = 0; };            // 紧凑版，用于大数组

// 自己定义 π：MSVC/MinGW 在严格 -std=c++17 下不保证 M_PI 可见
constexpr double kPi = 3.14159265358979323846;

namespace color {

// -------------------------------------------------- sRGB 传递函数（IEC 61966-2-1）
inline double srgbToLinear(double c) {
    return (c <= 0.04045) ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
inline double linearToSrgb(double c) {
    c = std::clamp(c, 0.0, 1.0);
    return (c <= 0.0031308) ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

// 8bit sRGB → 线性，查表加速（92 万像素逐点 pow 太慢）
struct SrgbLut {
    double v[256];
    SrgbLut() { for (int i = 0; i < 256; ++i) v[i] = srgbToLinear(i / 255.0); }
};
inline const SrgbLut& lut() { static SrgbLut L; return L; }

// -------------------------------------------------- 线性 RGB → CIELAB (D65)
// sRGB 原色 + D65 白点矩阵（IEC 61966-2-1 附录）
constexpr double Xn = 0.95047, Yn = 1.00000, Zn = 1.08883;

inline double labF(double t) {
    constexpr double e = 216.0 / 24389.0;   // (6/29)^3
    constexpr double k = 24389.0 / 27.0;    // (29/3)^3
    return (t > e) ? std::cbrt(t) : (k * t + 16.0) / 116.0;
}

inline Lab linearRgbToLab(const RGBd& c) {
    double R = c.r, G = c.g, B = c.b;
    double X = 0.4124564 * R + 0.3575761 * G + 0.1804375 * B;
    double Y = 0.2126729 * R + 0.7151522 * G + 0.0721750 * B;
    double Z = 0.0193339 * R + 0.1191920 * G + 0.9503041 * B;
    double fx = labF(X / Xn), fy = labF(Y / Yn), fz = labF(Z / Zn);
    Lab out;
    out.L = 116.0 * fy - 16.0;
    out.a = 500.0 * (fx - fy);
    out.b = 200.0 * (fy - fz);
    return out;
}

inline Lab srgb8ToLab(int R, int G, int B) {
    const SrgbLut& L = lut();
    return linearRgbToLab({L.v[R], L.v[G], L.v[B]});
}

// -------------------------------------------------- Lab ↔ LCh
inline LCh labToLCh(const Lab& l) {
    LCh o;
    o.L = l.L;
    o.C = std::sqrt(l.a * l.a + l.b * l.b);
    o.h = std::atan2(l.b, l.a) * 180.0 / kPi;
    if (o.h < 0) o.h += 360.0;
    return o;
}
inline Lab lchToLab(const LCh& c) {
    double rad = c.h * kPi / 180.0;
    return {c.L, c.C * std::cos(rad), c.C * std::sin(rad)};
}

// -------------------------------------------------- Lab → sRGB8（用于画调试图、颜色名反查）
inline void labToSrgb8(const Lab& lab, int& R, int& G, int& B) {
    double fy = (lab.L + 16.0) / 116.0;
    double fx = fy + lab.a / 500.0;
    double fz = fy - lab.b / 200.0;
    constexpr double e = 216.0 / 24389.0;
    constexpr double k = 24389.0 / 27.0;
    auto inv = [&](double f) {
        double f3 = f * f * f;
        return (f3 > e) ? f3 : (116.0 * f - 16.0) / k;
    };
    double X = inv(fx) * Xn, Y = inv(fy) * Yn, Z = inv(fz) * Zn;
    // XYZ → 线性 sRGB
    double r =  3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z;
    double g = -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z;
    double b =  0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z;
    R = (int)std::lround(linearToSrgb(r) * 255.0);
    G = (int)std::lround(linearToSrgb(g) * 255.0);
    B = (int)std::lround(linearToSrgb(b) * 255.0);
}

// -------------------------------------------------- 色差
// CIE76：欧氏距离。快，但蓝色区域严重高估色差。
inline double deltaE76(const Lab& x, const Lab& y) {
    double dL = x.L - y.L, da = x.a - y.a, db = x.b - y.b;
    return std::sqrt(dL * dL + da * da + db * db);
}

// [审查点 R1] CIEDE2000 公式：加权函数 SL/SC/SH 与蓝色区旋转项 RT 极易抄错，
// 必须用 Sharma 2005 的标准算例（34 组配对）核对，见 docs/05-AI生成代码审查点.md。
// CIEDE2000（Sharma 2005 实现口径）。这是本项目"准"的关键之一：
// 它带明度/彩度/色相的加权函数和蓝色区的旋转修正项 RT，
// 对"深棕 vs 橙""藏青 vs 蓝"这类衣物常见近邻色的区分明显好于 CIE76。
//
// kL 是明度权重。标准值 1.0；本项目在"有彩色"分支用 2.0，理由见 analyze.cpp：
// 绝对明度随曝光整体漂移，而色相与彩度经白平衡后可跨场景对齐。
inline double deltaE2000(const Lab& l1, const Lab& l2, double kL = 1.0) {
    constexpr double kC = 1.0, kH = 1.0;
    double C1 = std::hypot(l1.a, l1.b);
    double C2 = std::hypot(l2.a, l2.b);
    double Cbar = (C1 + C2) * 0.5;

    double Cbar7 = std::pow(Cbar, 7.0);
    double G = 0.5 * (1.0 - std::sqrt(Cbar7 / (Cbar7 + std::pow(25.0, 7.0))));

    double a1p = (1.0 + G) * l1.a, a2p = (1.0 + G) * l2.a;
    double C1p = std::hypot(a1p, l1.b), C2p = std::hypot(a2p, l2.b);

    auto hueDeg = [](double b, double a) {
        if (a == 0.0 && b == 0.0) return 0.0;
        double h = std::atan2(b, a) * 180.0 / kPi;
        return h < 0 ? h + 360.0 : h;
    };
    double h1p = hueDeg(l1.b, a1p), h2p = hueDeg(l2.b, a2p);

    double dLp = l2.L - l1.L;
    double dCp = C2p - C1p;

    double dhp = 0.0;
    if (C1p * C2p != 0.0) {
        dhp = h2p - h1p;
        if (dhp > 180.0)       dhp -= 360.0;
        else if (dhp < -180.0) dhp += 360.0;
    }
    double dHp = 2.0 * std::sqrt(C1p * C2p) * std::sin(dhp * kPi / 360.0);

    double Lbar = (l1.L + l2.L) * 0.5;
    double Cbarp = (C1p + C2p) * 0.5;

    double hbarp;
    if (C1p * C2p == 0.0) {
        hbarp = h1p + h2p;
    } else if (std::fabs(h1p - h2p) <= 180.0) {
        hbarp = (h1p + h2p) * 0.5;
    } else if (h1p + h2p < 360.0) {
        hbarp = (h1p + h2p + 360.0) * 0.5;
    } else {
        hbarp = (h1p + h2p - 360.0) * 0.5;
    }

    double T = 1.0
             - 0.17 * std::cos((hbarp - 30.0) * kPi / 180.0)
             + 0.24 * std::cos((2.0 * hbarp) * kPi / 180.0)
             + 0.32 * std::cos((3.0 * hbarp + 6.0) * kPi / 180.0)
             - 0.20 * std::cos((4.0 * hbarp - 63.0) * kPi / 180.0);

    double dTheta = 30.0 * std::exp(-std::pow((hbarp - 275.0) / 25.0, 2.0));
    double Cbarp7 = std::pow(Cbarp, 7.0);
    double RC = 2.0 * std::sqrt(Cbarp7 / (Cbarp7 + std::pow(25.0, 7.0)));
    double RT = -std::sin(2.0 * dTheta * kPi / 180.0) * RC;

    double SL = 1.0 + (0.015 * (Lbar - 50.0) * (Lbar - 50.0)) /
                        std::sqrt(20.0 + (Lbar - 50.0) * (Lbar - 50.0));
    double SC = 1.0 + 0.045 * Cbarp;
    double SH = 1.0 + 0.015 * Cbarp * T;

    double tL = dLp / (kL * SL);
    double tC = dCp / (kC * SC);
    double tH = dHp / (kH * SH);
    return std::sqrt(tL * tL + tC * tC + tH * tH + RT * tC * tH);
}

// -------------------------------------------------- 十六进制解析 "#RRGGBB" / "RRGGBB"
inline bool parseHex(const char* s, int& r, int& g, int& b) {
    if (!s) return false;
    while (*s == ' ' || *s == '\t') ++s;
    if (*s == '#') ++s;
    unsigned v = 0; int n = 0;
    for (; n < 6 && s[n]; ++n) {
        char c = s[n]; unsigned d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        v = v * 16 + d;
    }
    if (n != 6) return false;
    r = (v >> 16) & 0xFF; g = (v >> 8) & 0xFF; b = v & 0xFF;
    return true;
}

// 亮度（Rec.709 线性）
inline double luminance(const RGBd& c) {
    return 0.2126729 * c.r + 0.7151522 * c.g + 0.0721750 * c.b;
}

} // namespace color
