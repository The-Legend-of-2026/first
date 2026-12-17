// body.cpp —— 肤色找脸 + 按人体比例推躯干。纯手写，零依赖。
#include "body.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace body {
namespace {

// ---------- 1. 肤色判据 ----------
// 用 YCbCr 的经典区间（对偏黄/偏白肤色都还算宽容），
// 再叠一条 RGB 约束把灰色、白色的中性区域排除掉 —— 灰色物体在 YCbCr 上
// 也可能落进区间，光靠 CbCr 会误检成片。
inline bool isSkin(int r, int g, int b) {
    double Y  =  0.299 * r + 0.587 * g + 0.114 * b;
    if (Y < 45 || Y > 250) return false;

    double Cb = -0.169 * r - 0.331 * g + 0.500 * b + 128.0;
    double Cr =  0.500 * r - 0.419 * g - 0.081 * b + 128.0;
    if (Cb < 76 || Cb > 131) return false;
    if (Cr < 132 || Cr > 177) return false;

    // 中性色排除：皮肤一定有色度，且红通道最高
    int mx = std::max({r, g, b}), mn = std::min({r, g, b});
    if (mx - mn < 12) return false;
    if (!(r > g && r >= b)) return false;
    return true;
}

struct Blob { int x0, y0, x1, y1, area; };

} // namespace

bool findTorso(const Image& img, Rect& out, std::string* why) {
    if (img.empty()) { if (why) *why = "图像为空"; return false; }

    // ---------- 0. 轻量白平衡 ----------
    // 肤色判据是设计在"大致中性光"下的。钨丝灯会把整幅图推黄，
    // 直接用会让 Cr 整体越界、检出率骤降。这里按各通道 99.5 分位做一次
    // 最大值归一化（和主流程用的白块法同一个思路），把光源色先压平。
    double pr = 1, pg = 1, pb = 1;
    {
        const int step = 4;
        std::vector<uint8_t> vr, vg, vb;
        vr.reserve((size_t)(img.w / step + 1) * (size_t)(img.h / step + 1));
        vg.reserve(vr.capacity()); vb.reserve(vr.capacity());
        for (int y = 0; y < img.h; y += step)
            for (int x = 0; x < img.w; x += step) {
                const uint8_t* p = img.at(x, y);
                vr.push_back(p[0]); vg.push_back(p[1]); vb.push_back(p[2]);
            }
        if (vr.size() >= 64) {
            auto pct = [](std::vector<uint8_t>& v, double q) {
                size_t k = (size_t)(q * (v.size() - 1));
                std::nth_element(v.begin(), v.begin() + k, v.end());
                return (double)v[k];
            };
            pr = std::min(255.0, std::max(1.0, pct(vr, 0.995)));
            pg = std::min(255.0, std::max(1.0, pct(vg, 0.995)));
            pb = std::min(255.0, std::max(1.0, pct(vb, 0.995)));
        }
    }
    auto norm = [&](int v, double s) { return (int)std::lround(std::min(255.0, v * 255.0 / s)); };

    // ---------- 1. 降采样建肤色掩膜 ----------
    // 在 1/4 分辨率上做连通域，速度足够，定位精度也够（框是粗的）
    const int S = 4;
    const int W = std::max(1, img.w / S), H = std::max(1, img.h / S);
    std::vector<uint8_t> mask((size_t)W * H, 0);
    int skinCount = 0;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const uint8_t* p = img.at(x * S + S / 2, y * S + S / 2);
            if (isSkin(norm(p[0], pr), norm(p[1], pg), norm(p[2], pb))) {
                mask[(size_t)y * W + x] = 1;
                ++skinCount;
            }
        }
    }
    if (skinCount < (int)(W * H * 0.002)) {
        if (why) *why = "画面里没有足够的肤色像素（没拍到人，或光线太暗）";
        return false;
    }

    // ---------- 2. 连通域找最大的一块（当作脸）----------
    std::vector<int> label((size_t)W * H, -1);
    std::vector<Blob> blobs;
    std::vector<int> stack;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            size_t idx = (size_t)y * W + x;
            if (!mask[idx] || label[idx] >= 0) continue;
            int id = (int)blobs.size();
            blobs.push_back({x, y, x, y, 0});
            stack.clear();
            stack.push_back((int)idx);
            label[idx] = id;
            while (!stack.empty()) {
                int cur = stack.back(); stack.pop_back();
                int cx = cur % W, cy = cur / W;
                Blob& bb = blobs.back();
                bb.x0 = std::min(bb.x0, cx); bb.x1 = std::max(bb.x1, cx);
                bb.y0 = std::min(bb.y0, cy); bb.y1 = std::max(bb.y1, cy);
                ++bb.area;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                        size_t ni = (size_t)ny * W + nx;
                        if (!mask[ni] || label[ni] >= 0) continue;
                        label[ni] = id;
                        stack.push_back((int)ni);
                    }
                }
            }
        }
    }

    // 选面积最大、位于画面上部、长宽比接近人脸的那一块
    int best = -1; double bestScore = 0;
    for (int i = 0; i < (int)blobs.size(); ++i) {
        const Blob& b = blobs[i];
        int bw = b.x1 - b.x0 + 1, bh = b.y1 - b.y0 + 1;
        if (b.area < (int)(W * H * 0.002)) continue;
        if (b.area < 40) continue;
        double aspect = (double)bw / bh;
        // 放宽到 0.45：坐姿自拍时人脸连着脖子，整体是"高比宽大"的，
        // 卡 0.6 会把真脸直接筛掉。
        if (aspect < 0.45 || aspect > 1.9) continue;
        double cy = (b.y0 + b.y1) * 0.5;
        if (cy > H * 0.85) continue;                 // 人坐得低时脸会在画面下部
        double fill = (double)b.area / (bw * bh);     // 实心度，过滤细长的干扰
        if (fill < 0.35) continue;

        // 下面两条是专门用来排除"橘色/肤色系衣物"的 ——
        // 橘橙、驼色、木色墙面在 YCbCr 上和皮肤几乎不可分，纯靠颜色判不出来。
        // 但它们的**空间形态**和脸不一样：脸是小块、悬在画面上部、不碰画面底边；
        // 衣服则往往又大又贴着画面下沿。
        double areaRatio = (double)b.area / ((double)W * H);
        if (areaRatio > 0.22) continue;              // 脸不会占掉五分之一的画面
        // 下限同样重要：纸箱、木质柜面这些"牛皮纸色"的东西会被判成肤色，
        // 但它们碎成小块，面积远小于一张正对镜头的脸。
        if (areaRatio < 0.012) continue;
        if (b.y1 >= H - 2) continue;                 // 脸不会碰到画面底边
        double score = b.area * fill;
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) {
        if (why) *why = "找不到形状像人脸的肤色区域";
        return false;
    }

    // 这块肤色连通域往往把**脸、脖子、手**连成一片（手托腮时尤其明显）。
    // 直接用它的大小算脸会严重偏大偏下，框就跑到胸口以下去了。
    // 办法：只看连通域的**上半部分**逐行量宽度 —— 那一截一定是脸，不含脖子和手。
    const Blob& f = blobs[best];
    const int id = best;
    int bw = f.x1 - f.x0 + 1, bh = f.y1 - f.y0 + 1;
    std::vector<int> rowW;
    std::vector<double> rowC;
    int rowLimit = f.y0 + std::max(1, (int)(bh * 0.45));
    for (int y = f.y0; y <= rowLimit; ++y) {
        int mn = W, mx = -1;
        for (int x = f.x0; x <= f.x1; ++x)
            if (label[(size_t)y * W + x] == id) { mn = std::min(mn, x); mx = std::max(mx, x); }
        if (mx >= mn) { rowW.push_back(mx - mn + 1); rowC.push_back((mn + mx) * 0.5); }
    }
    double faceW, faceCx;
    if (rowW.size() >= 3) {
        std::sort(rowW.begin(), rowW.end());
        std::sort(rowC.begin(), rowC.end());
        faceW  = rowW[rowW.size() / 2] * (double)S;      // 中位数，抗噪
        faceCx = rowC[rowC.size() / 2] * S;
    } else {
        faceW  = bw * (double)S;
        faceCx = (f.x0 + f.x1) * 0.5 * S;
    }
    double faceTop = f.y0 * (double)S;
    double faceH   = faceW * 1.15;      // 正脸的高宽比大致如此
    double chin    = faceTop + faceH;

    // ---------- 3. 由脸推躯干 ----------
    // 肩宽约为脸宽的 1.9 倍；衣服从下巴开始，往下取 2.2 个脸高（约到胸腹）。
    double top    = chin + faceH * 0.05;
    double width  = faceW * 1.9;
    double height = faceH * 2.2;
    if (top >= img.h - 4) {
        if (why) *why = "脸已经到了画面底部，取不到躯干";
        return false;
    }
    width  = std::min(width,  (double)img.w);
    height = std::min(height, img.h - top);
    if (height < img.h * 0.06) {
        if (why) *why = "躯干区域太小，可能是半身/特写";
        return false;
    }

    int x = (int)std::lround(faceCx - width * 0.5);
    int y = (int)std::lround(top);
    int w = (int)std::lround(width);
    int h = (int)std::lround(height);
    x = std::clamp(x, 0, std::max(0, img.w - 8));
    y = std::clamp(y, 0, std::max(0, img.h - 8));
    w = std::min(w, img.w - x);
    h = std::min(h, img.h - y);
    if (w < 24 || h < 24) {
        if (why) *why = "算出来的躯干区域太小";
        return false;
    }

    out = Rect(x, y, w, h);
    return true;
}

} // namespace body
