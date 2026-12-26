#include "GradientTracker.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <vector>

namespace grid {
namespace {
// 梯度阈值倍率（eyeLike 的 kGradientThreshold）
constexpr double kGradientThreshold = 50.0;

// 逐分量中值：偶数个取中间两个的平均
cv::Point2f medianOf(const std::deque<cv::Point2f>& history)
{
    if (history.empty()) return cv::Point2f(0.f, 0.f);
    std::vector<float> xs, ys;
    xs.reserve(history.size());
    ys.reserve(history.size());
    for (const auto& p : history) { xs.push_back(p.x); ys.push_back(p.y); }
    std::sort(xs.begin(), xs.end());
    std::sort(ys.begin(), ys.end());
    const size_t mid = xs.size() / 2;
    if (xs.size() % 2 == 1)
        return cv::Point2f(xs[mid], ys[mid]);
    return cv::Point2f((xs[mid - 1] + xs[mid]) * 0.5f, (ys[mid - 1] + ys[mid]) * 0.5f);
}

// 把与边界连通的"高分区域"从掩膜里排除：它们多半是眼睑线/眼角，真正的瞳孔中心在内部。
// 对应 eyeLike 的 floodKillEdges：先阈值化，再从 (0,0) 洪泛。
cv::Mat killBorderConnected(const cv::Mat& score, float ratio)
{
    double maxVal = 0;
    cv::minMaxLoc(score, nullptr, &maxVal);
    cv::Mat mask(score.size(), CV_8U, cv::Scalar(255));
    if (maxVal <= 0) return mask;

    const int rows = score.rows, cols = score.cols;
    const float thr = static_cast<float>(maxVal * ratio);
    std::vector<unsigned char> open(static_cast<size_t>(rows) * cols, 0);
    for (int y = 0; y < rows; ++y) {
        const float* row = score.ptr<float>(y);
        for (int x = 0; x < cols; ++x) {
            const bool border = (y == 0 || y == rows - 1 || x == 0 || x == cols - 1);
            if (row[x] >= thr || border) open[static_cast<size_t>(y) * cols + x] = 1;
        }
    }
    std::vector<unsigned char> killed(static_cast<size_t>(rows) * cols, 0);
    std::queue<int> q;
    q.push(0);
    killed[0] = 1;
    static const int dxs[4] = {1, -1, 0, 0};
    static const int dys[4] = {0, 0, 1, -1};
    while (!q.empty()) {
        const int idx = q.front(); q.pop();
        const int y = idx / cols, x = idx % cols;
        for (int k = 0; k < 4; ++k) {
            const int nx = x + dxs[k], ny = y + dys[k];
            if (nx < 0 || ny < 0 || nx >= cols || ny >= rows) continue;
            const int nidx = ny * cols + nx;
            if (killed[nidx] || !open[nidx]) continue;
            killed[nidx] = 1;
            q.push(nidx);
        }
    }
    for (int y = 0; y < rows; ++y) {
        uchar* m = mask.ptr<uchar>(y);
        for (int x = 0; x < cols; ++x)
            if (killed[static_cast<size_t>(y) * cols + x]) m[x] = 0;
    }
    return mask;
}
}

bool GazeTracker::load(const std::string& cascadeDir)
{
    // 人脸级联分类器（OpenCV 自带，训练好的 xml 文件）
    bool okFace = faceCascade_.load(cascadeDir + "/haarcascade_frontalface_alt2.xml");
    // 戴眼镜也能识别的眼睛分类器
    bool okEye  = eyeCascade_.load(cascadeDir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye)  // 退而求其次
        okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut)
{
    // 梯度法找眼球中心（Timm & Barth, "Accurate eye centre localisation by means of gradients"）。
    // 思路参考开源实现 eyeLike (github.com/trishume/eyeLike, MIT)：
    //   不是把所有暗像素求质心，而是找"所有梯度方向线交汇的那个点"。
    //   睫毛/眼睑阴影这种散乱的暗区不会把最高分推到别处。
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 8 || roi.height < 8) return false;

    // 仍排除眼框上方 20%（防眉毛）
    cv::Rect inner(roi.x, roi.y + roi.height * 2 / 10,
                   roi.width, roi.height * 8 / 10);
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 8 || inner.height < 8) return false;

    // 缩到固定宽度 50 像素：又快又稳（eyeLike 的 kFastEyeWidth）
    const int fastW = 50;
    const double scaleX = static_cast<double>(fastW) / inner.width;
    const int fastH = std::max(4, static_cast<int>(std::lround(inner.height * scaleX)));
    cv::Mat eye;
    cv::resize(gray(inner), eye, cv::Size(fastW, fastH), 0, 0, cv::INTER_AREA);

    // 梯度
    cv::Mat gx, gy;
    cv::Sobel(eye, gx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REPLICATE);
    cv::Sobel(eye, gy, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REPLICATE);
    cv::Mat mag;
    cv::magnitude(gx, gy, mag);

    cv::Scalar meanMag, stdMag;
    cv::meanStdDev(mag, meanMag, stdMag);
    const double gradThresh = meanMag[0] +
        kGradientThreshold * stdMag[0] / std::sqrt(static_cast<double>(mag.total()));

    // 阈值化并把梯度归一化成单位向量
    for (int y = 0; y < fastH; ++y) {
        float* X = gx.ptr<float>(y);
        float* Y = gy.ptr<float>(y);
        float* M = mag.ptr<float>(y);
        for (int x = 0; x < fastW; ++x) {
            if (M[x] > gradThresh) { X[x] /= M[x]; Y[x] /= M[x]; }
            else { X[x] = 0.f; Y[x] = 0.f; }
        }
    }

    // 权重：模糊后取反（暗的像素权重高，倾向虹膜/瞳孔区）
    cv::Mat blurred;
    cv::GaussianBlur(eye, blurred, cv::Size(5, 5), 0);
    cv::Mat weight(fastH, fastW, CV_32F);
    for (int y = 0; y < fastH; ++y) {
        const uchar* B = blurred.ptr<uchar>(y);
        float* W = weight.ptr<float>(y);
        for (int x = 0; x < fastW; ++x) W[x] = 255.f - B[x];
    }

    // 预计算 1/|d|，避免内层循环反复 sqrt
    const int maxDx = fastW - 1, maxDy = fastH - 1;
    const int stride = 2 * maxDx + 1;
    std::vector<float> invDist(static_cast<size_t>(2 * maxDy + 1) * stride, 0.f);
    for (int dy = -maxDy; dy <= maxDy; ++dy)
        for (int dx = -maxDx; dx <= maxDx; ++dx) {
            const float d2 = static_cast<float>(dx * dx + dy * dy);
            if (d2 > 0.f)
                invDist[static_cast<size_t>(dy + maxDy) * stride + (dx + maxDx)] = 1.f / std::sqrt(d2);
        }

    // 对每个梯度点，累加到每个候选中心：score(center) += (d·g)^2 * weight
    cv::Mat score(fastH, fastW, CV_32F, cv::Scalar(0));
    for (int y = 0; y < fastH; ++y) {
        const float* gX = gx.ptr<float>(y);
        const float* gY = gy.ptr<float>(y);
        for (int x = 0; x < fastW; ++x) {
            if (gX[x] == 0.f && gY[x] == 0.f) continue;
            for (int cy = 0; cy < fastH; ++cy) {
                float* S = score.ptr<float>(cy);
                const float* W = weight.ptr<float>(cy);
                const int dy = y - cy;
                for (int cx = 0; cx < fastW; ++cx) {
                    const int dx = x - cx;
                    const float dot = static_cast<float>(dx) * gX[x] + static_cast<float>(dy) * gY[x];
                    if (dot <= 0.f) continue;
                    const float inv = invDist[static_cast<size_t>(dy + maxDy) * stride + (dx + maxDx)];
                    S[cx] += dot * dot * inv * inv * W[cx];
                }
            }
        }
    }

    cv::Point maxP;
    double maxVal = 0;
    cv::minMaxLoc(score, nullptr, &maxVal, nullptr, &maxP);
    if (maxVal <= 0) return false;

    // 后处理：排除与边界连通的高分区域（眼睑线/眼角），在剩下的区域里再取最大
    const cv::Mat mask = killBorderConnected(score, 0.97f);
    {
        cv::Point p2; double v2 = 0;
        cv::minMaxLoc(score, nullptr, &v2, nullptr, &p2, mask);
        if (v2 > 0) maxP = p2;
    }

    // 亚像素细化：score 是 50 像素宽的离散网格，直接取整点会让原始特征
    // 只有 0.04 的台阶（x 只剩 12 个取值），y 的小位移直接被量化吞掉。
    // 在最大值 3x3 邻域做一维二次插值。
    float subX = 0.f, subY = 0.f;
    const float centerVal = score.at<float>(maxP.y, maxP.x);
    if (maxP.x > 0 && maxP.x < fastW - 1) {
        const float left  = score.at<float>(maxP.y, maxP.x - 1);
        const float right = score.at<float>(maxP.y, maxP.x + 1);
        const float denom = left - 2.f * centerVal + right;
        if (std::fabs(denom) > 1e-9f)
            subX = std::max(-0.5f, std::min(0.5f, 0.5f * (left - right) / denom));
    }
    if (maxP.y > 0 && maxP.y < fastH - 1) {
        const float up   = score.at<float>(maxP.y - 1, maxP.x);
        const float down = score.at<float>(maxP.y + 1, maxP.x);
        const float denom = up - 2.f * centerVal + down;
        if (std::fabs(denom) > 1e-9f)
            subY = std::max(-0.5f, std::min(0.5f, 0.5f * (up - down) / denom));
    }

    // 映射回原图坐标
    pupilOut.x = static_cast<float>(inner.x + (maxP.x + 0.5 + subX) * inner.width / static_cast<double>(fastW));
    pupilOut.y = static_cast<float>(inner.y + (maxP.y + 0.5 + subY) * inner.height / static_cast<double>(fastH));
    return true;
}

TrackResult GazeTracker::process(const cv::Mat& frame)
{
    TrackResult res;
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray, gray);

    // ---------- 任务2：人脸检测 ----------
    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) return res;

    res.faceFound = true;
    res.faceBox = faces[0]; // 只取最大/第一张脸

    // ---------- 任务3：人眼检测 ----------
    // 眼睛一般在人脸的上半部分，缩小搜索范围可以提速+降误检
    cv::Rect upper(res.faceBox.x, res.faceBox.y,
                   res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
                                 cv::Size(res.faceBox.width / 12, res.faceBox.height / 14));
    for (auto& e : eyes) {
        EyeInfo info;
        info.box = e + cv::Point(upper.x, upper.y);
        info.hasPupil = findPupil(gray, info.box, info.pupil);
        res.eyes.push_back(info);
    }

    // ---------- 眼候选筛选 ----------
    // Haar 眼睛级联有时会多给框（眉毛/镜框/重复框）。此前把这些框全部拿去平均会污染特征。
    // 这里按人脸几何先验：左右半脸各留一个最接近"预期眼睛位置"的候选，其余丢掉。
    if (!res.eyes.empty()) {
        const float faceCx = res.faceBox.x + res.faceBox.width * 0.5f;
        const float eyeY    = res.faceBox.y + res.faceBox.height * 0.38f;
        const float expectX[2] = {
            res.faceBox.x + res.faceBox.width * 0.30f,
            res.faceBox.x + res.faceBox.width * 0.70f
        };
        EyeInfo best[2];
        bool have[2] = {false, false};
        float bestScore[2] = {0.f, 0.f};
        for (const auto& e : res.eyes) {
            const float cx = e.box.x + e.box.width * 0.5f;
            const float cy = e.box.y + e.box.height * 0.5f;
            const int side = (cx < faceCx) ? 0 : 1;
            const float dx = cx - expectX[side];
            const float dy = cy - eyeY;
            const float score = dx * dx + dy * dy;
            if (!have[side] || score < bestScore[side]) {
                have[side] = true;
                best[side] = e;
                bestScore[side] = score;
            }
        }
        res.eyes.clear();
        for (int side = 0; side < 2; ++side) {
            if (!have[side]) continue;
            res.eyes.push_back(best[side]);   // 两只眼的框都保留（画框用）
        }
    }

    // ---------- 任务4：视线估计（简化版） ----------
    // 思路：瞳孔在眼睛框中的相对位置 ≈ 视线方向
    //   pupil 在眼框左侧  -> gaze.x < 0 （看左边）
    //   pupil 在眼框上侧  -> gaze.y < 0 （看上边）
    // 双眼结果取平均，更稳一些
    float gx = 0, gy = 0, gyAbs = 0; int n = 0;
    const float faceCxForEye = res.faceBox.x + res.faceBox.width * 0.5f;
    for (auto& e : res.eyes) {
        if (!e.hasPupil || e.box.width < 8) continue;
        if (forcedEyeSide_ >= 0) {   // 固定哪只眼参与视线特征（另一只的框仍保留用于画框/姿态）
            const float cx = e.box.x + e.box.width * 0.5f;
            const int side = (cx < faceCxForEye) ? 0 : 1;
            if (side != forcedEyeSide_) continue;
        }
        float nx = (e.pupil.x - (e.box.x + e.box.width * 0.5f)) / (e.box.width * 0.5f);
        float ny = (e.pupil.y - (e.box.y + e.box.height * 0.5f)) / (e.box.height * 0.5f);
        gx += nx; gy += ny; gyAbs += e.pupil.y; ++n;
    }

    if (n > 0) {
        res.gazeValid = true;
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / n, gy / n);
        raw.x = std::max(-1.f, std::min(1.f, raw.x));
        raw.y = std::max(-1.f, std::min(1.f, raw.y));

        // 标定用的固定尺度特征：x 继续用眼框归一化；y 改用瞳孔的绝对像素坐标。
        // 原因（实测）：Haar 眼框的竖直中心会跟着瞳孔走（跨三行眼框 y 移动 5.7px，
        // 瞳孔 7.05px），减去眼框中心后竖直信号只剩 0.7px，直接被噪声吃掉。
        // 横向框的跟随只占一部分，归一化后仍保有信号，所以 x 维持原样。
        cv::Point2f feature(raw.x, gyAbs / n);
        res.rawGaze = feature;

        // 中值滤波：抑制单帧跳变（眼框抖动 / 左右眼交替）。标定仍用逐帧 raw。
        rawHistory_.push_back(feature);
        if (rawHistory_.size() > 5) rawHistory_.pop_front();
        res.rawGazeSmooth = medianOf(rawHistory_);

        // 默认演示映射仍使用自动量程。标定与已标定映射使用上面的固定尺度偏移。
        extX_ = std::max(std::fabs(raw.x), extX_ * 0.9995f);
        extY_ = std::max(std::fabs(raw.y), extY_ * 0.9995f);
        float ax = std::max(extX_, 0.12f);
        float ay = std::max(extY_, 0.12f);
        raw.x = std::max(-1.f, std::min(1.f, raw.x / ax * 0.9f));
        raw.y = std::max(-1.f, std::min(1.f, raw.y / ay * 0.9f));

        // 指数滑动平均：当前值占 40%，历史占 60%，压掉单帧瞳孔抖动
        smoothGaze_ = smoothGaze_ * 0.6f + raw * 0.4f;
    } else {
        // 眼睛偶尔丢检：短时间保持上次视线，超过 15 帧才慢慢回到中心
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.gaze = smoothGaze_;
    return res;
}
} // namespace grid
