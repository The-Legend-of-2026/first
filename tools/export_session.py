"""
导出 D8「AI 会话原始记录」。

任务书要求 D8 提交**完整不删减**的会话原始记录，并能还原"如何指挥 AI、如何审查 AI、
如何做决策"。所以这里导出两份东西，缺一不可：

  1. 会话原始记录-原始.jsonl   —— WorkBuddy 落盘的原始会话文件，逐字节复制，不作任何处理。
                                  这一份是"完整不删减"的依据。
  2. 会话原始记录-可读版.md     —— 同一份记录的渲染版：按对话顺序列出你的每条指令、
                                  AI 的文字回复、每一次工具调用及其输出（输出过长处标注已截断，
                                  完整内容见 jsonl）。这一份是给老师看的。
  3. 关键决策标注表.md          —— 把 39 条用户指令按顺序列成时间轴，留一列给你标注
                                  "这一条对应哪个关键决策（docs/02 的 K 编号）"和
                                  "AI 在这里犯了什么错（docs/03 的 E 编号）"。

用法（在项目根目录）：
    python tools\\export_session.py

默认自动在 %USERPROFILE%\\.workbuddy\\projects\\ 下查找本项目对应的会话文件，
也可以用 --session 显式指定。多次会话时用 --session 逐个导出。
"""
import argparse
import datetime
import glob
import json
import os
import re
import shutil
import sys

MAX_TOOL_OUT = 1200      # 可读版里单条工具输出的截断长度
MAX_ASSISTANT = 100000   # AI 回复基本不截断


def find_default_sessions():
    """在 WorkBuddy 的 projects 目录里找本项目（目录名带"颜色识别"）的会话文件。"""
    base = os.path.join(os.path.expanduser("~"), ".workbuddy", "projects")
    if not os.path.isdir(base):
        return []
    hits = []
    for d in os.listdir(base):
        if "颜色识别" in d or "color" in d.lower():
            hits += glob.glob(os.path.join(base, d, "*.jsonl"))
    # file-rollback.ndjson 是文件回滚记录，不是会话正文
    return [h for h in hits if not h.endswith(".file-rollback.ndjson")]


def ts(ms):
    if not ms:
        return ""
    return datetime.datetime.fromtimestamp(ms / 1000).strftime("%Y-%m-%d %H:%M:%S")


def text_of(parts):
    out = []
    for p in parts or []:
        if p.get("type") in ("input_text", "output_text", "text"):
            out.append(p.get("text", ""))
    return "".join(out)


def strip_reminder(s):
    """去掉 WorkBuddy 注入的 <system-reminder> 包裹，只留学生真正输入的文字。"""
    if "<user_query>" in s:
        a = s.find("<user_query>") + len("<user_query>")
        b = s.find("</user_query>")
        if b > a:
            return s[a:b].strip()
    return re.sub(r"<[^>]+>", "", s).strip()


def summarize_call(name, args):
    """把工具调用压成一行，方便在记录里读。"""
    if isinstance(args, str):
        try:
            args = json.loads(args)
        except Exception:
            return "%s(%s)" % (name, args[:200])
    if not isinstance(args, dict):
        return "%s(%s)" % (name, args)
    keep = []
    for k, v in args.items():
        if isinstance(v, str) and len(v) > 160:
            v = v[:160] + "…"
        elif isinstance(v, (dict, list)):
            v = json.dumps(v, ensure_ascii=False)[:160]
        keep.append("%s=%s" % (k, v))
    return "%s(%s)" % (name, ", ".join(keep))


def render(session_path, out_dir):
    records = []
    with open(session_path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                records.append(json.loads(line))
            except json.JSONDecodeError:
                continue

    stem = os.path.splitext(os.path.basename(session_path))[0]
    raw_dst = os.path.join(out_dir, "会话原始记录-原始.jsonl")
    shutil.copyfile(session_path, raw_dst)

    md = []
    def w(s=""):
        md.append(s)

    user_no = 0
    tool_no = 0
    timeline = []
    w("# AI 会话原始记录（可读版）")
    w()
    w("> 本文件由 `tools/export_session.py` 从 WorkBuddy 的原始会话文件渲染而来。")
    w("> **原始文件（逐字节未删减）**：`会话原始记录-原始.jsonl`，共 %d 条记录。" % len(records))
    w("> 渲染规则：去掉平台注入的 `task-notification` 之类的壳，保留你的每条指令原文、")
    w("> AI 的每段回复、每次工具调用与输出。工具输出超过 %d 字处标注「已截断」，" % MAX_TOOL_OUT)
    w("> 完整内容以 jsonl 为准 —— **渲染版的截断是排版，不是删减原始记录**。")
    w()
    w("---")
    w()

    for d in records:
        t = d.get("type")
        when = ts(d.get("timestamp"))
        if t == "message":
            role = d.get("role")
            body = text_of(d.get("content"))
            if role == "user":
                body = strip_reminder(body)
                if not body:
                    continue
                user_no += 1
                timeline.append((user_no, when, body))
                w("## 【指令 %02d】 %s" % (user_no, when))
                w()
                w("**我输入：**")
                w()
                w("```text")
                w(body)
                w("```")
                w()
            else:
                if not body:
                    continue
                w("**AI 回复（%s）：**" % when)
                w()
                body = body if len(body) <= MAX_ASSISTANT else body[:MAX_ASSISTANT] + "\n…（已截断）"
                w(body if len(body) < 4000 else "```text\n" + body + "\n```")
                w()
        elif t == "reasoning":
            n = sum(len(p.get("text", "")) for p in (d.get("rawContent") or []))
            if n:
                w("<sub>（深度思考 %d 字，内容见 jsonl 原文）</sub>" % n)
                w()
        elif t == "function_call":
            tool_no += 1
            name = d.get("name") or (d.get("providerData") or {}).get("tool") or "tool"
            args = d.get("arguments") or (d.get("providerData") or {}).get("arguments") or {}
            w("<details><summary>工具调用 #%d  %s</summary>" % (tool_no, when))
            w()
            w("```text")
            w(summarize_call(name, args))
            w("```")
            w()
            w("</details>")
            w()
        elif t == "function_call_result":
            out = d.get("output") or {}
            txt = out.get("text", "") if isinstance(out, dict) else str(out)
            status = d.get("status", "")
            if len(txt) > MAX_TOOL_OUT:
                txt = txt[:MAX_TOOL_OUT] + "\n…（已截断 %d 字，完整内容见 jsonl）" % (len(txt) - MAX_TOOL_OUT)
            w("> 结果（%s）：" % status)
            w(">")
            for ln in txt.splitlines():
                w("> " + ln)
            w(">")
            w()

    md_path = os.path.join(out_dir, "会话原始记录-可读版.md")
    with open(md_path, "w", encoding="utf-8") as f:
        f.write("\n".join(md))

    # ---- 时间轴标注表
    tl = []
    tl.append("# 会话指令时间轴（D5 / D8 关键决策标注用）")
    tl.append("")
    tl.append("> 任务书 D8 要求「能还原学生如何指挥 AI、如何审查、如何决策」。")
    tl.append("> 这张表把全部指令按顺序排好，最后两列由**组员**填写 —— 它同时是 D5 关键决策日志的索引。")
    tl.append("")
    tl.append("| # | 时间 | 我的指令（原文） | 对应关键决策 K | 对应 Agent 错误 E | AI 是否照做 | 备注 |")
    tl.append("|---|---|---|---|---|---|---|")
    for no, when, body in timeline:
        b = body.replace("\n", " ").replace("|", "\\|")
        if len(b) > 90:
            b = b[:90] + "…"
        tl.append("| %d | %s | %s | | | | |" % (no, when, b))
    tl.append("")
    tl.append("K 编号见 `docs/02-关键决策.md`，E 编号见 `docs/03-Agent错误日志.md`。")
    tl.append("「AI 是否照做」填：完全照做 / 部分照做 / 我否掉了它 —— 第三种最有说服力。")
    tl_path = os.path.join(out_dir, "关键决策标注表.md")
    with open(tl_path, "w", encoding="utf-8") as f:
        f.write("\n".join(tl))

    print("原始记录  -> %s (%d 条)" % (raw_dst, len(records)))
    print("可读版    -> %s (%d 字)" % (md_path, os.path.getsize(md_path)))
    print("标注表    -> %s (%d 条指令)" % (tl_path, len(timeline)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--session", default="", help="会话 jsonl 路径；不填则自动查找")
    ap.add_argument("--out", default=os.path.join("docs", "d8"))
    args = ap.parse_args()

    sessions = [args.session] if args.session else find_default_sessions()
    if not sessions:
        sys.exit("没有找到会话文件。请用 --session 指定 WorkBuddy 会话 .jsonl 的路径。")

    os.makedirs(args.out, exist_ok=True)
    for s in sessions:
        print("== 导出", s)
        render(s, args.out)


if __name__ == "__main__":
    main()
