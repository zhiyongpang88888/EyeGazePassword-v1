#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""读取所有 PR 下的「自动评分」评论，生成 SCOREBOARD.md 排行榜。

由 .github/workflows/leaderboard.yml 调用（每天定时 / 手动触发）。
需要环境变量：GITHUB_TOKEN、GITHUB_REPOSITORY。
"""
import json
import os
import re
import sys
import urllib.request
from datetime import datetime, timezone

DATA_MARKER = "<!-- auto-grade-data:"

# Windows 本地运行时控制台可能是 cp1252/GBK，中文 print 崩溃，统一切 UTF-8
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass


def api_get(path):
    token = os.environ.get("GITHUB_TOKEN", "")
    req = urllib.request.Request(
        "https://api.github.com" + path,
        headers={
            "Accept": "application/vnd.github+json",
            "Authorization": "Bearer " + token,
            "User-Agent": "eyegaze-leaderboard",
        },
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.load(resp)


def paginate(path):
    out, page = [], 1
    sep = "&" if "?" in path else "?"
    while page <= 20:
        batch = api_get("{}{}per_page=100&page={}".format(path, sep, page))
        out.extend(batch)
        if len(batch) < 100:
            break
        page += 1
    return out


def find_grade(comments):
    """从最新往回找机器人发的评分数据 JSON。"""
    for c in reversed(comments):
        body = c.get("body") or ""
        user = c.get("user") or {}
        if DATA_MARKER in body and user.get("type") == "Bot":
            m = re.search(re.escape(DATA_MARKER) + r"(\{[^}]*\})", body)
            if m:
                try:
                    return json.loads(m.group(1)), c.get("updated_at", "")
                except ValueError:
                    continue
    return None, ""


def status_cell(pr):
    if pr.get("merged_at"):
        return "🟣 已合并"
    if pr.get("state") == "open":
        return "🟢 待评审"
    return "🔴 已关闭"


def main():
    repo = os.environ["GITHUB_REPOSITORY"]
    prs = paginate("/repos/{}/pulls?state=all&sort=updated&direction=desc".format(repo))

    rows = []
    for pr in prs:
        head_ref = ((pr.get("head") or {}).get("ref")) or ""
        if head_ref.startswith("test/"):
            continue  # 跳过教师的自检 PR，不进排行榜
        comments = paginate("/repos/{}/issues/{}/comments".format(repo, pr["number"]))
        grade, updated = find_grade(comments)
        rows.append({"pr": pr, "grade": grade, "updated": updated or pr["updated_at"]})

    # 有分数的按分数排前面，没分数的排后面
    rows.sort(
        key=lambda r: (
            r["grade"]["score"] if r["grade"] and r["grade"].get("score", -1) >= 0 else -1
        ),
        reverse=True,
    )

    now = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
    lines = [
        "# 🏆 自动评分排行榜",
        "",
        "> 由 GitHub Actions 自动生成（更新时间：{}）；".format(now),
        "> 分数来自各 PR 下的「🤖 自动评分」评论。未评分的 PR 排在最后。",
        "",
        "| 排名 | 学生 | PR | 状态 | 总分 | 编译 | 警告分 | 冒烟 | 扩展 | 文档 | 评分时间 |",
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |",
    ]

    ranked = 0
    for r in rows:
        pr = r["pr"]
        grade = r["grade"]
        link = "[#{}]({})".format(pr["number"], pr["html_url"])
        author = pr["user"]["login"]
        if grade:
            ranked += 1
            cells = [
                str(ranked),
                author,
                link,
                status_cell(pr),
                "**{}**".format(grade.get("score", "—")),
                str(grade.get("build", "—")),
                str(grade.get("warn", "—")),
                str(grade.get("smoke", "—")),
                str(grade.get("ext", "—")),
                str(grade.get("doc", "—")),
                r["updated"][:16].replace("T", " "),
            ]
        else:
            cells = ["—", author, link, status_cell(pr), "未评分", "—", "—", "—", "—", "—", "—"]
        lines.append("| " + " | ".join(cells) + " |")

    if not rows:
        lines.append("| — | （暂无 PR） | — | — | — | — | — | — | — | — | — |")

    lines += [
        "",
        "---",
        "",
        "**评分构成**：编译 30 + 警告 10 + 冒烟 30 + 扩展 20 + 文档 10 = 100 分（客观自动分，建议占总评 70%）。",
        "",
    ]

    content = "\n".join(lines)
    with open("SCOREBOARD.md", "w", encoding="utf-8") as f:
        f.write(content)

    summary_path = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary_path:
        with open(summary_path, "a", encoding="utf-8") as f:
            f.write(content + "\n")

    print("SCOREBOARD.md 已生成，共 {} 个 PR，{} 个已评分".format(len(rows), ranked))
    return 0


if __name__ == "__main__":
    sys.exit(main())
