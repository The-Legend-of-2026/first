"""
生成三场景合成测试集。

为什么要合成而不是全部实拍：
  实拍无法控制"这块布的真实颜色"和"光源光谱"，也就无法给出可信的标准答案。
  合成图里这两项都是已知量，标准答案可复核（对应任务书 D3 的要求）。

合成保留了真实拍摄里最关键的三件事：
  1. 光源色偏     —— 用近似 SPD 的三通道增益模拟日光/钨丝灯/钠灯
  2. 传感器噪声   —— 在线性域按信号强度加泊松-高斯噪声
  3. 镜头暗角     —— 边缘衰减，检验算法是否被角落拉偏
另外背景墙刻意做成偏冷色，让"灰世界法"在这批图上不是白送分。
"""
import os
import zlib
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H = 1600, 1200

# 光源近似相对光谱（归一化到 G=1）。数值是常见灯具的粗略相对分布，
# 足以复现"日光偏冷 / 钨丝偏黄 / 钠灯偏橙"这三种色偏的方向与量级。
SCENES = {
    "outdoor": dict(illum=(0.95, 1.00, 1.09), target=0.90, noise=1.6, label="白天室外",
                    light="日光 D65 近似，色温约 6500K，照度充足"),
    "indoor":  dict(illum=(1.30, 1.00, 0.58), target=0.85, noise=3.0, label="白天室内昏暗",
                    light="钨丝灯近似，色温约 2900K，照度偏低"),
    "night":   dict(illum=(1.55, 1.00, 0.30), target=0.78, noise=5.5, label="夜晚路灯下",
                    light="高压钠灯近似，色温约 2100K，蓝绿波段严重缺失"),
}

# 待测衣物颜色：hex 是"这块布本来的颜色"（标准答案依据），name 是人工标注的颜色名。
GARMENTS = [
    ("正红",   "C8102E", "红"),
    ("酒红",   "8E1B32", "红"),
    ("橘橙",   "E8722A", "橙"),
    ("明黄",   "F2C300", "黄"),
    ("草绿",   "2E8B3D", "绿"),
    ("墨绿",   "14532D", "绿"),
    ("湖蓝",   "1B6FA8", "蓝"),
    ("藏青",   "0F2A54", "蓝"),
    ("天蓝",   "5E9BD8", "蓝"),
    ("深紫",   "4B2E83", "紫"),
    ("浅粉",   "F2A0B5", "粉"),
    ("深棕",   "6B4A2F", "棕"),
    ("驼色",   "A0764B", "棕"),
    ("青碧",   "22A7A0", "青"),
    ("纯黑",   "1A1A1A", "黑"),
    ("纯白",   "F5F5F5", "白"),
    ("中灰",   "8C8C8C", "灰"),
]

# 背景墙：略偏冷，制造灰世界法的偏差来源
WALL_HEX = "B8C0BC"
CARD_HEX = "B4B4B4"     # 灰卡，反射率约 18%

# 挑战集用的几种真实墙面（有彩色背景是灰世界法的天敌）
HARD_WALLS = ["C9C2B4", "AEB8C4", "8B7355", "A8B5A0"]
HARD = False


def hex2lin(h):
    v = np.array([int(h[i:i + 2], 16) for i in (0, 2, 4)], dtype=np.float64) / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def lin2srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1 / 2.4) - 0.055)


def build_reflectance(garment_hex, seed_idx=0):
    """在反射率空间里画出场景：背景墙 + 衣物剪影 + 灰卡。返回 (H,W,3) 线性反射率。"""
    canvas = np.zeros((H, W, 3), dtype=np.float64)
    wall = hex2lin(HARD_WALLS[seed_idx % len(HARD_WALLS)]) if HARD else hex2lin(WALL_HEX)
    canvas[:, :] = wall

    mask = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(mask)

    # 躯干
    cx, top, bot = W // 2, 250, 1030
    bw, tw = 300, 400
    d.polygon([(cx - tw // 2, top), (cx + tw // 2, top),
               (cx + bw // 2, top + 240), (cx + bw // 2, bot),
               (cx - bw // 2, bot), (cx - bw // 2, top + 240)], fill=255)
    # 两只袖子
    d.polygon([(cx - tw // 2, top), (cx - 620, top + 130),
               (cx - 620, top + 330), (cx - bw // 2, top + 250)], fill=255)
    d.polygon([(cx + tw // 2, top), (cx + 620, top + 130),
               (cx + 620, top + 330), (cx + bw // 2, top + 250)], fill=255)
    mask = mask.filter(ImageFilter.GaussianBlur(1.2))     # 抗锯齿

    a = (np.asarray(mask, dtype=np.float64) / 255.0)[..., None]
    # 衣物不是纯平色：加一点织物明暗起伏，模拟褶皱
    yy, xx = np.mgrid[0:H, 0:W]
    fold = 1.0 + 0.06 * np.sin(xx / 37.0) * np.sin(yy / 53.0)

    # 挑战集：每 3 件里 1 件是横条印花（检验"中值统计能不能穿过图案"）
    if HARD and seed_idx % 3 == 0:
        fold = fold * (1.0 + 0.22 * np.sign(np.sin(yy / 26.0)))

    cloth = hex2lin(garment_hex) * fold[..., None]
    canvas = canvas * (1 - a) + cloth * a

    # 挑战集：一道穿过衣物的柔和阴影（窗帘/窗框投影），
    # 覆盖约 30% 的 ROI。稳健估计应当无视它，均值法会被明显拉偏。
    if HARD:
        soft = np.clip((700 - xx) / 90.0, 0.0, 1.0)     # 左边暗、右边过渡
        band = 1.0 - 0.45 * soft
        canvas = canvas * band[..., None]

    # 灰卡：右下角
    cw, ch = 220, 160
    x0, y0 = W - cw - 70, H - ch - 70
    canvas[y0:y0 + ch, x0:x0 + cw] = hex2lin(CARD_HEX)
    return canvas


def render(reflectance, scene_key):
    cfg = SCENES[scene_key]
    illum = np.array(cfg["illum"])

    radiance = reflectance * illum
    radiance = np.clip(radiance, 0, None)

    # 镜头暗角
    yy, xx = np.mgrid[0:H, 0:W]
    r2 = (((xx - W / 2) / (W / 2)) ** 2 + ((yy - H / 2) / (H / 2)) ** 2)
    radiance *= (1.0 - 0.30 * np.clip(r2, 0, 1))[..., None]

    # 相机自动曝光：把"最亮通道"的 99.5 分位拉到场景目标值。
    # 注意要按最大通道而不是按亮度来定：橘橙、明黄这类高饱和色的亮度远低于其红/蓝通道，
    # 若按亮度曝光，红通道会直接过曝削平，颜色被洗成白——这是初版合成器的真实 bug。
    # 真实相机的测光都带高光保护，行为等价于"按最亮通道留余量"。
    maxc = radiance.max(axis=2)
    p995 = np.percentile(maxc, 99.5)
    if p995 > 1e-6:
        radiance *= cfg["target"] / p995
    radiance = np.clip(radiance, 0, 1)

    # 泊松-高斯噪声（暗部更强，和真实传感器一致）
    # 用 crc32 而不是内置 hash()：后者每个进程随机化，会导致样本不可复现
    seed = zlib.crc32(scene_key.encode()) & 0x7FFFFFFF
    rng = np.random.default_rng(seed)
    sig = cfg["noise"] / 255.0
    noise = rng.normal(0, 1, radiance.shape) * sig * np.sqrt(np.clip(radiance, 0.004, 1))
    radiance = np.clip(radiance + noise, 0, 1)

    return (lin2srgb(radiance) * 255).astype(np.uint8)


def main():
    global HARD
    out_root = "samples"
    args = [a for a in sys.argv[1:]]
    if "--hard" in args:
        HARD = True
        args.remove("--hard")
    if args:
        out_root = args[0]
    os.makedirs(out_root, exist_ok=True)

    rows = []
    for scene in SCENES:
        os.makedirs(os.path.join(out_root, scene), exist_ok=True)
        for i, (tag, hx, name) in enumerate(GARMENTS, 1):
            refl = build_reflectance(hx, i)
            img = render(refl, scene)
            fn = f"{scene}_{i:02d}_{tag}_{hx}.png"
            path = os.path.join(out_root, scene, fn)
            Image.fromarray(img).save(path)
            rows.append((os.path.join(scene, fn), scene, name, hx, tag))

    # 样本清单字段按任务书 D3 要求：编号 / 颜色 / 衣物类型 / 拍摄设备 / 距离角度 / 光照条件
    with open(os.path.join(out_root, "labels.csv"), "w", encoding="utf-8") as f:
        f.write("sample_id,file,scene,scene_cn,truth,hex,note,garment_type,device,distance_angle,light\n")
        for i, r in enumerate(rows, 1):
            scene = r[1]
            f.write(",".join([
                f"S{i:03d}", r[0], scene, SCENES[scene]["label"], r[2], r[3], r[4],
                "T恤（合成剪影，正面）",
                "合成渲染 1600x1200（模拟手机主摄）",
                "正面平视，衣物占画面约 45%",
                SCENES[scene]["light"],
            ]) + "\n")
    print("共生成 %d 张%s，标注写入 %s/labels.csv"
          % (len(rows), "（挑战集）" if HARD else "", out_root))


if __name__ == "__main__":
    main()
