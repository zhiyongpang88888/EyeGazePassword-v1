#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成一个随机噪声测试视频（仓库里没有 data/test.avi 时的冒烟测试兜底）。

用法：python tools/make_test_video.py 输出路径
"""
import sys

import cv2
import numpy as np


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "smoke.avi"
    w, h, fps, n = 320, 240, 20, 60
    writer = cv2.VideoWriter(out, cv2.VideoWriter_fourcc(*"MJPG"), fps, (w, h))
    if not writer.isOpened():
        print("cannot open VideoWriter for " + out, file=sys.stderr)
        return 1
    rng = np.random.default_rng(0)
    for _ in range(n):
        writer.write(rng.integers(0, 255, size=(h, w, 3), dtype=np.uint8))
    writer.release()
    print("wrote " + out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
