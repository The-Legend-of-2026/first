# -*- coding: utf-8 -*-
"""
count_tokens.py —— 从 D8 会话原始记录里统计 AI 的实际 token 用量

用途：D7「成本分摊明细」要求写清 AI 服务用量。WorkBuddy 的会话 jsonl 里
每次请求都带 usage，但它在 `providerData.usage` 下面，不是顶层 `usage`
（顶层那个字段不存在，直接找会得到 0 —— 这是个容易踩的坑）。

字段说明（providerData.usage）：
    requests              请求次数
    inputTokens           输入 token（含命中的缓存）
    outputTokens          输出 token（含思考过程）
    totalTokens           合计
    inputTokensDetails[]  其中 cached_tokens = 命中前缀缓存的输入 token
    outputTokensDetails[] 其中 reasoning_tokens = 已含在输出里的思考 token

用法：
    python tools\\count_tokens.py
    python tools\\count_tokens.py --json docs\\d8\\会话原始记录-原始.jsonl
"""

import argparse
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT = os.path.join(ROOT, "docs", "d8", "会话原始记录-原始.jsonl")


def fmt_ms(ms):
    """把毫秒时间戳换成 yyyy-mm-dd hh:mm:ss（本地时区）。"""
    import datetime
    return datetime.datetime.fromtimestamp(ms / 1000.0).strftime("%Y-%m-%d %H:%M:%S")


def tally(path):
    """逐行读 jsonl，累加 providerData.usage。返回统计字典。"""
    st = {
        "records": 0,          # 带 usage 的记录数
        "requests": 0,
        "input": 0,
        "output": 0,
        "total": 0,
        "cached": 0,
        "reasoning": 0,
        "models": {},
        "first": None,
        "last": None,
        "_first_ms": None,
        "_last_ms": None,
    }
    if not os.path.exists(path):
        return st

    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line)
            except ValueError:
                continue

            usage = (obj.get("providerData") or {}).get("usage")
            if not isinstance(usage, dict):
                continue

            st["records"] += 1
            st["requests"] += int(usage.get("requests") or 0)
            st["input"] += int(usage.get("inputTokens") or 0)
            st["output"] += int(usage.get("outputTokens") or 0)
            st["total"] += int(usage.get("totalTokens") or 0)

            for d in (usage.get("inputTokensDetails") or []):
                st["cached"] += int(d.get("cached_tokens") or 0)
            for d in (usage.get("outputTokensDetails") or []):
                st["reasoning"] += int(d.get("reasoning_tokens") or 0)

            model = (obj.get("providerData") or {}).get("model") or obj.get("model") or "?"
            st["models"][model] = st["models"].get(model, 0) + int(usage.get("totalTokens") or 0)

            ts = obj.get("timestamp")
            # jsonl 里的 timestamp 是毫秒整数，不是字符串
            if isinstance(ts, (int, float)) and ts > 0:
                if st["first"] is None or ts < st["_first_ms"]:
                    st["_first_ms"] = ts
                if st["last"] is None or ts > st["_last_ms"]:
                    st["_last_ms"] = ts
                st["first"] = st["_first_ms"]
                st["last"] = st["_last_ms"]
    return st


def main():
    ap = argparse.ArgumentParser(description="统计 D8 会话的 token 用量")
    ap.add_argument("--json", default=DEFAULT, help="会话原始记录 jsonl 路径")
    args = ap.parse_args()

    st = tally(args.json)
    if st["records"] == 0:
        print("[FAIL] 没找到任何 usage 记录。")
        print("       确认路径存在：%s" % args.json)
        print("       注意 usage 在 providerData.usage 下，不在顶层。")
        return 1

    miss = st["input"] - st["cached"]
    print("=" * 52)
    print("D8 会话 token 用量统计")
    print("=" * 52)
    print("文件            : %s" % os.path.basename(args.json))
    print("带 usage 的记录 : %d 条" % st["records"])
    print("请求次数        : %d" % st["requests"])
    print("-" * 52)
    print("输入 token      : {:,}".format(st["input"]))
    print("  其中缓存命中   : {:,}  ({:.1f}%)".format(
        st["cached"], st["cached"] / st["input"] * 100 if st["input"] else 0))
    print("  其中未命中     : {:,}".format(miss))
    print("输出 token      : {:,}".format(st["output"]))
    print("  其中思考过程   : {:,}".format(st["reasoning"]))
    print("合计 token      : {:,}".format(st["total"]))
    print("-" * 52)
    for m, v in sorted(st["models"].items(), key=lambda kv: -kv[1]):
        print("模型 %-24s %s token" % (m, format(v, ",")))
    if st["first"] and st["last"]:
        print("-" * 52)
        print("时间跨度        : %s  →  %s" % (fmt_ms(st["first"]), fmt_ms(st["last"])))
    print("=" * 52)
    print()
    print("口径：把每一条 providerData.usage 直接累加，不做去重。")
    print("      单次请求的 inputTokens 是「那一次实际送进去的量」，")
    print("      所以这个数反映的是真实计费口径，而不是「会话内容有多大」。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
