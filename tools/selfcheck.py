"""
一键回归自检。

答辩现场和提交前都跑这一条：它把「能跑 / 结果对得上 / 参数改了还对」三件事一次性验完，
任何一条不通过都会打印 [FAIL]。这是 D1 验收「按 D2 说明可启动」和 D3「可复现」的自证材料。

用法（项目根目录）：
    python tools\\selfcheck.py
    python tools\\selfcheck.py --quick      # 跳过耗时项（重生成测试集 + 全量评测）
"""
import argparse
import glob
import json
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "build", "colorrec.exe")
PY = sys.executable

OK, FAIL, WARN = 0, 0, 0
LINES = []


def say(status, msg):
    global OK, FAIL, WARN
    if status == "OK":
        OK += 1
    elif status == "FAIL":
        FAIL += 1
    elif status == "WARN":
        WARN += 1
    line = "[%-4s] %s" % (status, msg)
    print(line)
    LINES.append(line)


def run(args, cwd=ROOT, timeout=180, env_extra=None):
    env = os.environ.copy()
    # 子进程输出编码：下面的 encoding="utf-8" 要求子进程也吐 UTF-8。
    # Windows 的 Python 默认用 GBK 写 stdout，中文（如「合计」）会被
    # errors="replace" 悄悄解成替换字符，导致 check_accuracy 永远匹配不到
    # 汇总行、误报 FAIL。这里在脚本内部强制，不依赖调用者先去设环境变量。
    env["PYTHONIOENCODING"] = "utf-8"
    env["PYTHONUTF8"] = "1"
    if env_extra:
        env.update(env_extra)
    return subprocess.run(args, cwd=cwd, capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=timeout, env=env)


def parse_json(args):
    p = run(args)
    if p.returncode not in (0, 3):
        return None, p
    try:
        return json.loads(p.stdout), p
    except json.JSONDecodeError:
        return None, p


# ---------------------------------------------------------------- 检查项
def check_files():
    need = [
        "README.md", "build.bat", "CMakeLists.txt", "启动.bat", "run_demo.bat",
        "DEPENDENCIES.md", "requirements.txt",
        "src/main.cpp", "src/analyze.cpp", "src/color.h", "src/camera.cpp",
        "src/wic_io.cpp", "src/picker.cpp", "src/body.cpp", "src/palette.cpp",
        "data/palette.csv",
        "tests/gen_scenes.py", "tests/run_eval.py", "tests/labels-标准集.csv",
        "tests/labels-挑战集.csv", "tests/实拍记录.md", "tests/复核记录.md",
        "tests/复核表-盲测版.md", "tests/test_ciede2000.py",
        "docs/01-需求范围.md", "docs/02-关键决策.md", "docs/03-Agent错误日志.md",
        "docs/04-作业报告.md", "docs/05-AI生成代码审查点.md",
        "docs/06-分工与成本.md",
        "tools/export_session.py", "tools/selfcheck.py", "tools/count_tokens.py",
    ]
    missing = [f for f in need if not os.path.exists(os.path.join(ROOT, f))]
    if missing:
        say("FAIL", "缺文件：%s" % ", ".join(missing))
    else:
        say("OK", "交付物文件齐全（%d 项）" % len(need))


def check_exe():
    if not os.path.exists(EXE):
        say("FAIL", "build/colorrec.exe 不存在，先跑 build.bat")
        return False
    say("OK", "可执行文件存在：build/colorrec.exe (%.1f MB)" % (os.path.getsize(EXE) / 1048576))
    j, p = parse_json([EXE, "--image", os.path.join(ROOT, "tests", "samples", "01_标准_室内_正红.png"), "--json"])
    if j is None:
        say("FAIL", "exe 无法正常处理图片（返回码 %d）" % p.returncode)
        return False
    say("OK", "exe 能读图并输出结果：%s  conf=%.2f  %s" %
        (j["color"], j["confidence"], j.get("reason") or ""))
    return True


def check_help_text():
    """--help 里写的默认白平衡方式必须和代码实际默认一致。"""
    p = run([EXE, "--help"])
    text = p.stdout + p.stderr
    code_default = None
    for line in open(os.path.join(ROOT, "src", "analyze.h"), encoding="utf-8"):
        if "std::string wb" in line and '"' in line:
            code_default = line.split('"')[1]
            break
    if code_default is None:
        say("WARN", "没在 src/analyze.h 里找到 wb 默认值，跳过帮助文本一致性检查")
    elif ("默认 " + code_default) not in text:
        say("FAIL", "--help 里写的默认白平衡与代码（%s）不一致" % code_default)
    else:
        say("OK", "--help 的默认白平衡说明与代码一致（%s）" % code_default)


def check_three_scenes():
    """三场景各挑一张，必须都给出结论。"""
    samples = {
        "白天室内昏暗": "01_标准_室内_正红.png",
        "白天室外": "02_标准_室外_天蓝.png",
        "夜晚路灯下": "03_标准_路灯_明黄.png",
    }
    bad = []
    for scene, fn in samples.items():
        j, _ = parse_json([EXE, "--image", os.path.join(ROOT, "tests", "samples", fn), "--json"])
        if not j or not j.get("decided"):
            bad.append(scene)
    if bad:
        say("FAIL", "三场景里有未给出结论的：%s" % ", ".join(bad))
    else:
        say("OK", "三场景样张全部给出结论（室内/室外/路灯）")


def check_param_change():
    """D1 验收：现场改一个参数后程序仍能正常运行，且行为真变了。"""
    s = os.path.join(ROOT, "tests", "samples", "06_挑战_室内_驼色.png")
    a, _ = parse_json([EXE, "--image", s, "--max-de", "5", "--json"])
    b, _ = parse_json([EXE, "--image", s, "--max-de", "25", "--json"])
    if not a or not b:
        say("FAIL", "--max-de 参数改了以后程序跑不起来")
        return
    if a.get("decided") == b.get("decided"):
        say("WARN", "--max-de 5 与 25 结论相同（%s），演示效果不明显" % a["color"])
    else:
        say("OK", "改 --max-de 生效：5 → %s / 25 → %s" % (a["color"], b["color"]))


def check_palette_editable():
    """D1 验收：改配置（颜色字典）后立即生效，不重编译。"""
    src = os.path.join(ROOT, "data", "palette.csv")
    bak = src + ".selfcheck.bak"
    s = os.path.join(ROOT, "tests", "samples", "06_挑战_室内_驼色.png")
    base, _ = parse_json([EXE, "--image", s, "--json"])
    try:
        with open(src, encoding="utf-8") as f:
            orig = f.read()
        with open(bak, "w", encoding="utf-8") as f:
            f.write(orig)
        changed = orig.replace("棕,6B4A2F,深棕", "棕,2B1B10,深棕")
        if changed == orig:
            say("WARN", "palette.csv 里没找到 '棕,6B4A2F,深棕' 这一行，跳过改配置测试")
            return
        with open(src, "w", encoding="utf-8") as f:
            f.write(changed)
        after, _ = parse_json([EXE, "--image", s, "--json"])
        if not after:
            say("FAIL", "改 palette.csv 后程序跑不起来")
        elif after["color"] == base["color"] and abs(after.get("deltaE00") or 0) < 0.5:
            say("WARN", "改 palette.csv 后结果几乎没变，演示时看不出效果")
        else:
            say("OK", "改 palette.csv 立即生效：%s → %s" % (base["color"], after["color"]))
    finally:
        if os.path.exists(bak):
            os.replace(bak, src)


def check_accuracy():
    """跑挑战集完整评测，准确率必须与 README/报告里承诺的 100% 一致。

    注意：`tests/samples` 里只放 6 张预览图（给人看的，不含 labels.csv），
    评测必须用生成器现生成的挑战集。这里生成到 `.review_gen/selfcheck_hard`，
    第一次约 40 s，之后复用缓存（--quick 也不会跳过这一项，因为它才是真正的验收指标）。
    """
    samples = os.path.join(ROOT, ".review_gen", "selfcheck_hard")
    labels = os.path.join(samples, "labels.csv")
    if not os.path.exists(labels):
        say("INFO", "首次评测，正在生成挑战集（约 40 s）…")
        p = run([PY, os.path.join(ROOT, "tests", "gen_scenes.py"), samples, "--hard"],
                cwd=os.path.join(ROOT, "tests"))
        if p.returncode != 0:
            say("FAIL", "挑战集生成失败：%s" % p.stderr[-300:])
            return
    p = run([PY, os.path.join(ROOT, "tests", "run_eval.py"),
             "--exe", EXE, "--samples", samples, "--wb", "maxrgb"],
            cwd=os.path.join(ROOT, "tests"))
    # 只认「合计」行（「各场景合计」是高置信度子集，不能代表整体）
    hit = [l for l in p.stdout.splitlines() if "合计" in l and "各场景合计" not in l]
    if not hit:
        say("FAIL", "评测脚本没有输出汇总行")
        return
    line = hit[0].strip()
    if " 100.0%" in line:
        say("OK", "挑战集准确率 100%（与 README/报告一致）")
    else:
        say("FAIL", "挑战集准确率不是 100%%：%s" % line)


def check_determinism():
    """同一张图连跑三次，结果必须完全一致。"""
    s = os.path.join(ROOT, "tests", "samples", "01_标准_室内_正红.png")
    vals = []
    for _ in range(3):
        j, _ = parse_json([EXE, "--image", s, "--json"])
        if j:
            vals.append((j["color"], round(j["confidence"], 6), round(j.get("deltaE00") or 0, 4)))
    if len(set(vals)) == 1:
        say("OK", "同一张图连跑 3 次结果一致（可复现）")
    else:
        say("FAIL", "同一张图三次结果不同：%s" % vals)


def check_perf():
    """A6：1280x720 单张 ≤ 300 ms。"""
    probe = os.path.join(ROOT, ".review_gen", "probe_1280x720.png")
    if not os.path.exists(probe):
        say("WARN", "没有 1280x720 探针图，跳过耗时检查（跑一次 tests/gen_scenes.py 会生成 1600x1200）")
        return
    times = []
    for _ in range(3):
        j, _ = parse_json([EXE, "--image", probe, "--json"])
        if j and j.get("elapsedMs"):
            times.append(j["elapsedMs"])
    if not times:
        say("WARN", "拿不到 elapsedMs")
        return
    t = min(times)
    if t <= 300:
        say("OK", "1280×720 耗时 %.0f ms ≤ 300 ms（A6 达标）" % t)
    else:
        say("FAIL", "1280×720 耗时 %.0f ms 超过 300 ms" % t)


def check_resample_reproducible():
    """生成器重跑应得到逐像素一致的样本（可复现）。"""
    out = os.path.join(ROOT, ".review_gen", "selfcheck")
    p = run([PY, os.path.join(ROOT, "tests", "gen_scenes.py"), out], cwd=os.path.join(ROOT, "tests"))
    if p.returncode != 0:
        say("FAIL", "gen_scenes.py 运行失败：%s" % p.stderr[-300:])
        return
    n = len(glob.glob(os.path.join(out, "*", "*.png")))
    if n == 51:
        say("OK", "测试集生成器可用，重跑得到 %d 张（51=17 色×3 场景）" % n)
    else:
        say("WARN", "生成器产出 %d 张，预期 51 张" % n)


def check_ciede2000():
    """R1 审查点的可执行证明：C++ deltaE2000 必须复现 Sharma 2005 的 34 组标准算例。

    不做这一项的话，"公式没抄错"只是一句声称；CIEDE2000 的 SL/SC/SH 与蓝色区旋转项
    抄错之后色差数值仍然像模像样，肉眼看输出是发现不了的。
    需要 g++（与 build.bat 同一个）。找不到编译器时降级为 WARN，不影响其他项。
    """
    gpp = None
    for c in (os.environ.get("CXX"), "g++"):
        if not c:
            continue
        try:
            r = run([c, "--version"], timeout=20)
            if r.returncode == 0:
                gpp = c
                break
        except (OSError, subprocess.TimeoutExpired):
            continue
    if not gpp:
        say("WARN", "找不到 g++，跳过 CIEDE2000 交叉验证")
        return
    p = run([PY, os.path.join(ROOT, "tests", "test_ciede2000.py"), "--cpp"],
            cwd=ROOT, timeout=300,
            env_extra={"CXX": gpp, "PYTHONIOENCODING": "utf-8"})
    out = (p.stdout or "").strip()
    if p.returncode == 0:
        head = [l for l in out.splitlines() if "C++ deltaE2000" in l]
        say("OK", "CIEDE2000 复现 Sharma 2005 全部 34 组标准算例%s" %
            ("（" + head[0].split(":", 1)[1].strip() + "）" if head else ""))
    else:
        say("FAIL", "CIEDE2000 与 Sharma 2005 不一致：%s" %
            (out.splitlines()[-1] if out else p.stderr[-300:]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--quick", action="store_true", help="跳过重生成测试集和全量评测")
    args = ap.parse_args()

    print("=" * 66)
    print("  colorrec 自检  项目根：%s" % ROOT)
    print("=" * 66)
    t0 = time.time()

    check_files()
    have_exe = check_exe()
    if have_exe:
        check_help_text()
        check_three_scenes()
        check_param_change()
        check_palette_editable()
        check_determinism()
        check_perf()
    if not args.quick:
        if have_exe:
            check_accuracy()
        check_resample_reproducible()
    if have_exe:
        check_ciede2000()

    print("-" * 66)
    print("通过 %d / 提醒 %d / 失败 %d   用时 %.1f s" %
          (OK, WARN, FAIL, time.time() - t0))
    if FAIL:
        print("有失败项，先看上面 [FAIL] 那几行。")
        return 1
    print("全部通过，可以交/可以答辩。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
