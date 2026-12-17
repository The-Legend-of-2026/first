"""
批量评测：跑 --wb 不同方式 × 三场景，输出准确率 / 拒答率 / 跨场景一致性。

用法：
    python run_eval.py --exe ../build/colorrec.exe --samples samples
    python run_eval.py --exe ../build/colorrec.exe --wb gray --wb card
"""
import argparse
import csv
import json
import os
import subprocess
import sys
from collections import defaultdict

SCENE_LABEL = {"outdoor": "白天室外", "indoor": "白天室内昏暗", "night": "夜晚路灯下"}


def run_one(exe, img, wb, extra):
    cmd = [exe, "--image", img, "--wb", wb, "--json"] + extra
    p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8")
    if p.returncode not in (0, 3):
        raise RuntimeError("运行失败 %s\n%s\n%s" % (img, p.stdout, p.stderr))
    try:
        return json.loads(p.stdout)
    except json.JSONDecodeError:
        raise RuntimeError("JSON 解析失败 %s\n%s" % (img, p.stdout[:500]))


def pct(a, b):
    return 100.0 * a / b if b else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--samples", default="samples")
    ap.add_argument("--wb", action="append", default=None)
    ap.add_argument("--extra", default="", help="额外参数，如 '--no-lrel'")
    ap.add_argument("--out", default="")
    ap.add_argument("--record", default="", help="按 D3 字段导出测试记录表 CSV")
    args = ap.parse_args()

    wb_list = args.wb or ["gray", "card", "none"]
    extra = args.extra.split() if args.extra.strip() else []

    labels = os.path.join(args.samples, "labels.csv")
    if not os.path.exists(labels):
        sys.exit(
            "找不到 %s\n"
            "交付包里 tests/samples 只放了 6 张预览样张，不含 labels.csv；\n"
            "评测用的 51 张样本集需要用生成器现生成（同机重跑逐像素一致）：\n"
            "    python gen_scenes.py samples          :: 标准集\n"
            "    python gen_scenes.py hard --hard      :: 挑战集\n"
            "然后再跑本脚本。详见 README 第一节。\n" % labels)
    rows = list(csv.DictReader(open(labels, encoding="utf-8")))
    if not rows:
        sys.exit("%s 为空" % labels)

    # 灰卡位置：生成脚本里固定画在右下角，1600x1200 下的坐标
    card = ["--card", "1310,970,220,160"]

    results = {}
    for wb in wb_list:
        res = []
        for r in rows:
            img = os.path.join(args.samples, r["file"])
            opt = card if wb == "card" else []
            try:
                j = run_one(args.exe, img, wb, opt + extra)
            except RuntimeError as e:
                print(e, file=sys.stderr)
                sys.exit(1)
            res.append(dict(sid=r.get("sample_id", ""), file=r["file"],
                            truth=r["truth"], scene=r["scene"], note=r["note"],
                            pred=j["color"], decided=j["decided"],
                            conf=j["confidence"], de=j["deltaE00"],
                            runner=j.get("runnerUp", ""), reason=j.get("reason", ""),
                            mixed=j.get("sampling", {}).get("mixed", False),
                            L=j["lab"]["L"], C=j["lab"]["C"], Lrel=j["relativeLightness"]))
        results[wb] = res

    # ---------------- 汇总
    lines = []
    def emit(s=""):
        print(s)
        lines.append(s)

    emit("=" * 78)
    emit("评测结果  样本数 %d   额外参数: %s" % (len(rows), args.extra or "(无)"))
    emit("=" * 78)

    header = "%-8s %-10s %8s %8s %8s %8s" % ("白平衡", "场景", "正确", "总数", "准确率", "拒答")
    emit(header)
    emit("-" * 78)

    summary = {}
    for wb, res in results.items():
        for scene in ["outdoor", "indoor", "night"]:
            sub = [x for x in res if x["scene"] == scene]
            ok = sum(1 for x in sub if x["decided"] and x["pred"] == x["truth"])
            abst = sum(1 for x in sub if not x["decided"])
            emit("%-8s %-10s %8d %8d %7.1f%% %8d" %
                 (wb, SCENE_LABEL[scene], ok, len(sub), pct(ok, len(sub)), abst))
        ok = sum(1 for x in res if x["decided"] and x["pred"] == x["truth"])
        abst = sum(1 for x in res if not x["decided"])
        emit("%-8s %-10s %8d %8d %7.1f%% %8d" % (wb, "合计", ok, len(res), pct(ok, len(res)), abst))
        emit("-" * 78)
        summary[wb] = dict(ok=ok, total=len(res), abst=abst,
                           conf=[x for x in res if x["conf"] >= 0.6])

    # ---------------- 高置信度子集
    emit("高置信度子集（confidence ≥ 0.6）")
    emit(header)
    emit("-" * 78)
    for wb, s in summary.items():
        hi = s["conf"]
        ok = sum(1 for x in hi if x["decided"] and x["pred"] == x["truth"])
        emit("%-8s %-10s %8d %8d %7.1f%% %8d" % (wb, "各场景合计", ok, len(hi), pct(ok, len(hi)), 0))
    emit("=" * 78)

    # ---------------- 跨场景一致性
    # 同一块布在三种光下是否得到同一个颜色名。这个指标不依赖命名口径，
    # 是"颜色恒常性"的客观度量，也是本方案最该赢的地方。
    emit("")
    emit("跨场景一致性（同一衣物在 3 种光下结果是否一致）")
    emit("-" * 78)
    for wb, res in results.items():
        by_note = defaultdict(list)
        for x in res:
            by_note[x["note"]].append(x["pred"])
        stable = sum(1 for k, v in by_note.items() if len(set(v)) == 1)
        emit("%-8s %d/%d 件保持一致 (%.1f%%)" %
             (wb, stable, len(by_note), pct(stable, len(by_note))))

        # 列出不一致的具体案例，直接可以写进失败分析
        for k, v in by_note.items():
            if len(set(v)) > 1:
                emit("        × %s: %s" % (k, " / ".join(v)))
    emit("=" * 78)

    # ---------------- 逐样本明细
    emit("")
    emit("逐样本明细")
    for wb, res in results.items():
        emit("")
        emit("[%s]" % wb)
        emit("%-26s %-10s %-6s %-6s %5s %5s %6s" %
             ("文件", "场景", "标准", "判定", "置信", "ΔE00", "L*"))
        for x in res:
            mark = " " if (x["decided"] and x["pred"] == x["truth"]) else "×"
            emit("%s%-25s %-10s %-6s %-6s %5.2f %5.2f %6.1f" %
                 (mark, x["note"][:24], SCENE_LABEL[x["scene"]], x["truth"],
                  x["pred"], x["conf"], x["de"], x["L"]))

    # ---------------- 按任务书 D3 字段导出测试记录表
    # 样本编号 / 场景 / 标准颜色 / 程序输出 / 是否正确 / 失败原因 / 备注
    if args.record:
        import io
        with open(args.record, "w", encoding="utf-8-sig", newline="") as f:
            w = csv.writer(f)
            w.writerow(["样本编号", "文件", "场景", "标准颜色", "程序输出",
                        "是否正确", "色差ΔE00", "置信度", "失败原因", "备注"])
            for x in results[wb_list[0]]:
                ok = x["decided"] and x["pred"] == x["truth"]
                if ok:
                    cause = ""
                elif not x["decided"]:
                    cause = "拒答：" + (x["reason"] or "置信度不足")
                else:
                    cause = "误判为「%s」，与「%s」混淆" % (x["pred"], x["runner"])
                remark = x["note"]
                if x["mixed"]:
                    remark += "；取样框内混有多种颜色"
                w.writerow([x["sid"], x["file"], SCENE_LABEL[x["scene"]], x["truth"],
                            x["pred"], "是" if ok else "否",
                            "%.2f" % x["de"], "%.2f" % x["conf"], cause, remark])
        print("\n测试记录表 ->", args.record)

    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write("\n".join(lines))
        print("写入", args.out)


if __name__ == "__main__":
    main()
