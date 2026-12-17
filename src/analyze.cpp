// analyze.cpp —— 识别主流程实现
#include "analyze.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

// ================================================================ 场景预设
ScenePreset scenePreset(const std::string& key) {
    if (key == "outdoor")
        return {"outdoor", "白天室外", "maxrgb", 0.35, {}};
    if (key == "night")
        // 钠灯/低压路灯在 589nm 附近能量集中，蓝绿波段几乎缺失，
        // 这几种颜色在物理上就无法可靠还原，直接标出来比硬猜诚实。
        return {"night", "夜晚路灯", "maxrgb", 0.45, {"蓝", "青", "绿", "紫", "粉"}};
    return {"indoor", "白天室内", "maxrgb", 0.30, {}};
}

std::string sceneKeys() { return "outdoor | indoor | night"; }

// ================================================================ 小工具
static double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    size_t k = (size_t)std::llround(p / 100.0 * (double)(v.size() - 1));
    k = std::min(k, v.size() - 1);
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

static double median(std::vector<double> v) { return percentile(std::move(v), 50.0); }

static Rect defaultRoi(int W, int H) {
    int w = (int)(W * 0.50), h = (int)(H * 0.60);
    return Rect((W - w) / 2, (H - h) / 2, w, h);
}

// 白平衡 + 转 Lab。高光保护式缩放：任一通道超 1 时三通道同比例缩小，
// 保持色度不变、只压亮度——直接逐通道 clamp 会把彩色高光拉白，产生假的"低彩度"。
static inline Lab wbLab(uint8_t R, uint8_t G, uint8_t B, const RGBd& g) {
    const auto& L = color::lut();
    double r = L.v[R] * g.r, gg = L.v[G] * g.g, b = L.v[B] * g.b;
    double mx = std::max({r, gg, b});
    if (mx > 1.0) { r /= mx; gg /= mx; b /= mx; }
    return color::linearRgbToLab({r, gg, b});
}

// 由光源色算 von Kries 对角增益。
// 归一化到"保持亮度不变"：光源色本身被映射为 (Y,Y,Y)，
// 这样 L* 的绝对含义（相对同一光源）不漂移，黑白灰阈值才站得住。
//
// 另外给光源色加一条物理约束：真实光源（1800K 路灯 ~ 15000K 蓝天）的
// 通道极值比不会太离谱，实测最多 5~6 倍。如果估出来的光源比这还极端，
// 那不是光源偏色，而是"画面被某一种颜色占满了"——白块法/灰世界法都会
// 直接把这块布当成光源，增益把它中性化成白。压缩回合理范围，
// 至少能保住衣服本来的颜色。
static constexpr double kMaxIllumRatio = 6.0;

// [审查点 R2] von Kries 对角增益 + 极端光源压缩。
// 要确认：增益归一化后仍保持亮度（不改变 L* 的绝对含义）；
// max/min 限制为 6.0 的依据是真实光源范围，改了会影响路灯场景。
static RGBd gainsFrom(const RGBd& eIn, bool* compressed = nullptr) {
    const double eps = 1e-9;
    if (compressed) *compressed = false;

    RGBd e = eIn;
    double m = (e.r + e.g + e.b) / 3.0;
    if (m < eps) return {1, 1, 1};

    double mx = std::max({e.r, e.g, e.b});
    double mn = std::min({e.r, e.g, e.b});
    if (mn > eps && mx / mn > kMaxIllumRatio) {
        double k = (kMaxIllumRatio - 1.0) / (mx / mn - 1.0);
        e.r = m + (e.r - m) * k;
        e.g = m + (e.g - m) * k;
        e.b = m + (e.b - m) * k;
        if (compressed) *compressed = true;
    }

    double Y = color::luminance(e);
    double s = (Y > eps) ? Y / m : 1.0;
    RGBd g;
    g.r = (e.r > eps) ? m / e.r * s : 1.0;
    g.g = (e.g > eps) ? m / e.g * s : 1.0;
    g.b = (e.b > eps) ? m / e.b * s : 1.0;
    return g;
}

// ================================================================ 主流程
AResult analyze(const Image& img, const AnalyzeOptions& opt, const Palette& pal) {
    AResult r;
    if (img.empty())          { r.reason = "输入图像为空"; return r; }
    if (pal.entries.empty())  { r.reason = "颜色字典为空"; return r; }

    ScenePreset sp = scenePreset(opt.scene);
    const int W = img.w, H = img.h;

    // ---------------- 1. 分析区域
    Rect roi = opt.roi.clampTo(W, H);
    if (roi.empty()) roi = defaultRoi(W, H);
    r.roiUsed = roi;

    // ---------------- 2. 光源估计
    // [审查点 R3] 光源估计只在 ROI 之外的边框采样。
    // 关键设计：灰世界法的采样区必须排除 ROI。
    // 否则一件占满画面的红衣服会把"平均色"拉成红色，增益算出反向补偿，红衣服被判成青。
    Rect roiGuard = roi.shrink(-std::max(2, std::min(W, H) / 100));  // 外扩一点，防止边缘混色
    std::vector<RGBd> ringPix;      // 边框环上的线性 RGB
    std::vector<std::array<uint8_t, 3>> ringRaw;
    ringPix.reserve(60000);
    ringRaw.reserve(60000);

    int ringBand = std::max(6, std::min(W, H) / 12);
    for (int y = 0; y < H; ++y) {
        bool yInBand = (y < ringBand) || (y >= H - ringBand);
        for (int x = 0; x < W; ++x) {
            bool inBand = yInBand || (x < ringBand) || (x >= W - ringBand);
            if (!inBand) { x += std::max(0, ringBand - 1); continue; }  // 跳过中段加速
            if (roiGuard.contains(x, y)) continue;
            const uint8_t* p = img.at(x, y);
            if (std::max({p[0], p[1], p[2]}) >= 250) continue;   // 剔除镜面高光
            if (std::max({p[0], p[1], p[2]}) <= 8)   continue;   // 剔除死黑噪声
            const auto& L = color::lut();
            ringPix.push_back({L.v[p[0]], L.v[p[1]], L.v[p[2]]});
            ringRaw.push_back({p[0], p[1], p[2]});
        }
    }
    // 边框可用像素太少（ROI 几乎占满画面）时，退化为全图
    if (ringPix.size() < 200) {
        ringPix.clear(); ringRaw.clear();
        for (int y = 0; y < H; y += 2)
            for (int x = 0; x < W; x += 2) {
                const uint8_t* p = img.at(x, y);
                if (std::max({p[0], p[1], p[2]}) >= 250 || std::max({p[0], p[1], p[2]}) <= 8) continue;
                const auto& L = color::lut();
                ringPix.push_back({L.v[p[0]], L.v[p[1]], L.v[p[2]]});
                ringRaw.push_back({p[0], p[1], p[2]});
            }
    }

    RGBd illum{1, 1, 1};
    std::string wbMode = opt.wb;
    bool wbOk = true;

    if (wbMode == "none") {
        illum = {1, 1, 1};
        r.wbDesc = "不校正（使用相机自动白平衡）";
    } else if (wbMode == "card") {
        Rect c = opt.card.clampTo(W, H);
        if (c.empty()) { wbMode = "gray"; }
        else {
            RGBd acc{0, 0, 0}; long long n = 0;
            const auto& L = color::lut();
            for (int y = c.y; y < c.bottom(); ++y)
                for (int x = c.x; x < c.right(); ++x) {
                    const uint8_t* p = img.at(x, y);
                    acc.r += L.v[p[0]]; acc.g += L.v[p[1]]; acc.b += L.v[p[2]]; ++n;
                }
            if (n > 0) {
                illum = {acc.r / n, acc.g / n, acc.b / n};
                r.wbDesc = "灰卡/白卡实测";
            } else { wbMode = "gray"; }
        }
    }
    if (wbMode == "gray" || wbMode == "maxrgb") {
        if (ringPix.empty()) {
            illum = {1, 1, 1}; wbOk = false;
            r.wbDesc = "边框无可用像素，退回不校正";
        } else if (wbMode == "gray") {
            RGBd acc{0, 0, 0};
            for (auto& c : ringPix) { acc.r += c.r; acc.g += c.g; acc.b += c.b; }
            double n = (double)ringPix.size();
            illum = {acc.r / n, acc.g / n, acc.b / n};
            char buf[96];
            snprintf(buf, sizeof(buf), "灰世界法（边框 %zu 像素）", ringPix.size());
            r.wbDesc = buf;
        } else {
            // 白块法：取各通道 99.5 分位作为"最亮表面"，对高光污染的抵抗力弱于灰世界，
            // 但在大面积纯色背景下更稳。
            std::vector<double> cr, cg, cb;
            cr.reserve(ringRaw.size()); cg.reserve(ringRaw.size()); cb.reserve(ringRaw.size());
            for (auto& p : ringRaw) {
                const auto& L = color::lut();
                cr.push_back(L.v[p[0]]); cg.push_back(L.v[p[1]]); cb.push_back(L.v[p[2]]);
            }
            illum = {percentile(cr, 99.5), percentile(cg, 99.5), percentile(cb, 99.5)};
            r.wbDesc = "白块法（99.5 分位）";
        }
        if (illum.r + illum.g + illum.b < 1e-6) {
            illum = {1, 1, 1}; wbOk = false;
            r.wbDesc += "，光源估计退化";
        }
    }
    r.illuminant = illum;
    bool illumCompressed = false;
    r.gains = gainsFrom(illum, &illumCompressed);
    if (illumCompressed) r.wbDesc += "，光源估计过于极端已压缩";

    // ---------------- 3. 全图 Lab（白平衡后）
    std::vector<Labf> lab((size_t)W * H);
    for (int y = 0; y < H; ++y) {
        const uint8_t* row = img.at(0, y);
        Labf* out = &lab[(size_t)y * W];
        for (int x = 0; x < W; ++x) {
            Lab c = wbLab(row[x * 3], row[x * 3 + 1], row[x * 3 + 2], r.gains);
            out[x] = {(float)c.L, (float)c.a, (float)c.b};
        }
    }

    // ---------------- 4. 场景白参考
    // Lref = 帧内 98 分位 L*。它回答的是"这个场景里最亮的**表面**有多亮"，
    // 用来把绝对明度换成相对明度。没有它，暗光下白衬衫的 L*=70 会被判成灰。
    //
    // 关键：过曝的像素必须剔除。室内吸顶灯、窗户、镜面高光在照片里就是 255，
    // 它们不是"白色表面"，而是**光源**。拿光源当白参考会把整个场景的明度基准抬高，
    // 结果是：一张白卫衣占主体的自拍里，白卫衣的 L*=85 被算成 85% 的相对明度，
    // 老老实实判成"灰"。剔除光源后基准落在真正的白色表面上，白衣服才判得对。
    std::vector<double> allL, surfL;
    allL.reserve((size_t)W * H);
    surfL.reserve((size_t)W * H);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const Labf& c = lab[(size_t)y * W + x];
            allL.push_back(c.L);
            const uint8_t* px = img.at(x, y);
            if (std::max({px[0], px[1], px[2]}) < 250) surfL.push_back(c.L);
        }
    }
    // 过曝区域占比过高（比如整幅都是亮天空）时退回全样本，避免样本太少导致参考失真
    r.Lref = (surfL.size() * 5 > allL.size()) ? percentile(surfL, 98.0)
                                              : percentile(allL, 98.0);

    // ---------------- 5. 背景色（自动掩膜用）
    Lab bg{0, 0, 0}; bool hasBg = false;
    if (opt.autoMask && !ringPix.empty()) {
        std::vector<double> bl, ba, bb;
        bl.reserve(ringRaw.size()); ba.reserve(ringRaw.size()); bb.reserve(ringRaw.size());
        for (int y = 0; y < H; ++y) {
            bool yInBand = (y < ringBand) || (y >= H - ringBand);
            for (int x = 0; x < W; ++x) {
                bool inBand = yInBand || (x < ringBand) || (x >= W - ringBand);
                if (!inBand) continue;
                if (roiGuard.contains(x, y)) continue;
                const Labf& c = lab[(size_t)y * W + x];
                bl.push_back(c.L); ba.push_back(c.a); bb.push_back(c.b);
            }
        }
        if (bl.size() > 200) {
            bg = {median(bl), median(ba), median(bb)};
            hasBg = true;
        }
    }

    // ---------------- 6. 采集 ROI 内像素
    r.rejectMask.assign((size_t)W * H, 0);

    std::vector<Lab> pool;
    std::vector<float> poolW;      // 与 pool 平行的权重：越靠近 ROI 中心越大
    pool.reserve((size_t)roi.area());
    poolW.reserve((size_t)roi.area());
    int clipped = 0, tooDark = 0, bgRejected = 0;

    // 中心加权：待测衣物一般被框在画面中间，而纯色背景往往比带褶皱的衣物
    // 更容易在直方图上形成尖峰。不加权的话，主色簇会跑到背景上去。
    const double cx = roi.x + roi.w * 0.5, cy = roi.y + roi.h * 0.5;
    const double rx = std::max(1.0, roi.w * 0.5), ry = std::max(1.0, roi.h * 0.5);
    auto centerWeight = [&](int x, int y) {
        double dx = (x - cx) / rx, dy = (y - cy) / ry;
        double d2 = dx * dx + dy * dy;
        return (float)std::exp(-0.5 * d2 / 0.55);    // 边缘约为中心权重的 0.40
    };

    for (int y = roi.y; y < roi.bottom(); ++y) {
        for (int x = roi.x; x < roi.right(); ++x) {
            const uint8_t* p = img.at(x, y);
            int mx = std::max({p[0], p[1], p[2]});
            if (mx >= 250) { ++clipped; r.rejectMask[(size_t)y * W + x] = 1; continue; }
            if (mx <= 6)   { ++tooDark; r.rejectMask[(size_t)y * W + x] = 1; continue; }
            const Labf& c = lab[(size_t)y * W + x];
            Lab v{c.L, c.a, c.b};
            if (hasBg) {
                if (color::deltaE76(v, bg) < 8.0) { ++bgRejected; r.rejectMask[(size_t)y * W + x] = 1; continue; }
            }
            pool.push_back(v);
            poolW.push_back(centerWeight(x, y));
        }
    }

    // 自动掩膜把衣服也当背景剔掉了 → 放弃掩膜重来，宁可混一点背景也不能没有样本
    // 注意要覆盖 pool 为空的情况：整幅画面只有一种颜色时，背景色和衣服色相同，
    // 掩膜会把所有像素都剔掉，这时候 !pool.empty() 为假，兜底会被漏掉。
    // 阈值 0.30 而不是 0.15：如果掩膜把框里七成以上的像素都判成背景，
    // 那更可能是掩膜错了（衣服颜色和场景深色接近），而不是衣服只占三成。
    if (hasBg && (pool.empty() || (double)pool.size() < 0.30 * (double)roi.area())) {
        pool.clear(); poolW.clear(); bgRejected = 0;
        std::fill(r.rejectMask.begin(), r.rejectMask.end(), 0);
        for (int y = roi.y; y < roi.bottom(); ++y)
            for (int x = roi.x; x < roi.right(); ++x) {
                const uint8_t* p = img.at(x, y);
                int mx = std::max({p[0], p[1], p[2]});
                if (mx >= 250) { r.rejectMask[(size_t)y * W + x] = 1; continue; }
                if (mx <= 6)   { r.rejectMask[(size_t)y * W + x] = 1; continue; }
                const Labf& c = lab[(size_t)y * W + x];
                pool.push_back({c.L, c.a, c.b});
                poolW.push_back(centerWeight(x, y));
            }
        r.reason = "自动背景剔除会误删衣物，已回退为直接取样";
    }

    r.totalPx = (int)roi.area();
    r.specRatio = r.totalPx ? (double)clipped / r.totalPx : 0;
    r.darkRatio = r.totalPx ? (double)tooDark / r.totalPx : 0;
    (void)bgRejected;

    if (pool.size() < 30) {
        r.reason = "有效像素过少（高光/阴影/背景占满 ROI）";
        r.keptPx = (int)pool.size();
        return r;
    }

    // ---------------- 7. 主色簇估计
    // 目标：从 ROI 里挑出"这块布的本色"，把镜面高光、褶皱阴影、背景、图案边缘排除。
    //
    // 为什么不能直接用中值：
    //   ROI 里一旦出现明暗两簇（一半在阴影里、背景比衣服亮），分布是双峰的，
    //   中值恰好落在两峰之间的谷底，取出来的是"谁都不是"的颜色。
    //   实测中这就是白衬衫被判成灰的直接原因。
    //
    // 所以改成三步：粗直方图找峰值簇 → 均值漂移收敛到该簇中心 → σ-裁剪去掉边缘。
    auto medLab = [](const std::vector<Lab>& v) {
        std::vector<double> L, A, B;
        L.reserve(v.size()); A.reserve(v.size()); B.reserve(v.size());
        for (auto& c : v) { L.push_back(c.L); A.push_back(c.a); B.push_back(c.b); }
        return Lab{median(L), median(A), median(B)};
    };

    // (1) 粗直方图取若干候选种子：L 0..100 每 8 一格；a,b -128..128 每 8 一格
    std::vector<Lab> seeds;
    {
        constexpr int NL = 13, NA = 32, NB = 32, BS = 8;
        std::vector<float> hist(NL * NA * NB, 0.0f);
        auto binOf = [&](const Lab& c) {
            int il = std::clamp((int)(c.L / BS), 0, NL - 1);
            int ia = std::clamp(((int)c.a + 128) / BS, 0, NA - 1);
            int ib = std::clamp(((int)c.b + 128) / BS, 0, NB - 1);
            return (il * NA + ia) * NB + ib;
        };
        for (size_t i = 0; i < pool.size(); ++i) hist[binOf(pool[i])] += poolW[i];

        std::vector<std::pair<float, int>> top;
        top.reserve(hist.size());
        for (int i = 0; i < (int)hist.size(); ++i)
            if (hist[i] > 0) top.push_back({hist[i], i});
        size_t keep = std::min<size_t>(64, top.size());
        std::partial_sort(top.begin(), top.begin() + keep, top.end(),
                          [](const std::pair<float, int>& x, const std::pair<float, int>& y) {
                              return x.first > y.first;
                          });

        // 非极大值抑制：相邻的格其实是同一个色簇，只留一个
        for (size_t k = 0; k < keep && seeds.size() < 4; ++k) {
            int id = top[k].second;
            int il = id / (NA * NB), ia = (id / NB) % NA, ib = id % NB;
            Lab cand{(il + 0.5) * BS, (ia + 0.5) * BS - 128, (ib + 0.5) * BS - 128};
            bool dup = false;
            for (auto& s : seeds) if (color::deltaE76(cand, s) < 14.0) { dup = true; break; }
            if (!dup) seeds.push_back(cand);
        }
    }
    if (seeds.empty()) seeds.push_back(medLab(pool));

    // [审查点 R4] 主色簇估计：多起点 + 加权均值漂移 + 按簇内质量选簇。
    // 这是全流程最容易出隐蔽错误的地方（选错簇不会报错，只会给错颜色）。
    // (2) 每个种子各做一次加权均值漂移（像素多时抽样，只为找簇心，不影响最终统计）
    const size_t step = pool.size() > 200000 ? 3 : 1;
    Lab mode = seeds[0];
    double bestMass = -1.0;
    std::vector<std::pair<Lab, double>> modes;   // 收敛后的簇心 + 该簇的加权质量
    for (auto& sd : seeds) {
        Lab c = sd;
        for (int iter = 0; iter < 8; ++iter) {
            constexpr double R = 11.0;
            double sL = 0, sa = 0, sb = 0, sw = 0;
            for (size_t i = 0; i < pool.size(); i += step) {
                if (color::deltaE76(pool[i], c) > R) continue;
                double w = poolW[i];
                sL += pool[i].L * w; sa += pool[i].a * w; sb += pool[i].b * w; sw += w;
            }
            if (sw < 1e-6) break;
            Lab next{sL / sw, sa / sw, sb / sw};
            double moved = color::deltaE76(next, c);
            c = next;
            if (moved < 0.25) break;
        }
        // 该簇心在半径 14 内的加权质量
        double mass = 0;
        for (size_t i = 0; i < pool.size(); i += step)
            if (color::deltaE76(pool[i], c) <= 14.0) mass += poolW[i];
        if (mass > bestMass) { bestMass = mass; mode = c; }
        modes.push_back({c, mass});
    }

    // 统计"取样区里到底有几种明显不同的颜色"。
    // 人像自拍最常见的翻车就是：默认中央框同时框住了脸、天花板和衣服，
    // 各自的量都不小，混合出来的"主色"谁也不像。与其硬给个答案，不如把这件事说出来。
    {
        double totalMass = 0;
        for (size_t i = 0; i < pool.size(); i += step) totalMass += poolW[i];
        std::vector<std::pair<Lab, double>> uniq;
        for (auto& m : modes) {
            bool merged = false;
            for (auto& u : uniq) {
                // 合并判据：色度接近 **且** 明度差不大 = 同一材质在不同光照下。
                // 只看色差会把"同一件衣服的亮部和阴影"算成两种颜色；
                // 只看明度又会把"黑外套和白卫衣"合并（两者色度都接近中性）。
                double dab = std::sqrt((m.first.a - u.first.a) * (m.first.a - u.first.a) +
                                       (m.first.b - u.first.b) * (m.first.b - u.first.b));
                double dL = std::fabs(m.first.L - u.first.L);
                if (dab < 12.0 && dL < 25.0) {
                    u.second = std::max(u.second, m.second);
                    merged = true;
                    break;
                }
            }
            if (!merged) uniq.push_back(m);
        }
        int strong = 0;
        for (auto& u : uniq)
            if (totalMass > 1e-9 && u.second >= 0.15 * totalMass) ++strong;
        r.distinctClusters = strong;   // mixed 要等 keptRatio 算出来才能定，见下面
    }

    // (3) 在收敛到的簇内做 σ-裁剪 + 取中值
    std::vector<Lab> cur;
    cur.reserve(pool.size());
    for (auto& c : pool) if (color::deltaE76(c, mode) <= 14.0) cur.push_back(c);
    if (cur.size() < 30) cur = pool;

    Lab m = medLab(cur);
    for (int iter = 0; iter < 2; ++iter) {
        std::vector<double> d(cur.size());
        for (size_t i = 0; i < cur.size(); ++i) d[i] = color::deltaE76(cur[i], m);
        double md  = median(d);
        std::vector<double> dev(d.size());
        for (size_t i = 0; i < d.size(); ++i) dev[i] = std::fabs(d[i] - md);
        double mad = median(dev);
        double cut = md + std::max(1.5, 3.0 * mad);
        std::vector<Lab> next;
        next.reserve(cur.size());
        for (size_t i = 0; i < cur.size(); ++i)
            if (d[i] <= cut) next.push_back(cur[i]);
        if (next.size() < 30) break;          // 裁过头就保留上一轮
        cur.swap(next);
        m = medLab(cur);
    }

    r.keptPx = (int)cur.size();
    r.keptRatio = r.totalPx ? (double)cur.size() / r.totalPx : 0;

    // "混了多种颜色"且有实质影响，才值得提示：
    // 衣物 + 背景本来就有两种颜色，那种情况主色占比仍然很高、结论照样可靠。
    // 真正有害的是主色占比也低 —— 说明框里没有任何一块能代表"这件衣服"。
    r.mixed = (r.distinctClusters >= 2) && (r.keptRatio < 0.40);
    r.lab = m;

    // 均匀度：保留像素到中值的 dE76 中位数
    {
        std::vector<double> d(cur.size());
        for (size_t i = 0; i < cur.size(); ++i) d[i] = color::deltaE76(cur[i], m);
        r.spread = median(d);
    }

    LCh lch = color::labToLCh(m);
    r.chroma = lch.C;
    r.hue = (lch.C < 1.0) ? 0.0 : lch.h;   // 近中性色时色相角没有意义，置零避免误导

    // 白参考是否可信：整幅画面最亮的表面若连 L*=70 都不到，
    // 说明这个场景里根本没有"白"可参照，白/灰/黑三者无法可靠区分。
    // 这不是 bug，是物理限制——写进报告的"方案局限性"。
    bool weakRef = (r.Lref < 70.0);

    // ---------------- 8. 明度归一化 + 按有无彩色分流
    //
    // 这里做了一个明确的分工，是整套算法里最关键的判断之一：
    //
    //   有彩色（红橙黄绿青蓝紫粉棕）→ 用【绝对 Lab】比较。
    //     色相与彩度经过白平衡后可以跨场景对齐，是命名的决定因素；
    //     而绝对明度会随曝光整体漂移，把它算进色差只会平白拉大距离。
    //
    //   无色系（白灰黑）→ 用【相对明度】比较。
    //     "白"本质上是"比这个场景里最亮的东西还亮"，脱离场景谈绝对明度没有意义。
    //
    // 把两者混在一套度量里，正是初版在暗场景把白衬衫判成灰、在纯色图上
    // 又把红色判成"无法判定"的根本原因。
    double anchorL = 0;
    for (auto& e : pal.entries) anchorL = std::max(anchorL, e.lab.L);
    if (anchorL < 1.0) anchorL = 96.3;

    double measScale  = (opt.useRelativeL && r.Lref > 1.0) ? 100.0 / r.Lref : 1.0;
    double protoScale = opt.useRelativeL ? (100.0 / anchorL) : 1.0;

    r.Lrel        = std::clamp(m.L * measScale, 0.0, 100.0);
    r.LrelWithout = std::clamp(m.L, 0.0, 100.0);

    // [审查点 R5] 有彩色走绝对 Lab（kL=2.0），无色系走相对明度 —— 两条支路不能合并。
    // 合并会导致暗场景白衬衫判灰、纯色图红色判不出，见 docs/03 的 E05/E06。
    // 有彩/无彩的分界不能用一个固定彩度门槛：
    // 彩度在深处会被压缩 —— 一件深棕毛衣实测 C* 只有 7，和一件中灰衬衫的 C* 一样，
    // 但前者人人说是棕色，后者人人说是灰色。
    // 所以门槛随明度走：暗处只要求很少的彩度就算"有颜色"，亮处要求更高。
    // 4.0 + 0.10*L 在 L*=23 处给出 6.3（深棕过线）、L*=60 处给出 10（中灰不会误判）。
    const double achroLimit = 3.5 + 0.10 * std::clamp(m.L, 0.0, 100.0);
    bool achromatic = (r.chroma < achroLimit);

    // ---------------- 9. 逐类目取最小色差 + 命名域约束
    // 抽成 lambda 是为了让调用处只关心"用哪个 Lab 判"，不重复这段 30 行的循环。
    struct Cat { std::string name; double dE; };
    auto scoreCats = [&](const Lab& mLab, double Lrel) {
        std::vector<Cat> cats;
        std::vector<std::string> names = pal.categories();
        LCh mc = color::labToLCh(mLab);
        // 有彩/无彩的分界随明度走，见上面的推导：深色处彩度被压缩，门槛要跟着降
        bool achro = (mc.C < (3.5 + 0.10 * std::clamp(mLab.L, 0.0, 100.0)));
        Lab meas = achro ? Lab{Lrel, mLab.a, mLab.b} : mLab;
        for (auto& n : names) {
            bool isNeutral = (n == "白" || n == "灰" || n == "黑");
            if (achro != isNeutral) continue;          // 分属两个分支，互不竞争

            double kL = achro ? 1.0 : opt.kLchroma;
            double best = 1e9;
            for (auto& e : pal.entries) {
                if (e.name != n) continue;
                // 无色系的白色锚点不钉在 100，而是压到 92。
                // 原因：归一化把"全画面最亮表面"定义成 100 分，可现实照片里最亮的
                // 通常是天花板、窗户或灯附近的墙，白衣服总差一截 —— 实测室内白卫衣
                // 的相对明度普遍落在 80~90。锚点钉在 100 会让 86.5 以下一律判灰，
                // 真实的白色衣物几乎全军覆没。压到 92 后分界落在 82.5，符合实测分布。
                constexpr double kWhiteAnchor = 92.0;
                Lab proto = achro
                          ? Lab{std::min(e.lab.L * protoScale, kWhiteAnchor), 0.0, 0.0}
                          : e.lab;
                best = std::min(best, color::deltaE2000(meas, proto, kL));
            }
            // 命名域约束：不是感知距离，而是"人类不这么叫"的常识。
            // 用加性罚分实现，不做硬排除——罚分可调，硬排除会在边界上突然跳变。
            double pen = 0;
            if (n == "粉") pen += 0.60 * std::max(0.0, 55.0 - Lrel);
            cats.push_back({n, best + pen});
        }
        std::sort(cats.begin(), cats.end(), [](const Cat& a, const Cat& b) { return a.dE < b.dE; });
        return cats;
    };

    // 主色的"有无彩"判断在 section 8 已经算好（achromatic），这里直接复用，
    // 保证判决链用的分支和命名用的分支是同一个。
    std::vector<Cat> cats = scoreCats(m, r.Lrel);
    if (cats.empty()) { r.reason = "颜色字典缺少对应分支的类目"; return r; }

    for (size_t i = 0; i < cats.size() && i < 3; ++i) r.top.push_back({cats[i].name, cats[i].dE});
    r.dE1 = cats[0].dE;
    r.name = cats[0].name;
    r.dE2 = cats.size() > 1 ? cats[1].dE : cats[0].dE * 2 + 10;
    r.runnerUp = cats.size() > 1 ? cats[1].name : "";

    // ---------------- 10. 置信度
    // 几何平均：相对优势（离次选多远）与绝对吻合度（离本类多远）任一差都会拉低。
    // [审查点 R6] 置信度公式与判决门槛。
    // 改动门槛会直接改变"准确率"和"拒答率"这对指标，必须重跑 tests/run_eval.py 复核。
    double rel = std::clamp(1.0 - r.dE1 / std::max(r.dE2, 1e-6), 0.0, 1.0);
    double abs = std::clamp(1.0 - r.dE1 / std::max(opt.maxDE, 1e-6), 0.0, 1.0);
    double conf = std::sqrt(rel * abs);
    // 均匀度折扣：花衣服/强纹理时中值代表性下降，最多打 25% 折扣
    conf *= 0.75 + 0.25 * std::clamp(1.0 - r.spread / 25.0, 0.0, 1.0);

    // 场景可靠性折扣
    bool unreliable = false;
    for (auto& u : sp.unreliable) if (u == r.name) { unreliable = true; break; }
    if (unreliable) conf *= 0.60;

    // 无色系 + 缺白参考 → 置信度封顶，宁可信不过也别给满
    if (weakRef && achromatic) conf = std::min(conf, 0.50);

    r.confidence = std::clamp(conf, 0.0, 1.0);

    // ---------------- 11. 判决
    std::string why;
    if (r.dE1 > opt.maxDE) {
        why = "色差过大";
        r.decided = false;
    } else if (r.confidence < std::max(opt.minConf, sp.minConf)) {
        why = "与次选色过于接近";
        r.decided = false;
    } else if (unreliable) {
        why = "该光源下此颜色显色不可靠";
        r.decided = false;
    } else if (weakRef && achromatic) {
        // 场景里没有明亮参考（最亮表面不到 L*70），黑白灰本来就无从判断。
        // 以前只是把置信度压到 0.5，仍然会给个答案 —— 现在直接拒答。
        why = "场景里没有可用的明亮参考（最亮表面 L* 仅 " +
              std::to_string((int)std::lround(r.Lref)) + "），白/灰/黑无法判断";
        r.decided = false;
    } else if (r.mixed && !(r.confidence >= 0.60 && (r.dE2 - r.dE1) >= 8.0)) {
        // 框里混了几种颜色、而主色又不突出时，给任何名字都是瞎猜。
        //
        // 但"混"本身不是拒答的理由 —— 框住"黑外套 + 白卫衣"时，
        // 主色到"黑"的色差可能只有 5，次选差到 26，那它就是黑，明摆着。
        // 所以只有"主色也不够有把握"才拒答：
        //   confidence >= 0.60 且 与次选拉开 >= 8，就照主色判，并在备注里说明框是混的。
        why = "取样框里混有 " + std::to_string(r.distinctClusters) +
              " 种颜色，最大的一块占比不足 40%，请缩小到单件衣物后重试";
        r.decided = false;
    } else if (r.mixed) {
        // 混，但主色证据压倒性 —— 照主色判，把"框是混的"写进备注即可
        why = "取样框混有 " + std::to_string(r.distinctClusters) +
              " 种颜色，但主色与「" + r.name + "」的色差明显小于次选，按主色判定";
        r.decided = true;
    } else {
        r.decided = true;
    }

    if (!r.decided) {
        r.name = "无法判定";
        r.reason = why;
    } else if (!why.empty()) {
        r.reason = why;                                          // 已判定但有情况要说明
    } else if (weakRef && achromatic) {
        r.reason = "场景缺少明亮参考，黑白灰判断不可靠";
    } else if (!wbOk) {
        r.reason = "光源估计退化，结果可靠性下降";
    }
    return r;
}

// ================================================================ 调试图
Image makeMaskOverlay(const Image& img, const AResult& r) {
    Image out = img;
    const int W = img.w;
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < W; ++x)
            // 剔除区域的处理方式：去色 + 压暗，而不是涂一个鲜艳颜色。
            // 试过红、品红两种描色，都会让看图的人以为"衣服被改成那个颜色了"。
            // 去掉饱和度只留明暗，既能把剔除区域标出来，又不会凭空造出一个色相。
            if (!r.rejectMask.empty() && r.rejectMask[(size_t)y * W + x]) {
                uint8_t* p = out.at(x, y);
                int lum = (int)(0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]);
                int v = lum * 35 / 100;
                p[0] = p[1] = p[2] = (uint8_t)std::clamp(v, 0, 255);
            }
    out.drawRect(r.roiUsed, 0, 230, 90, 2);
    return out;
}

Image makeSwatch(const AResult& r, const Palette& pal, int size) {
    const int cols = 4, pad = 6;
    Image out(cols * size + (cols + 1) * pad, size + 2 * pad);
    out.fillRect(Rect(0, 0, out.w, out.h), 245, 245, 245);

    auto fillPanel = [&](int idx, int R, int G, int B) {
        int x0 = pad + idx * (size + pad);
        out.fillRect(Rect(x0, pad, size, size), R, G, B);
        out.drawRect(Rect(x0, pad, size, size), 200, 200, 200, 1);
    };

    // 1) 实测色
    int mr, mg, mb;
    color::labToSrgb8(r.lab, mr, mg, mb);
    fillPanel(0, mr, mg, mb);

    // 2) 判定色 / 3) 次选色
    // 取该类目下**最接近实测值**的示例色，而不是字典里第一个 ——
    // 否则"驼色"会显示成深棕，看起来像判错了。
    auto lookup = [&](const std::string& n, int& R, int& G, int& B) {
        double best = 1e18;
        bool found = false;
        for (auto& e : pal.entries) {
            if (e.name != n) continue;
            double d = color::deltaE76(r.lab, e.lab);
            if (d < best) { best = d; R = e.r; G = e.g; B = e.b; found = true; }
        }
        return found;
    };
    int ar = 0, ag = 0, ab = 0;
    std::string primary = r.decided ? r.name : (r.top.empty() ? "" : r.top[0].name);
    if (!lookup(primary, ar, ag, ab)) { ar = ag = ab = 128; }
    fillPanel(1, ar, ag, ab);

    int br = 200, bgc = 200, bb = 200;
    std::string second = r.top.size() > 1 ? r.top[1].name : "";
    if (!lookup(second, br, bgc, bb)) { br = bgc = bb = 220; }
    fillPanel(2, br, bgc, bb);

    // 4) 白参考（Lref 对应的中性灰）
    int wr, wg, wb;
    color::labToSrgb8(Lab{std::clamp(r.Lref, 0.0, 100.0), 0, 0}, wr, wg, wb);
    fillPanel(3, wr, wg, wb);
    return out;
}
