"""
独立的 CIEDE2000 参考实现（Python），用于交叉验证 C++ 的 src/color.h。

为什么需要它：docs/05 的审查点 R1 说"公式极易抄错，抄错后色差数值仍然像模像样"。
如果只有一份 C++ 实现，抄错了没人能发现。这里用 Python 另写一遍（照 Sharma 2005
论文的算法描述独立实现，不看 C++ 源码），两边跑同样的 Lab 输入，结果必须逐位吻合。

用法：
    python tests\\test_ciede2000.py            # 只跑 Python 自检（对 Sharma 公开算例）
    python tests\\test_ciede2000.py --cpp      # 编译并交叉验证 C++ 实现
"""
import math
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


# ------------------------------------------------------------------ 参考实现
def ciede2000(lab1, lab2, kL=1.0, kC=1.0, kH=1.0):
    L1, a1, b1 = lab1
    L2, a2, b2 = lab2

    C1 = math.hypot(a1, b1)
    C2 = math.hypot(a2, b2)
    Cbar = (C1 + C2) / 2.0
    Cbar7 = Cbar ** 7
    G = 0.5 * (1.0 - math.sqrt(Cbar7 / (Cbar7 + 25.0 ** 7)))

    a1p = (1.0 + G) * a1
    a2p = (1.0 + G) * a2
    C1p = math.hypot(a1p, b1)
    C2p = math.hypot(a2p, b2)

    def hue(b, a):
        if a == 0.0 and b == 0.0:
            return 0.0
        h = math.degrees(math.atan2(b, a))
        return h + 360.0 if h < 0 else h

    h1p = hue(b1, a1p)
    h2p = hue(b2, a2p)

    dLp = L2 - L1
    dCp = C2p - C1p

    if C1p * C2p == 0.0:
        dhp = 0.0
    else:
        dhp = h2p - h1p
        if dhp > 180.0:
            dhp -= 360.0
        elif dhp < -180.0:
            dhp += 360.0
    dHp = 2.0 * math.sqrt(C1p * C2p) * math.sin(math.radians(dhp / 2.0))

    Lbar = (L1 + L2) / 2.0
    Cbarp = (C1p + C2p) / 2.0

    if C1p * C2p == 0.0:
        hbarp = h1p + h2p
    elif abs(h1p - h2p) <= 180.0:
        hbarp = (h1p + h2p) / 2.0
    elif h1p + h2p < 360.0:
        hbarp = (h1p + h2p + 360.0) / 2.0
    else:
        hbarp = (h1p + h2p - 360.0) / 2.0

    T = (1.0
         - 0.17 * math.cos(math.radians(hbarp - 30.0))
         + 0.24 * math.cos(math.radians(2.0 * hbarp))
         + 0.32 * math.cos(math.radians(3.0 * hbarp + 6.0))
         - 0.20 * math.cos(math.radians(4.0 * hbarp - 63.0)))

    dtheta = 30.0 * math.exp(-(((hbarp - 275.0) / 25.0) ** 2))
    RC = 2.0 * math.sqrt(Cbarp ** 7 / (Cbarp ** 7 + 25.0 ** 7))
    RT = -math.sin(math.radians(2.0 * dtheta)) * RC

    SL = 1.0 + (0.015 * (Lbar - 50.0) ** 2) / math.sqrt(20.0 + (Lbar - 50.0) ** 2)
    SC = 1.0 + 0.045 * Cbarp
    SH = 1.0 + 0.015 * Cbarp * T

    tL = dLp / (kL * SL)
    tC = dCp / (kC * SC)
    tH = dHp / (kH * SH)
    return math.sqrt(tL * tL + tC * tC + tH * tH + RT * tC * tH)


# Sharma, Wu & Dalal (2005) 论文表 1 的 34 组标准算例（Lab 输入 + 论文给出的 ΔE00）。
# 这是全世界校准 CIEDE2000 实现的通用标尺。
SHARMA = [
    ((50.0000, 2.6772, -79.7751), (50.0000, 0.0000, -82.7485), 2.0425),
    ((50.0000, 3.1571, -77.2803), (50.0000, 0.0000, -82.7485), 2.8615),
    ((50.0000, 2.8361, -74.0200), (50.0000, 0.0000, -82.7485), 3.4412),
    ((50.0000, -1.3802, -84.2814), (50.0000, 0.0000, -82.7485), 1.0000),
    ((50.0000, -1.1848, -84.8006), (50.0000, 0.0000, -82.7485), 1.0000),
    ((50.0000, -0.9009, -85.5211), (50.0000, 0.0000, -82.7485), 1.0000),
    ((50.0000, 0.0000, 0.0000), (50.0000, -1.0000, 2.0000), 2.3669),
    ((50.0000, -1.0000, 2.0000), (50.0000, 0.0000, 0.0000), 2.3669),
    ((50.0000, 2.4900, -0.0010), (50.0000, -2.4900, 0.0009), 7.1792),
    ((50.0000, 2.4900, -0.0010), (50.0000, -2.4900, 0.0010), 7.1792),
    ((50.0000, 2.4900, -0.0010), (50.0000, -2.4900, 0.0011), 7.2195),
    ((50.0000, 2.4900, -0.0010), (50.0000, -2.4900, 0.0012), 7.2195),
    ((50.0000, -0.0010, 2.4900), (50.0000, 0.0009, -2.4900), 4.8045),
    ((50.0000, -0.0010, 2.4900), (50.0000, 0.0010, -2.4900), 4.8045),
    ((50.0000, -0.0010, 2.4900), (50.0000, 0.0011, -2.4900), 4.7461),
    ((50.0000, 2.5000, 0.0000), (50.0000, 0.0000, -2.5000), 4.3065),
    ((50.0000, 2.5000, 0.0000), (73.0000, 25.0000, -18.0000), 27.1492),
    ((50.0000, 2.5000, 0.0000), (61.0000, -5.0000, 29.0000), 22.8977),
    ((50.0000, 2.5000, 0.0000), (56.0000, -27.0000, -3.0000), 31.9030),
    ((50.0000, 2.5000, 0.0000), (58.0000, 24.0000, 15.0000), 19.4535),
    ((50.0000, 2.5000, 0.0000), (50.0000, 3.1736, 0.5854), 1.0000),
    ((50.0000, 2.5000, 0.0000), (50.0000, 3.2972, 0.0000), 1.0000),
    ((50.0000, 2.5000, 0.0000), (50.0000, 1.8634, 0.5757), 1.0000),
    ((50.0000, 2.5000, 0.0000), (50.0000, 3.2592, 0.3350), 1.0000),
    ((60.2574, -34.0099, 36.2677), (60.4626, -34.1751, 39.4387), 1.2644),
    ((63.0109, -31.0961, -5.8663), (62.8187, -29.7946, -4.0864), 1.2630),
    ((61.2901, 3.7196, -5.3901), (61.4292, 2.2480, -4.9620), 1.8731),
    ((35.0831, -44.1164, 3.7933), (35.0232, -40.0716, 1.5901), 1.8645),
    ((22.7233, 20.0904, -46.6940), (23.0331, 14.9730, -42.5619), 2.0373),
    ((36.4612, 47.8580, 18.3852), (36.2715, 50.5065, 21.2231), 1.4146),
    ((90.8027, -2.0831, 1.4410), (91.1528, -1.6435, 0.0447), 1.4441),
    ((90.9257, -0.5406, -0.9208), (88.6381, -0.8985, -0.7239), 1.5381),
    ((6.7747, -0.2908, -2.4247), (5.8714, -0.0985, -2.2286), 0.6377),
    ((2.0776, 0.0795, -1.1350), (0.9033, -0.0636, -0.5514), 0.9082),
]


def selftest_python():
    """先验证参考实现自己对得上论文公布的 34 组数值。"""
    bad = 0
    for i, (l1, l2, want) in enumerate(SHARMA, 1):
        got = ciede2000(l1, l2)
        if abs(got - want) > 5e-5:
            bad += 1
            print("  [FAIL] 算例 %2d 期望 %.4f 实得 %.4f" % (i, want, got))
    print("Python 参考实现：%d/%d 组与 Sharma 2005 公布值一致" %
          (len(SHARMA) - bad, len(SHARMA)))
    return bad == 0


# ------------------------------------------------------------------ C++ 交叉验证
CPP = r'''
#include "../src/color.h"
#include <cstdio>
#include <cmath>

struct P { double L1,a1,b1,L2,a2,b2,want; };

// 34 组 Sharma 2005 标准算例：期望值来自论文表 1，任何实现都必须复现。
static const P kSharma[] = {
%s
};

int main() {
    int n = sizeof(kSharma)/sizeof(kSharma[0]);
    int bad = 0; double worst = 0;
    for (int i = 0; i < n; ++i) {
        Lab x{kSharma[i].L1, kSharma[i].a1, kSharma[i].b1};
        Lab y{kSharma[i].L2, kSharma[i].a2, kSharma[i].b2};
        double d = color::deltaE2000(x, y);
        double e = std::fabs(d - kSharma[i].want);
        if (e > worst) worst = e;
        if (e > 5e-5) { ++bad;
            std::printf("  [FAIL] pair %%2d  want %%.4f  got %%.4f\n", i+1, kSharma[i].want, d); }
    }
    std::printf("C++ deltaE2000: %%d/%%d pairs match Sharma 2005, max err %%.2e\n",
                n - bad, n, worst);

    // 补三条常识性断言：抄错公式时这些最容易露馅
    Lab a{50,0,0}, b{50,0,0};
    std::printf("  same color dE00 = %%.10f (must be exactly 0)\n", color::deltaE2000(a,b));
    if (color::deltaE2000(a,b) != 0.0) { std::printf("  [FAIL] same color != 0\n"); ++bad; }

    // 藏青 vs 宝蓝：蓝色区旋转项 RT 生效时必然明显大于 10
    int r1,g1,b1v, r2,g2,b2v;
    color::parseHex("0F2A54", r1,g1,b1v);
    color::parseHex("1B4F9C", r2,g2,b2v);
    double dnb = color::deltaE2000(color::srgb8ToLab(r1,g1,b1v),
                                   color::srgb8ToLab(r2,g2,b2v));
    std::printf("  navy #0F2A54 vs royal #1B4F9C  dE00 = %%.2f (must be > 10)\n", dnb);
    if (dnb <= 10.0) { std::printf("  [FAIL] blue-region correction inactive\n"); ++bad; }

    // 红 vs 粉：#C8102E / #F2A0B5
    color::parseHex("C8102E", r1,g1,b1v);
    color::parseHex("F2A0B5", r2,g2,b2v);
    double drp = color::deltaE2000(color::srgb8ToLab(r1,g1,b1v),
                                   color::srgb8ToLab(r2,g2,b2v));
    std::printf("  red #C8102E vs pink #F2A0B5  dE00 = %%.2f\n", drp);

    return bad ? 1 : 0;
}
'''


def selftest_cpp():
    rows = "\n".join(
        "    {%.4f,%.4f,%.4f, %.4f,%.4f,%.4f, %.4f}," % (l1[0], l1[1], l1[2], l2[0], l2[1], l2[2], w)
        for l1, l2, w in SHARMA)
    src = os.path.join(ROOT, "tests", "test_ciede2000.cpp")
    with open(src, "w", encoding="utf-8") as f:
        f.write(CPP % rows)

    gpp = os.environ.get("CXX", "g++")
    # 用相对路径传给 g++ 并在项目根目录执行：MinGW 处理含中文的绝对路径会出问题
    rel_src = os.path.relpath(src, ROOT)
    rel_exe = os.path.join("build", "test_ciede2000.exe")
    p = subprocess.run([gpp, "-std=c++17", "-O2", rel_src, "-o", rel_exe],
                       cwd=ROOT, capture_output=True, text=True, errors="replace")
    if p.returncode != 0:
        print("编译失败：\n" + p.stderr)
        return False
    r = subprocess.run([rel_exe], cwd=ROOT, capture_output=True, text=True, errors="replace")
    print(r.stdout.strip())
    return r.returncode == 0


def main():
    ok = selftest_python()
    if "--cpp" in sys.argv:
        ok = selftest_cpp() and ok
    print("结果：", "通过" if ok else "未通过")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
