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

// ==================== 引导式标定 ====================
// 5 点眼标定 + 5 点头标定，每点先用中位数剔除眨眼/误检，再求中心与量程。
// 标定结果存在 data/calibration.yml，下次启动自动加载；按 C 可重取零位，X 清除。

float GazeTracker::medianValue(std::vector<float>& v)
{
    if (v.empty()) return 0.f;
    size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + mid, v.end());
    float m = v[mid];
    if (v.size() % 2 == 0) {
        std::nth_element(v.begin(), v.begin() + (mid - 1), v.end());
        m = 0.5f * (m + v[mid - 1]);
    }
    return m;
}

cv::Point2f GazeTracker::medianPoint(std::vector<cv::Point2f>& v)
{
    std::vector<float> xs, ys;
    xs.reserve(v.size());
    ys.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        xs.push_back(v[i].x);
        ys.push_back(v[i].y);
    }
    return cv::Point2f(medianValue(xs), medianValue(ys));
}

void GazeTracker::resetUncalibratedRefs()
{
    // 已标定通道的原始值依赖当前参考零位；重取零位/取消标定时不能把它重置，
    // 否则下一帧参考被重新初始化，已保存的 center 就对不上了。
    if (!calib_.eyeValid)  eyeBiasInit_ = false;
    if (!calib_.headValid) { headRefInit_ = false; poseBiasInit_ = false; }
}

void GazeTracker::startCalibration()
{
    calibPhase_ = CalibPhase::Prepare;
    calibIndex_ = 0;
    calibPhaseFrames_ = 0;
    calibFinished_ = false;
    calibEyeOk_ = false;
    calibHeadOk_ = false;
    calibFreezeRef_ = false;
    for (int i = 0; i < kCalibSteps; ++i) {
        calibEyeSamples_[i].clear();
        calibHeadSamples_[i].clear();
    }
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

void GazeTracker::cancelCalibration()
{
    bool wasRunning = isCalibrating();
    calibPhase_ = CalibPhase::Idle;
    calibIndex_ = 0;
    calibPhaseFrames_ = 0;
    calibFinished_ = false;
    calibFreezeRef_ = false;
    for (int i = 0; i < kCalibSteps; ++i) {
        calibEyeSamples_[i].clear();
        calibHeadSamples_[i].clear();
    }
    if (wasRunning && (!calib_.eyeValid || !calib_.headValid))
        resetUncalibratedRefs();
}

void GazeTracker::clearCalibration()
{
    calib_ = CalibData();
    calibEyeOk_ = false;
    calibHeadOk_ = false;
    cancelCalibration();
    resetHeadReference();
    // 回到自动量程时让历史极值从默认值重新收敛，避免沿用旧标定时期的值
    extX_ = 0.30f; extY_ = 0.30f;
    extTx_ = 0.10f; extTy_ = 0.10f;
    extPx_ = 0.006f; extPy_ = 0.006f;
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
    // 相对增益头控的中性位置也一起清掉（X 键 = 清除全部标定）
    neutralCalibrated_ = false;
    neutralSignal_ = cv::Point2f(0.5f, 0.5f);
    neutralSamples_.clear();
    resetRelativeSmooth();
}

void GazeTracker::recenterCalibration()
{
    // 已标定通道：把“当前原始值”当作新的中心，只平移不改变量程
    if (calib_.eyeValid)  calib_.eyeCenter  = rawEye_;
    if (calib_.headValid) calib_.headCenter = rawHead_;
    // 自动量程通道：重新收敛零位（已标定通道的基准保持不变）
    resetUncalibratedRefs();
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
    resetRelativeSmooth();
}

float GazeTracker::calibProgress() const
{
    if (calibPhase_ == CalibPhase::Collect)
        return std::min(1.f, (float)calibPhaseFrames_ / (float)kCalibCollectFrames);
    if (calibPhase_ == CalibPhase::Idle)
        return 1.f;
    return 0.f;
}

void GazeTracker::calibTargetCell(int& r, int& c) const
{
    static const int cells[kCalibSteps][2] = {
        {1, 1},  // 中心
        {1, 0},  // 左
        {1, 2},  // 右
        {0, 1},  // 上
        {2, 1},  // 下
    };
    int i = ((calibIndex_ % kCalibSteps) + kCalibSteps) % kCalibSteps;
    r = cells[i][0];
    c = cells[i][1];
}

bool GazeTracker::consumeCalibFinished()
{
    bool f = calibFinished_;
    calibFinished_ = false;
    return f;
}

void GazeTracker::updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                                    bool eyeOk, bool headOk)
{
    if (calibPhase_ == CalibPhase::Idle) return;

    if (calibPhase_ == CalibPhase::Prepare) {
        if (++calibPhaseFrames_ >= kCalibPrepareFrames) {
            // 准备结束，重取未标定通道的中立位；已标定通道保留原基准，
            // 新头相位的中心点采样会重新确定 headCenter。
            resetUncalibratedRefs();
            calibPhase_ = CalibPhase::Settle;
            calibPhaseFrames_ = 0;
        }
        return;
    }

    if (calibPhase_ == CalibPhase::Settle) {
        if (++calibPhaseFrames_ >= kCalibSettleFrames) {
            calibPhase_ = CalibPhase::Collect;
            calibPhaseFrames_ = 0;
        }
        return;
    }

    // Collect：眼相位只收眼，头相位只收头
    if (calibIndex_ < kCalibSteps) {
        if (eyeOk) calibEyeSamples_[calibIndex_].push_back(eye);
    } else {
        if (headOk) calibHeadSamples_[calibIndex_ - kCalibSteps].push_back(head);
    }

    if (++calibPhaseFrames_ < kCalibCollectFrames) return;

    // 当前点完成，进入下一点
    ++calibIndex_;
    calibPhaseFrames_ = 0;
    if (calibIndex_ == kCalibSteps) {
        // 进入头相位前冻结中立位，否则中立位会跟着头动，量程被吃掉
        calibFreezeRef_ = true;
    }
    if (calibIndex_ >= 2 * kCalibSteps) {
        finishCalibration();
        calibPhase_ = CalibPhase::Idle;
        calibIndex_ = 0;
        calibFinished_ = true;
        calibFreezeRef_ = false;
    } else {
        calibPhase_ = CalibPhase::Settle;
    }
}

void GazeTracker::finishCalibration()
{
    CalibData nd = calib_;   // 从旧值开始：某个通道失败时保留旧标定
    calibEyeOk_ = false;
    calibHeadOk_ = false;

    // ---- 眼通道 ----
    cv::Point2f eyeMed[kCalibSteps];
    bool eyeEnough = true;
    for (int i = 0; i < kCalibSteps; ++i) {
        if ((int)calibEyeSamples_[i].size() < kCalibMinSamples) { eyeEnough = false; break; }
        eyeMed[i] = medianPoint(calibEyeSamples_[i]);
    }
    if (eyeEnough) {
        float sx = std::max(std::fabs(eyeMed[1].x - eyeMed[0].x),
                            std::fabs(eyeMed[2].x - eyeMed[0].x));
        float sy = std::max(std::fabs(eyeMed[3].y - eyeMed[0].y),
                            std::fabs(eyeMed[4].y - eyeMed[0].y));
        if (sx >= kMinEyeScale || sy >= kMinEyeScale) {
            nd.eyeValid  = true;
            nd.eyeCenter = eyeMed[0];
            nd.eyeScale  = cv::Point2f(std::max(sx, kMinEyeScale),
                                       std::max(sy, kMinEyeScale));
            calibEyeOk_ = true;
        }
    }

    // ---- 头通道 ----
    cv::Point2f headMed[kCalibSteps];
    bool headEnough = true;
    for (int i = 0; i < kCalibSteps; ++i) {
        if ((int)calibHeadSamples_[i].size() < kCalibMinSamples) { headEnough = false; break; }
        headMed[i] = medianPoint(calibHeadSamples_[i]);
    }
    if (headEnough) {
        float sx = std::max(std::fabs(headMed[1].x - headMed[0].x),
                            std::fabs(headMed[2].x - headMed[0].x));
        float sy = std::max(std::fabs(headMed[3].y - headMed[0].y),
                            std::fabs(headMed[4].y - headMed[0].y));
        if (sx >= kMinHeadScale || sy >= kMinHeadScale) {
            nd.headValid  = true;
            nd.headCenter = headMed[0];
            nd.headScale  = cv::Point2f(std::max(sx, kMinHeadScale),
                                        std::max(sy, kMinHeadScale));
            calibHeadOk_ = true;
        }
    }

    calib_ = nd;
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

bool GazeTracker::saveCalibration(const std::string& path) const
{
    if (!calib_.eyeValid && !calib_.headValid && !neutralCalibrated_) return false;
    cv::FileStorage fs(path, cv::FileStorage::WRITE);
    if (!fs.isOpened()) return false;
    fs << "eyeValid"   << (int)calib_.eyeValid;
    fs << "headValid"  << (int)calib_.headValid;
    fs << "eyeCenter"  << calib_.eyeCenter;
    fs << "eyeScale"   << calib_.eyeScale;
    fs << "headCenter" << calib_.headCenter;
    fs << "headScale"  << calib_.headScale;
    // RELATIVE 模式的中性位置与增益（由 N/C 标定）
    fs << "neutralValid" << (int)neutralCalibrated_;
    fs << "neutralSignal" << neutralSignal_;
    fs << "relativeGain"  << relativeGain_;
    return true;
}

bool GazeTracker::loadCalibration(const std::string& path)
{
    cv::FileStorage fs(path, cv::FileStorage::READ);
    if (!fs.isOpened()) return false;
    CalibData d;
    int ev = 0, hv = 0;
    fs["eyeValid"]  >> ev;
    fs["headValid"] >> hv;
    d.eyeValid  = (ev != 0);
    d.headValid = (hv != 0);
    fs["eyeCenter"]  >> d.eyeCenter;
    fs["eyeScale"]   >> d.eyeScale;
    fs["headCenter"] >> d.headCenter;
    fs["headScale"]  >> d.headScale;
    if (d.eyeValid && (d.eyeScale.x < kMinEyeScale || d.eyeScale.y < kMinEyeScale))
        d.eyeValid = false;
    if (d.headValid && (d.headScale.x < kMinHeadScale || d.headScale.y < kMinHeadScale))
        d.headValid = false;
    // RELATIVE 模式中性位置（旧文件没有该字段时保持默认，不影响原逻辑）
    int nv = 0;
    cv::FileNode fn = fs["neutralValid"];
    if (!fn.empty()) {
        fn >> nv;
        fs["neutralSignal"] >> neutralSignal_;
        fs["relativeGain"]  >> relativeGain_;
        neutralCalibrated_ = (nv != 0);
    }
    if (!d.eyeValid && !d.headValid && !neutralCalibrated_) return false;
    calib_ = d;
    return true;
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
cv::Point2f GazeTracker::estimateHead(const TrackResult& r, bool& poseFresh, cv::Point2f& rawOut)
{
    poseFresh = false;
    // 已标定或处于头相位标定时冻结中立位，保证头动幅度可测、可复用
    const bool freezeRef = calib_.headValid || calibFreezeRef_;
    const float fw = (float)std::max(1, r.faceBox.width);
    const float fh = (float)std::max(1, r.faceBox.height);
    const float cx = r.faceBox.x + r.faceBox.width * 0.5f;
    const float cy = r.faceBox.y + r.faceBox.height * 0.5f;

    // ---- 平移项 ----
    if (!headRefInit_) { headRef_ = {cx, cy}; headRefInit_ = true; headRefN_ = 0; }
    if (!freezeRef) {
        // 中立位：启动/按 C 后的前 2s 快速收敛到脸框均值（防第一帧误检框），
        // 之后半衰期约 10s —— 按住不动时几乎不跟（1s 凝视选格不受影响），
        // 松开头以后控制量会自动慢慢回中
        float refRate = (headRefN_++ < 60) ? 0.05f : 0.0035f;
        headRef_ = headRef_ * (1.f - refRate) + cv::Point2f(cx, cy) * refRate;
    }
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
            if (!freezeRef) {
                // 同样先快速收敛（前 40 个有效样本），再按半衰期约 46s 慢速跟随：
                // 既跟得上距离/光照带来的框形变化，又不会把一次故意的转头当成"正前方"
                float rate = (poseBiasN_++ < 40) ? 0.05f : 0.0005f;
                poseBias_ = poseBias_ * (1.f - rate) + rel * rate;
            }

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

    // 未量程的原始头动：标定和调试都看这一份
    cv::Point2f headRaw(kTransWeight * tx + kPoseWeight * px,
                        kTransWeight * ty + kPoseWeight * py);
    rawOut = headRaw;
    rawHead_ = headRaw;

    // 已标定：直接用标定中心/量程做线性映射
    if (calib_.headValid) {
        float hx = (headRaw.x - calib_.headCenter.x) / calib_.headScale.x;
        float hy = (headRaw.y - calib_.headCenter.y) / calib_.headScale.y;
        hx = std::max(-1.f, std::min(1.f, hx));
        hy = std::max(-1.f, std::min(1.f, hy));
        smoothHead_ = smoothHead_ * 0.55f + cv::Point2f(hx, hy) * 0.45f;
        return smoothHead_;
    }

    // 未标定：沿用自动量程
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
        res.rawEye = rawEye_;
        res.rawHead = rawHead_;
        res.gaze = lastCtl_;
        res.relSignal = lastRelSignal_;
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
        rawEye_ = raw;   // 标定/调试用的未扣偏置原始值

        if (calib_.eyeValid) {
            // 已标定：raw - 标定中心，再除以标定量程
            float ex = (raw.x - calib_.eyeCenter.x) / calib_.eyeScale.x;
            float ey = (raw.y - calib_.eyeCenter.y) / calib_.eyeScale.y;
            ex = std::max(-1.f, std::min(1.f, ex));
            ey = std::max(-1.f, std::min(1.f, ey));
            smoothGaze_ = smoothGaze_ * 0.6f + cv::Point2f(ex, ey) * 0.4f;
        } else {
            // 未标定：沿用“结构零位 + 自动量程”
            // 结构零位：瞳孔在眼框里天生不在正中（眼下睑占掉一截，y 偏置能到 -0.25 左右），
            // 不扣掉的话控制量会长期压在最上面一行、盯哪都选 1/2/3。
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
        }
    } else {
        // 眼睛偶尔丢检：短时间保持上次视线，超过 15 帧才慢慢回到中心
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.rawEye = rawEye_;
    res.gazeEye = smoothGaze_;

    // ---------- 任务4b：头通道 ----------
    bool poseFresh = false;
    cv::Point2f headRaw(0.f, 0.f);
    res.gazeHead = estimateHead(res, poseFresh, headRaw);
    res.poseFresh = poseFresh;
    res.rawHead = headRaw;

    // ---------- 引导式标定采集：眼/头原始值都算完之后推进 ----------
    updateCalibration(rawEye_, headRaw, n > 0, true);

    // ---------- 相对增益头控信号（RELATIVE 模式用） ----------
    res.relSignal = relativeSignal(res, frame.size());
    lastRelSignal_ = res.relSignal;

    // ---------- 任务4c：融合 ----------
    // 小角度下世界坐标视线 ≈ 头姿角 + 眼球角，所以两条通道直接加权求和：
    // 两个分量同向运动（正常"看向哪就转到哪"）时量程与纯眼睛基本一致；
    // 固定注视点同时动头（眼球反向补偿）时两者抵消，十字仍停在目标上。
    cv::Point2f ctl;
    switch (mode_) {
    case ControlMode::EyeOnly:  ctl = res.gazeEye;  break;
    case ControlMode::HeadOnly: ctl = res.gazeHead; break;
    case ControlMode::Relative: {
        // 相对增益头控：cursor[0,1] = 0.5 + gain*(signal-neutral)（含 EMA 平滑），
        // 再换算到本框架 [-1,1] 控制量。
        cv::Point2f cur = mapRelativeSmoothed(res.relSignal);
        ctl = cv::Point2f(std::max(-1.f, std::min(1.f, (cur.x - 0.5f) * 2.f)),
                          std::max(-1.f, std::min(1.f, (cur.y - 0.5f) * 2.f)));
        break;
    }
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

// ==================== 相对增益头控（RELATIVE 模式） ====================
// 移植自学生项目（25308202 许宇轩）的 HeadPoseEstimator + GazeMapper：
// 1) 标定：正对屏幕自然坐姿保持若干秒，采集中性位置（去极值平均，剔除 20% 两端的异常样本）
// 2) 运行时：cursor[0,1] = 0.5 + gain * (signal - neutral)，死区 0.015，超出 [0,1] 裁剪
// 3) 信号：双眼中点优先（比人脸中心更稳、对转头响应更好），没有双眼时退回人脸中心

void GazeTracker::beginNeutralCalibration()
{
    neutralSamples_.clear();
    neutralCalibrated_ = false;
    resetRelativeSmooth();
}

void GazeTracker::addNeutralSample(const cv::Point2f& signal)
{
    neutralSamples_.push_back(signal);
}

bool GazeTracker::finishNeutralCalibration()
{
    if (neutralSamples_.empty()) {
        neutralCalibrated_ = false;
        return false;
    }
    // 去极值平均：剔除 20% 最偏的样本，避免标定时偶尔的头部偏移拉偏中性位置
    size_t n = neutralSamples_.size();
    std::vector<cv::Point2f> sorted = neutralSamples_;
    std::sort(sorted.begin(), sorted.end(),
              [](const cv::Point2f& a, const cv::Point2f& b) {
                  return (a.x + a.y) < (b.x + b.y);
              });
    size_t lo = n / 5;
    size_t hi = n - n / 5;
    if (hi <= lo) { lo = 0; hi = n; }

    cv::Point2f avg(0, 0);
    int cnt = 0;
    for (size_t i = lo; i < hi; ++i) {
        avg += sorted[i];
        ++cnt;
    }
    avg *= (1.0f / (float)cnt);
    neutralSignal_ = avg;
    neutralCalibrated_ = true;
    resetRelativeSmooth();   // 新中性位生效：旧的平滑状态作废
    return true;
}

cv::Point2f GazeTracker::mapRelative(const cv::Point2f& signal) const
{
    // 相对中性位置的偏移
    float dx = signal.x - neutralSignal_.x;
    float dy = signal.y - neutralSignal_.y;

    // 死区：小于死区半径的偏移归零，中心附近不发飘（与本地项目 dead=0.015 一致）
    const float dead = 0.015f;
    float mag = std::sqrt(dx * dx + dy * dy);
    if (mag < dead) {
        dx = 0.0f;
        dy = 0.0f;
    } else {
        // 死区外减去死区半径，过渡平滑（无跳变）
        float scale = (mag - dead) / mag;
        dx *= scale;
        dy *= scale;
    }

    float x = 0.5f + relativeGain_ * dx;
    float y = 0.5f + relativeGain_ * dy;
    x = std::max(0.0f, std::min(1.0f, x));
    y = std::max(0.0f, std::min(1.0f, y));
    return cv::Point2f(x, y);
}

cv::Point2f GazeTracker::mapRelativeSmoothed(const cv::Point2f& signal)
{
    cv::Point2f cur = mapRelative(signal);
    // 指数滑动平均（与本地项目的 ema_=0.5 一致）：当前值占 50%，历史占 50%，
    // 压掉单帧检测抖动；首帧直接取当前值，避免光标从画面中心"爬"过来。
    if (!relSmoothInit_) {
        relSmooth_ = cur;
        relSmoothInit_ = true;
    } else {
        relSmooth_ = relSmooth_ * 0.5f + cur * 0.5f;
    }
    return relSmooth_;
}

cv::Point2f GazeTracker::relativeSignal(const TrackResult& r, const cv::Size& frameSize) const
{
    float W = (float)frameSize.width;
    float H = (float)frameSize.height;
    if (W <= 0 || H <= 0) return cv::Point2f(0.5f, 0.5f);

    // 双眼检测结果里可能混入假检出：取最宽的两只（与 estimateHead 一致），
    // 并要求它们大致在同一水平线上（脸宽的 35% 内），否则退回人脸中心。
    const EyeInfo* best[2] = {nullptr, nullptr};
    for (const auto& e : r.eyes) {
        if (!best[0] || e.box.width > best[0]->box.width) { best[1] = best[0]; best[0] = &e; }
        else if (!best[1] || e.box.width > best[1]->box.width) { best[1] = &e; }
    }
    bool hasEyes = best[0] && best[1];
    if (hasEyes) {
        cv::Point2f c0(best[0]->box.x + best[0]->box.width * 0.5f,
                       best[0]->box.y + best[0]->box.height * 0.5f);
        cv::Point2f c1(best[1]->box.x + best[1]->box.width * 0.5f,
                       best[1]->box.y + best[1]->box.height * 0.5f);
        const float fh = (float)std::max(1, r.faceBox.height);
        hasEyes = std::fabs(c0.y - c1.y) < 0.35f * fh;   // 大致同一水平线
    }

    cv::Point2f ref;
    if (hasEyes) {
        cv::Point2f c0(best[0]->box.x + best[0]->box.width * 0.5f,
                       best[0]->box.y + best[0]->box.height * 0.5f);
        cv::Point2f c1(best[1]->box.x + best[1]->box.width * 0.5f,
                       best[1]->box.y + best[1]->box.height * 0.5f);
        ref = (c0 + c1) * 0.5f;
    } else {
        ref = cv::Point2f(r.faceBox.x + r.faceBox.width * 0.5f,
                          r.faceBox.y + r.faceBox.height * 0.5f);
    }
    return cv::Point2f(ref.x / W, ref.y / H);
}
