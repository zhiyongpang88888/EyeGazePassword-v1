#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""EyeGazePassword 自动评分脚本（由 .github/workflows/grade.yml 调用）。

评分构成（总分 100）：
  编译通过 30 + 编译警告 10 + 冒烟测试 30 + 扩展代码 20 + 文档 10

- PR 模式（有 PR_NUMBER）：调 GitHub API 统计改动，生成 score.md 供机器人评论；
- push 模式（无 PR_NUMBER）：只做合并后复检，写入 Job Summary。
"""
import argparse
import json
import os
import re
import sys
import urllib.request

MARKER = "<!-- auto-grade -->"
DATA_MARKER = "<!-- auto-grade-data:"

# Windows CI 控制台默认 cp1252/GBK，中文 print 会直接抛 UnicodeEncodeError，
# 统一把标准输出切到 UTF-8（GitHub 日志按 UTF-8 显示）
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass

# 分项满分
FULL = {"build": 30, "warn": 10, "smoke": 30, "ext": 20, "doc": 10}


def read_status(path):
    """构建/冒烟步骤写入的状态文件：'0' 表示成功。"""
    try:
        with open(path, "r", encoding="ascii", errors="ignore") as f:
            return f.read().strip() == "0"
    except OSError:
        return False


def read_text(path):
    try:
        raw = open(path, "rb").read()
    except OSError:
        return ""
    # PowerShell 的 Tee-Object 可能写 UTF-16，MSBuild 可能是 ANSI/UTF-8，
    # 统一识别 BOM / 空字节后再解码，避免中文/标记解析失败
    if raw[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return raw.decode("utf-16", errors="replace")
    if raw[:3] == b"\xef\xbb\xbf":
        return raw.decode("utf-8-sig", errors="replace")
    if raw.count(b"\x00") > max(1, len(raw) // 4):
        return raw.decode("utf-16-le", errors="replace")
    return raw.decode("utf-8", errors="replace")


def count_warnings(text):
    # MSBuild 日志形如: src\main.cpp(12): warning C4996: ...
    return len(re.findall(r"\bwarning\s+[A-Za-z]+\d+", text, re.IGNORECASE))


def api_get(path):
    token = os.environ.get("GITHUB_TOKEN", "")
    req = urllib.request.Request(
        "https://api.github.com" + path,
        headers={
            "Accept": "application/vnd.github+json",
            "Authorization": "Bearer " + token,
            "User-Agent": "eyegaze-auto-grader",
        },
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.load(resp)


def fetch_pr_files(number):
    """分页拉取 PR 改动的文件列表（最多 10 页 = 1000 个文件）。"""
    files, page = [], 1
    while page <= 10:
        batch = api_get(
            "/repos/{}/pulls/{}/files?per_page=100&page={}".format(
                os.environ["GITHUB_REPOSITORY"], number, page
            )
        )
        files.extend(batch)
        if len(batch) < 100:
            break
        page += 1
    return files


def append_step_summary(markdown):
    path = os.environ.get("GITHUB_STEP_SUMMARY")
    if path:
        with open(path, "a", encoding="utf-8") as f:
            f.write(markdown + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-log", default="build.log")
    ap.add_argument("--build-status", default="build.status")
    ap.add_argument("--smoke-log", default="smoke.log")
    ap.add_argument("--smoke-status", default="smoke.status")
    args = ap.parse_args()

    build_log = read_text(args.build_log)
    smoke_log = read_text(args.smoke_log)

    # ---------- 编译 ----------
    build_ok = read_status(args.build_status)
    build_score = FULL["build"] if build_ok else 0

    # ---------- 警告：0~5 个满分，之后每个扣 1 分 ----------
    warnings = count_warnings(build_log)
    warn_score = FULL["warn"] if warnings <= 5 else max(0, FULL["warn"] - (warnings - 5))

    # ---------- 冒烟测试 ----------
    frames = 0
    m = re.search(r"processed\s+(\d+)\s+frames", smoke_log)
    if m:
        frames = int(m.group(1))
    smoke_ok = (
        read_status(args.smoke_status)
        and "[INFO] cascades loaded" in smoke_log
        and "[ERROR]" not in smoke_log
        and frames >= 10
    )
    smoke_score = FULL["smoke"] if smoke_ok else 0

    # ---------- PR 模式：扩展代码 + 文档 ----------
    pr_number = os.environ.get("PR_NUMBER", "").strip()
    run_url = os.environ.get("RUN_URL", "")
    ext_score = doc_score = None
    added = files_n = 0
    readme_changed = new_md = False
    api_error = ""

    if pr_number:
        try:
            files = fetch_pr_files(int(pr_number))
            files_n = len(files)
            added = sum(
                f.get("additions", 0)
                for f in files
                if f["filename"].startswith(("src/", "tools/"))
            )
            ext_score = min(FULL["ext"], round(FULL["ext"] * added / 120))
            readme_changed = any(f["filename"] == "README.md" for f in files)
            new_md = any(
                f["filename"].lower().endswith(".md") and f.get("status") == "added"
                for f in files
            )
            doc_score = min(
                FULL["doc"],
                (5 if readme_changed else 0) + (5 if new_md else 0),
            )
        except Exception as e:  # API 失败不应让整个评分崩溃
            api_error = str(e)
            print("::warning::获取 PR 文件列表失败: {}".format(e), file=sys.stderr)

    # ---------- 汇总 ----------
    total = (
        build_score
        + warn_score
        + smoke_score
        + (ext_score or 0)
        + (doc_score or 0)
    )

    build_note = "✅ 编译成功" if build_ok else "❌ 编译失败，看 [日志](" + run_url + ")"
    smoke_note = (
        "✅ {} 帧处理正常，级联加载成功".format(frames)
        if smoke_ok
        else "❌ 未通过（处理 {} 帧）".format(frames)
    )
    if ext_score is None:
        ext_note = "⚠️ 无法统计" + ("（API: {}）".format(api_error) if api_error else "")
    else:
        ext_note = "src/tools 新增 {} 行（120 行满分）".format(added)
    if doc_score is None:
        doc_note = "⚠️ 无法统计"
    else:
        parts = []
        if readme_changed:
            parts.append("README 已更新 +5")
        if new_md:
            parts.append("新增 Markdown 文档 +5")
        doc_note = "，".join(parts) if parts else "无文档改动"

    if pr_number:
        data = {
            "score": total,
            "build": build_score,
            "warn": warn_score,
            "smoke": smoke_score,
            "ext": ext_score if ext_score is not None else -1,
            "doc": doc_score if doc_score is not None else -1,
            "warnings": warnings,
            "added": added,
            "files": files_n,
        }
        body = "\n".join(
            [
                MARKER,
                DATA_MARKER + json.dumps(data, ensure_ascii=False) + " -->",
                "",
                "## 🤖 自动评分：**{}** / 100".format(total),
                "",
                "| 评分项 | 得分 | 满分 | 说明 |",
                "| --- | --- | --- | --- |",
                "| 编译通过（Release x64） | **{}** | {} | {} |".format(
                    build_score, FULL["build"], build_note
                ),
                "| 编译警告 | **{}** | {} | 共 {} 个（0~5 个满分，之后每个扣 1 分） |".format(
                    warn_score, FULL["warn"], warnings
                ),
                "| 冒烟测试 | **{}** | {} | {} |".format(
                    smoke_score, FULL["smoke"], smoke_note
                ),
                "| 扩展代码 | **{}** | {} | {} |".format(
                    ext_score if ext_score is not None else "—",
                    FULL["ext"],
                    ext_note,
                ),
                "| 文档 | **{}** | {} | {} |".format(
                    doc_score if doc_score is not None else "—",
                    FULL["doc"],
                    doc_note,
                ),
                "",
                "<details><summary>评分规则说明（点开）</summary>",
                "",
                "- 本分数为**客观自动分**，建议占总评 70%；报告质量、演示、创新性由教师人工评审（30%）。",
                "- 重新 push 后，本评论会**自动更新**（不会另开新评论刷屏）。",
                "- 刷行数（无意义代码、注释灌水）会在人工 Review 时扣分——PR 的每一行改动教师都能看到。",
                "- 想看详细日志：[本次 Actions 运行]({})".format(run_url),
                "",
                "</details>",
            ]
        )
        with open("score.md", "w", encoding="utf-8") as f:
            f.write(body + "\n")
        append_step_summary(body)
    else:
        # push 模式：合并后复检，不发评论
        summary = "\n".join(
            [
                "### 🔁 合并后复检",
                "",
                "- 编译（Release x64）：{}".format(build_note),
                "- 编译警告：{} 个（得分 {}/{}）".format(
                    warnings, warn_score, FULL["warn"]
                ),
                "- 冒烟测试：{}".format(smoke_note),
                "",
                "完整日志：[{}]({})".format("本次运行", run_url),
            ]
        )
        append_step_summary(summary)

    print("总分={} build={} warn={} smoke={} ext={} doc={} warnings={} added={}".format(
        total, build_score, warn_score, smoke_score, ext_score, doc_score, warnings, added
    ))
    return 0


if __name__ == "__main__":
    sys.exit(main())
