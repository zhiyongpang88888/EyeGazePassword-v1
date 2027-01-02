#include "PupilLocator.h"
#include <algorithm>
#include <cmath>

// 瞳孔定位：Hough 圆检测为主，最暗点为兜底。
// 瞳孔近似圆形，且比周围虹膜更暗；HoughCircles 能精确定位圆心，
// 对眼球转动的分辨率远高于"全局最暗点"（后者容易被眼睑阴影、反光带偏）。
PupilResult PupilLocator::locate(const cv::Mat& eyeBGR) {
    PupilResult r;
    if (eyeBGR.empty())
        return r;

    cv::Mat gray;
    cv::cvtColor(eyeBGR, gray, cv::COLOR_BGR2GRAY);

    // 放大 2 倍，提升小 ROI 的定位分辨率（瞳孔在 24x24 的眼睛框里只占十几个像素）
    cv::Mat g;
    cv::resize(gray, g, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);

    // 去噪：NL-means 在压制传感器噪声的同时保留瞳孔圆边缘，
    // 比单纯中值/高斯滤波更不容易把圆边糊掉（噪声大时 Hough 仍能命中）
    cv::fastNlMeansDenoising(g, g, 7, 7, 21);

    // 直方图均衡化提升对比度，让瞳孔与虹膜的灰度差更明显
    cv::equalizeHist(g, g);

    // Hough 圆检测：按眼睛尺寸估算半径范围（瞳孔直径约眼宽的 1/5 ~ 7/10）
    const int w = g.cols, h = g.rows;
    const int minR = std::max(3, (int)(std::min(w, h) * 0.12));
    const int maxR = std::max(minR + 2, (int)(std::min(w, h) * 0.30));

    std::vector<cv::Vec3f> circles;
    // 累加器阈值 16：比 18 更敏感，暗眼/低对比也能命中；误检靠下面的暗度打分筛掉
    cv::HoughCircles(g, circles, cv::HOUGH_GRADIENT, 1.0,
                     (double)(std::min(w, h) / 4),
                     100.0, 16.0, minR, maxR);

    if (!circles.empty()) {
        // 候选里有真瞳孔，也有眼睑/眼裂边缘的误检圆；瞳孔是最暗的，
        // 所以按"圆内平均灰度最暗"挑，而不是单纯挑半径最大的。
        cv::Vec3f best = circles[0];
        double bestDark = 1e9;
        for (const auto& c : circles) {
            int cx = (int)std::lround(c[0]), cy = (int)std::lround(c[1]);
            int rr = std::max(2, (int)std::lround(c[2] * 0.6f));   // 取圆内 60% 区域
            int x1 = std::max(0, cx - rr), x2 = std::min(w, cx + rr + 1);
            int y1 = std::max(0, cy - rr), y2 = std::min(h, cy + rr + 1);
            if (x2 <= x1 || y2 <= y1) continue;
            double dark = cv::mean(g(cv::Rect(x1, y1, x2 - x1, y2 - y1)))[0];
            if (dark < bestDark) { bestDark = dark; best = c; }
        }

        r.center = cv::Point2f(best[0] * 0.5f, best[1] * 0.5f);  // 缩回原尺寸
        r.radius = best[2] * 0.5f;
        r.normalized = cv::Point2f(r.center.x / (float)gray.cols,
                                   r.center.y / (float)gray.rows);
        r.found = true;
        r.viaHough = true;
        return r;
    }

    // 兜底：Hough 找不到圆（模糊、反光、半闭眼等）时退化为"最暗点"
    cv::GaussianBlur(g, g, cv::Size(5, 5), 0);
    double minVal = 0, maxVal = 0;
    cv::Point minLoc, maxLoc;
    cv::minMaxLoc(g, &minVal, &maxVal, &minLoc, &maxLoc);
    r.center = cv::Point2f(minLoc.x * 0.5f, minLoc.y * 0.5f);
    r.normalized = cv::Point2f(r.center.x / (float)gray.cols,
                               r.center.y / (float)gray.rows);
    r.radius = 0.0f;
    r.found = true;
    r.viaHough = false;
    return r;
}
