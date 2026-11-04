#include "GazeTracker.h"
#include <algorithm>
#include <cmath>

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

float GazeTracker::autoRange(float v, float& ext, float floorVal, float gain)
{
    v = std::max(-1.f, std::min(1.f, v));
    // 历史极值每帧遗忘 0.05%，保证量程跟着使用者的实际活动范围走
    ext = std::max(std::fabs(v), ext * 0.9995f);
    ext = std::max(ext, floorVal);
    float n = v / ext * gain;
    return std::max(-1.f, std::min(1.f, n));
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut)
{
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 8 || roi.height < 8) return false;

    // 排除眼框上方 20%（多为眉毛，比瞳孔还暗，会把质心带跑）
    cv::Rect inner(roi.x, roi.y + roi.height * 2 / 10,
                   roi.width, roi.height * 8 / 10);
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 8 || inner.height < 8) return false;

    cv::Mat eye = gray(inner);
    cv::GaussianBlur(eye, eye, cv::Size(5, 5), 0);

    // 自适应阈值：瞳孔/虹膜比皮肤暗很多
    cv::Mat bin;
    cv::threshold(eye, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

    // 形态学去掉噪点
    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);

    double darkRatio = cv::countNonZero(bin) / (double)(bin.rows * bin.cols);
    // 暗像素太少没瞳孔；太多说明阈值把整只眼都判暗了（闭眼/全黑），不可信
    if (darkRatio < 0.02 || darkRatio > 0.6) return false;

    cv::Moments m = cv::moments(bin, true);
    if (m.m00 < 20.0) return false;

    pupilOut.x = inner.x + (float)(m.m10 / m.m00);
    pupilOut.y = inner.y + (float)(m.m01 / m.m00);
    return true;
}

// 头部通道：
//   平移项 = (脸框中心 - 中立位) / 脸宽   —— 信号强、噪声小，是主力
//   转角项 = -(眼中点相对脸框中心的偏移 - 结构偏置) / 脸宽
//           转头向右 -> 脸框（可见面部贴图的包围盒）相对眼睛整体右移 -> 取负后为正
// 两项各自自动量程后按 0.7 / 0.3 加权（转角项只有脸宽的百分之几，信噪比低于平移项）
cv::Point2f GazeTracker::estimateHead(const TrackResult& r, bool& poseFresh)
{
    poseFresh = false;
    const float fw = (float)std::max(1, r.faceBox.width);
    const float fh = (float)std::max(1, r.faceBox.height);
    const float cx = r.faceBox.x + r.faceBox.width * 0.5f;
    const float cy = r.faceBox.y + r.faceBox.height * 0.5f;

    // ---- 平移项 ----
    if (!headRefInit_) { headRef_ = {cx, cy}; headRefInit_ = true; headRefN_ = 0; }
    // 中立位：启动/按 C 后的前 2s 快速收敛到脸框均值（防第一帧误检框），
    // 之后半衰期约 10s —— 按住不动时几乎不跟（1s 凝视选格不受影响），
    // 松开头以后控制量会自动慢慢回中
    float refRate = (headRefN_++ < 60) ? 0.05f : 0.0035f;
    headRef_ = headRef_ * (1.f - refRate) + cv::Point2f(cx, cy) * refRate;
    float tx = (cx - headRef_.x) / fw;
    float ty = (cy - headRef_.y) / fh;

    // ---- 转角项 ----
    float px = 0.f, py = 0.f;
    if (poseEnabled_ && r.eyes.size() >= 2) {
        // 取最宽的两只眼（假检出通常更小），并要求它们大致在同一水平线上
        const EyeInfo* best[2] = {nullptr, nullptr};
        for (const auto& e : r.eyes) {
            if (!best[0] || e.box.width > best[0]->box.width) { best[1] = best[0]; best[0] = &e; }
            else if (!best[1] || e.box.width > best[1]->box.width) { best[1] = &e; }
        }
        const float y0 = best[0]->box.y + best[0]->box.height * 0.5f;
        const float y1 = best[1]->box.y + best[1]->box.height * 0.5f;
        if (std::fabs(y0 - y1) < 0.35f * fh) {
            const float mx0 = best[0]->box.x + best[0]->box.width * 0.5f;
            const float mx1 = best[1]->box.x + best[1]->box.width * 0.5f;
            cv::Point2f rel((mx0 + mx1) * 0.5f - cx, (y0 + y1) * 0.5f - cy);
            rel.x /= fw; rel.y /= fh;

            if (!poseBiasInit_) { poseBias_ = rel; poseBiasInit_ = true; poseBiasN_ = 0; }
            // 同样先快速收敛（前 40 个有效样本），再按半衰期约 46s 慢速跟随：
            // 既跟得上距离/光照带来的框形变化，又不会把一次故意的转头当成"正前方"
            float rate = (poseBiasN_++ < 40) ? 0.05f : 0.0005f;
            poseBias_ = poseBias_ * (1.f - rate) + rel * rate;

            // 镜像视图：转头向右 = 脸框相对眼睛右移 = rel.x 变小，取负号 -> 向右为正
            lastPose_ = cv::Point2f(-(rel.x - poseBias_.x), -(rel.y - poseBias_.y));
            framesNoPose_ = 0;
            poseFresh = true;
        }
    }
    if (!poseFresh && ++framesNoPose_ > 15)
        lastPose_ *= 0.85f;   // 长时间没姿态就慢慢回零，避免卡在旧方向上
    px = poseEnabled_ ? lastPose_.x : 0.f;
    py = poseEnabled_ ? lastPose_.y : 0.f;

    tx = autoRange(tx, extTx_, 0.10f);
    ty = autoRange(ty, extTy_, 0.10f);
    px = autoRange(px, extPx_, 0.006f);
    py = autoRange(py, extPy_, 0.006f);

    cv::Point2f head(kTransWeight * tx + kPoseWeight * px,
                     kTransWeight * ty + kPoseWeight * py);
    smoothHead_ = smoothHead_ * 0.55f + head * 0.45f;
    return smoothHead_;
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
    if (faces.empty()) {
        // 丢脸：保持上次输出，调用方靠 faceFound 决定是否选格
        res.gazeEye = smoothGaze_;
        res.gazeHead = smoothHead_;
        res.gaze = lastCtl_;
        return res;
    }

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

    // ---------- 任务4a：眼通道（瞳孔相对眼框 ≈ 眼球相对头的转角） ----------
    float gx = 0, gy = 0; int n = 0;
    for (auto& e : res.eyes) {
        if (!e.hasPupil || e.box.width < 8) continue;
        float nx = (e.pupil.x - (e.box.x + e.box.width * 0.5f)) / (e.box.width * 0.5f);
        float ny = (e.pupil.y - (e.box.y + e.box.height * 0.5f)) / (e.box.height * 0.5f);
        gx += nx; gy += ny; ++n;
    }

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / n, gy / n);
        raw.x = std::max(-1.f, std::min(1.f, raw.x));
        raw.y = std::max(-1.f, std::min(1.f, raw.y));

        // 结构零位：瞳孔在眼框里天生不在正中（眼下睑占掉一截，y 偏置能到 -0.25 左右），
        // 不扣掉的话控制量会长期压在最上面一行、盯哪都选 1/2/3。
        // 半衰期约 46s：既能跟上坐姿/距离变化，又不会把一次故意的抬头当成"正前方"。
        if (!eyeBiasInit_) { eyeBias_ = raw; eyeBiasInit_ = true; eyeBiasN_ = 0; }
        // 前 60 个有效样本用 0.05 的大步长收敛到均值（启动时的单帧误检不作数），
        // 之后转成半衰期约 46s 的慢速跟随
        float rate = (eyeBiasN_++ < 60) ? 0.05f : 0.0005f;
        eyeBias_ = eyeBias_ * (1.f - rate) + raw * rate;
        raw -= eyeBias_;

        // 自动量程 + 指数滑动平均：当前值占 40%，历史占 60%，压掉单帧瞳孔抖动
        float ex = autoRange(raw.x, extX_, 0.12f, 0.9f);
        float ey = autoRange(raw.y, extY_, 0.12f, 0.9f);
        smoothGaze_ = smoothGaze_ * 0.6f + cv::Point2f(ex, ey) * 0.4f;
    } else {
        // 眼睛偶尔丢检：短时间保持上次视线，超过 15 帧才慢慢回到中心
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.gazeEye = smoothGaze_;

    // ---------- 任务4b：头通道 ----------
    bool poseFresh = false;
    res.gazeHead = estimateHead(res, poseFresh);
    res.poseFresh = poseFresh;

    // ---------- 任务4c：融合 ----------
    // 小角度下世界坐标视线 ≈ 头姿角 + 眼球角，所以两条通道直接加权求和：
    // 两个分量同向运动（正常"看向哪就转到哪"）时量程与纯眼睛基本一致；
    // 固定注视点同时动头（眼球反向补偿）时两者抵消，十字仍停在目标上。
    cv::Point2f ctl;
    switch (mode_) {
    case ControlMode::EyeOnly:  ctl = res.gazeEye;  break;
    case ControlMode::HeadOnly: ctl = res.gazeHead; break;
    case ControlMode::Fused:
    default:
        ctl = cv::Point2f(kEyeWeight * res.gazeEye.x  + kHeadWeight * res.gazeHead.x,
                          kEyeWeight * res.gazeEye.y  + kHeadWeight * res.gazeHead.y);
        break;
    }
    ctl.x = std::max(-1.f, std::min(1.f, ctl.x));
    ctl.y = std::max(-1.f, std::min(1.f, ctl.y));
    lastCtl_ = ctl;
    res.gaze = ctl;
    return res;
}
