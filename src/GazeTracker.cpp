#include "GazeTracker.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace {

inline float clampf(float v, float lo, float hi)
{
    return std::max(lo, std::min(hi, v));
}

}  // namespace

bool GazeTracker::load(const std::string& cascadeDir)
{
    if (cascadeDir.empty())
        return false;

    std::string dir = cascadeDir;
    while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\'))
        dir.pop_back();
    if (dir.empty())
        return false;

    const bool okFace = faceCascade_.load(dir + "/haarcascade_frontalface_alt2.xml");
    bool okEye = eyeCascade_.load(dir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye)
        okEye = eyeCascade_.load(dir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

float GazeTracker::autoRange(float v, float& ext, float floorVal, float gain)
{
    v = clampf(v, -1.f, 1.f);
    ext = std::max(std::fabs(v), ext * 0.9995f);
    ext = std::max(ext, floorVal);
    const float n = v / ext * gain;
    return clampf(n, -1.f, 1.f);
}

float GazeTracker::medianValue(std::vector<float>& v)
{
    if (v.empty())
        return 0.f;

    const size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid), v.end());
    float m = v[mid];
    if (v.size() % 2 == 0) {
        std::nth_element(v.begin(),
                         v.begin() + static_cast<std::ptrdiff_t>(mid - 1),
                         v.end());
        m = 0.5f * (m + v[mid - 1]);
    }
    return m;
}

cv::Point2f GazeTracker::medianPoint(std::vector<cv::Point2f>& v)
{
    std::vector<float> xs;
    std::vector<float> ys;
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
    if (!calib_.eyeValid)
        eyeBiasInit_ = false;
    if (!calib_.headValid) {
        headRefInit_ = false;
        poseBiasInit_ = false;
    }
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
    const bool wasRunning = isCalibrating();
    calibPhase_ = CalibPhase::Idle;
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
    if (wasRunning && (!calib_.eyeValid || !calib_.headValid))
        resetUncalibratedRefs();
}

void GazeTracker::clearCalibration()
{
    calib_ = CalibData();
    calibPhase_ = CalibPhase::Idle;
    calibIndex_ = 0;
    calibPhaseFrames_ = 0;
    calibFinished_ = false;
    calibEyeOk_ = false;
    calibHeadOk_ = false;
    calibFreezeRef_ = false;
    resetHeadReference();
    for (int i = 0; i < kCalibSteps; ++i) {
        calibEyeSamples_[i].clear();
        calibHeadSamples_[i].clear();
    }
    extX_ = 0.30f;
    extY_ = 0.30f;
    extTx_ = 0.10f;
    extTy_ = 0.10f;
    extPx_ = 0.006f;
    extPy_ = 0.006f;
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
    framesLostEyes_ = 0;
    framesNoPose_ = 0;
}

void GazeTracker::recenterCalibration()
{
    if (calib_.eyeValid)
        calib_.eyeCenter = rawEye_;
    if (calib_.headValid)
        calib_.headCenter = rawHead_;
    resetUncalibratedRefs();
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

float GazeTracker::calibProgress() const
{
    if (calibPhase_ == CalibPhase::Collect)
        return std::min(1.f, static_cast<float>(calibPhaseFrames_) /
                                static_cast<float>(kCalibCollectFrames));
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
    int i = calibIndex_ % kCalibSteps;
    if (i < 0)
        i += kCalibSteps;
    r = cells[i][0];
    c = cells[i][1];
}

void GazeTracker::updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                                    bool eyeOk, bool headOk)
{
    if (calibPhase_ == CalibPhase::Idle)
        return;

    if (calibPhase_ == CalibPhase::Prepare) {
        if (++calibPhaseFrames_ >= kCalibPrepareFrames) {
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

    // Collect
    if (calibIndex_ < kCalibSteps) {
        if (eyeOk)
            calibEyeSamples_[calibIndex_].push_back(eye);
    } else {
        if (headOk)
            calibHeadSamples_[calibIndex_ - kCalibSteps].push_back(head);
    }

    if (++calibPhaseFrames_ < kCalibCollectFrames)
        return;

    ++calibIndex_;
    calibPhaseFrames_ = 0;
    if (calibIndex_ == kCalibSteps)
        calibFreezeRef_ = true;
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
    CalibData nd = calib_;  // 失败时保留旧标定
    calibEyeOk_ = false;
    calibHeadOk_ = false;

    cv::Point2f eyeMed[kCalibSteps];
    bool eyeEnough = true;
    for (int i = 0; i < kCalibSteps; ++i) {
        if (static_cast<int>(calibEyeSamples_[i].size()) < kCalibMinSamples) {
            eyeEnough = false;
            break;
        }
        eyeMed[i] = medianPoint(calibEyeSamples_[i]);
    }

    if (eyeEnough) {
        const float sx = std::max(std::fabs(eyeMed[1].x - eyeMed[0].x),
                                  std::fabs(eyeMed[2].x - eyeMed[0].x));
        const float sy = std::max(std::fabs(eyeMed[3].y - eyeMed[0].y),
                                  std::fabs(eyeMed[4].y - eyeMed[0].y));
        if (sx >= kMinEyeScale || sy >= kMinEyeScale) {
            nd.eyeValid = true;
            nd.eyeCenter = eyeMed[0];
            nd.eyeScale = cv::Point2f(std::max(sx, kMinEyeScale),
                                      std::max(sy, kMinEyeScale));
            calibEyeOk_ = true;
        }
    }

    cv::Point2f headMed[kCalibSteps];
    bool headEnough = true;
    for (int i = 0; i < kCalibSteps; ++i) {
        if (static_cast<int>(calibHeadSamples_[i].size()) < kCalibMinSamples) {
            headEnough = false;
            break;
        }
        headMed[i] = medianPoint(calibHeadSamples_[i]);
    }

    if (headEnough) {
        const float sx = std::max(std::fabs(headMed[1].x - headMed[0].x),
                                  std::fabs(headMed[2].x - headMed[0].x));
        const float sy = std::max(std::fabs(headMed[3].y - headMed[0].y),
                                  std::fabs(headMed[4].y - headMed[0].y));
        if (sx >= kMinHeadScale || sy >= kMinHeadScale) {
            nd.headValid = true;
            nd.headCenter = headMed[0];
            nd.headScale = cv::Point2f(std::max(sx, kMinHeadScale),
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
    if (!calib_.eyeValid && !calib_.headValid)
        return false;

    try {
        cv::FileStorage fs(path, cv::FileStorage::WRITE);
        if (!fs.isOpened())
            return false;
        fs << "version" << 1;
        fs << "eyeValid" << static_cast<int>(calib_.eyeValid);
        fs << "headValid" << static_cast<int>(calib_.headValid);
        fs << "eyeCenter" << calib_.eyeCenter;
        fs << "eyeScale" << calib_.eyeScale;
        fs << "headCenter" << calib_.headCenter;
        fs << "headScale" << calib_.headScale;
        return true;
    } catch (const cv::Exception&) {
        return false;
    }
}

bool GazeTracker::loadCalibration(const std::string& path)
{
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ);
        if (!fs.isOpened())
            return false;

        int ev = 0;
        int hv = 0;
        CalibData d;

        if (!fs["eyeValid"].empty())
            fs["eyeValid"] >> ev;
        if (!fs["headValid"].empty())
            fs["headValid"] >> hv;

        const bool hasEyeCenter = !fs["eyeCenter"].empty();
        const bool hasEyeScale = !fs["eyeScale"].empty();
        const bool hasHeadCenter = !fs["headCenter"].empty();
        const bool hasHeadScale = !fs["headScale"].empty();

        if (hasEyeCenter)
            fs["eyeCenter"] >> d.eyeCenter;
        if (hasEyeScale)
            fs["eyeScale"] >> d.eyeScale;
        if (hasHeadCenter)
            fs["headCenter"] >> d.headCenter;
        if (hasHeadScale)
            fs["headScale"] >> d.headScale;

        d.eyeValid = (ev != 0) && hasEyeCenter && hasEyeScale;
        d.headValid = (hv != 0) && hasHeadCenter && hasHeadScale;
        if (d.eyeValid &&
            (d.eyeScale.x < kMinEyeScale || d.eyeScale.y < kMinEyeScale)) {
            d.eyeValid = false;
        }
        if (d.headValid &&
            (d.headScale.x < kMinHeadScale || d.headScale.y < kMinHeadScale)) {
            d.headValid = false;
        }
        if (!d.eyeValid && !d.headValid)
            return false;

        calib_ = d;
        resetHeadReference();
        smoothGaze_ = cv::Point2f(0.f, 0.f);
        smoothHead_ = cv::Point2f(0.f, 0.f);
        lastCtl_ = cv::Point2f(0.f, 0.f);
        return true;
    } catch (const cv::Exception&) {
        return false;
    }
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi,
                            cv::Point2f& pupilOut) const
{
    if (gray.empty() || gray.type() != CV_8UC1)
        return false;

    const cv::Rect imageRect(0, 0, gray.cols, gray.rows);
    const cv::Rect roi = eyeRoi & imageRect;
    if (roi.width < 8 || roi.height < 8)
        return false;

    // 去掉眼框上方 20%，那里多半是眉毛。
    cv::Rect inner(roi.x, roi.y + roi.height * 2 / 10,
                   roi.width, roi.height * 8 / 10);
    inner &= imageRect;
    if (inner.width < 8 || inner.height < 8)
        return false;

    cv::Mat eye = gray(inner).clone();
    cv::GaussianBlur(eye, eye, cv::Size(5, 5), 0);

    cv::Mat bin;
    cv::threshold(eye, bin, 0, 255,
                  cv::THRESH_BINARY_INV | cv::THRESH_OTSU);
    const cv::Mat kernel =
        cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);

    const double darkRatio =
        cv::countNonZero(bin) / static_cast<double>(bin.rows * bin.cols);
    if (darkRatio < 0.02 || darkRatio > 0.6)
        return false;

    const cv::Moments m = cv::moments(bin, true);
    if (m.m00 < 20.0)
        return false;

    pupilOut.x = inner.x + static_cast<float>(m.m10 / m.m00);
    pupilOut.y = inner.y + static_cast<float>(m.m01 / m.m00);
    return true;
}

cv::Point2f GazeTracker::estimateHead(const TrackResult& r, bool& poseFresh,
                                      cv::Point2f& rawOut)
{
    poseFresh = false;
    if (!r.faceFound) {
        rawOut = rawHead_;
        return smoothHead_;
    }

    const bool freezeRef = calib_.headValid || calibFreezeRef_;
    const float fw = static_cast<float>(std::max(1, r.faceBox.width));
    const float fh = static_cast<float>(std::max(1, r.faceBox.height));
    const float cx = r.faceBox.x + r.faceBox.width * 0.5f;
    const float cy = r.faceBox.y + r.faceBox.height * 0.5f;

    if (!headRefInit_) {
        headRef_ = cv::Point2f(cx, cy);
        headRefInit_ = true;
        headRefN_ = 0;
    }
    if (!freezeRef) {
        const float refRate = (headRefN_++ < 60) ? 0.05f : 0.0035f;
        headRef_ = headRef_ * (1.f - refRate) + cv::Point2f(cx, cy) * refRate;
    }

    float tx = (cx - headRef_.x) / fw;
    float ty = (cy - headRef_.y) / fh;

    float px = 0.f;
    float py = 0.f;
    if (poseEnabled_ && r.eyes.size() >= 2) {
        const EyeInfo* best0 = nullptr;
        const EyeInfo* best1 = nullptr;
        for (const auto& e : r.eyes) {
            if (!best0 || e.box.width > best0->box.width) {
                best1 = best0;
                best0 = &e;
            } else if (!best1 || e.box.width > best1->box.width) {
                best1 = &e;
            }
        }

        if (best0 && best1) {
            const float y0 = best0->box.y + best0->box.height * 0.5f;
            const float y1 = best1->box.y + best1->box.height * 0.5f;
            if (std::fabs(y0 - y1) < 0.35f * fh) {
                const float mx0 = best0->box.x + best0->box.width * 0.5f;
                const float mx1 = best1->box.x + best1->box.width * 0.5f;
                cv::Point2f rel((mx0 + mx1) * 0.5f - cx,
                                (y0 + y1) * 0.5f - cy);
                rel.x /= fw;
                rel.y /= fh;

                if (!poseBiasInit_) {
                    poseBias_ = rel;
                    poseBiasInit_ = true;
                    poseBiasN_ = 0;
                }
                if (!freezeRef) {
                    const float rate = (poseBiasN_++ < 40) ? 0.05f : 0.0005f;
                    poseBias_ = poseBias_ * (1.f - rate) + rel * rate;
                }
                lastPose_ = cv::Point2f(-(rel.x - poseBias_.x),
                                        -(rel.y - poseBias_.y));
                framesNoPose_ = 0;
                poseFresh = true;
            }
        }
    }

    if (!poseFresh && ++framesNoPose_ > 15)
        lastPose_ *= 0.85f;

    px = poseEnabled_ ? lastPose_.x : 0.f;
    py = poseEnabled_ ? lastPose_.y : 0.f;

    const cv::Point2f headRaw(kTransWeight * tx + kPoseWeight * px,
                              kTransWeight * ty + kPoseWeight * py);
    rawOut = headRaw;
    rawHead_ = headRaw;

    if (calib_.headValid) {
        float hx = (headRaw.x - calib_.headCenter.x) / calib_.headScale.x;
        float hy = (headRaw.y - calib_.headCenter.y) / calib_.headScale.y;
        hx = clampf(hx, -1.f, 1.f);
        hy = clampf(hy, -1.f, 1.f);
        smoothHead_ = smoothHead_ * 0.55f + cv::Point2f(hx, hy) * 0.45f;
        return smoothHead_;
    }

    tx = autoRange(tx, extTx_, 0.10f);
    ty = autoRange(ty, extTy_, 0.10f);
    px = autoRange(px, extPx_, 0.006f);
    py = autoRange(py, extPy_, 0.006f);

    const cv::Point2f head(kTransWeight * tx + kPoseWeight * px,
                           kTransWeight * ty + kPoseWeight * py);
    smoothHead_ = smoothHead_ * 0.55f + head * 0.45f;
    return smoothHead_;
}

TrackResult GazeTracker::process(const cv::Mat& frameBgr)
{
    TrackResult res;
    if (frameBgr.empty()) {
        res.gaze = lastCtl_;
        return res;
    }

    cv::Mat gray;
    if (frameBgr.channels() == 3)
        cv::cvtColor(frameBgr, gray, cv::COLOR_BGR2GRAY);
    else if (frameBgr.channels() == 4)
        cv::cvtColor(frameBgr, gray, cv::COLOR_BGRA2GRAY);
    else
        gray = frameBgr.clone();
    if (gray.type() != CV_8UC1)
        gray.convertTo(gray, CV_8U);
    cv::equalizeHist(gray, gray);

    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));

    if (faces.empty()) {
        res.gazeEye = smoothGaze_;
        res.gazeHead = smoothHead_;
        res.rawEye = rawEye_;
        res.rawHead = rawHead_;
        res.gaze = lastCtl_;
        return res;
    }

    const cv::Rect bestFace = *std::max_element(
        faces.begin(), faces.end(),
        [](const cv::Rect& a, const cv::Rect& b) {
            return a.width * a.height < b.width * b.height;
        });

    res.faceFound = true;
    res.faceBox = bestFace;

    cv::Rect upper(bestFace.x, bestFace.y,
                   bestFace.width, bestFace.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    if (upper.width >= 8 && upper.height >= 8) {
        const cv::Size minEye(std::max(8, bestFace.width / 12),
                              std::max(8, bestFace.height / 14));
        eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0, minEye);
    }

    for (const auto& e : eyes) {
        EyeInfo info;
        info.box = e + cv::Point(upper.x, upper.y);
        info.hasPupil = findPupil(gray, info.box, info.pupil);
        res.eyes.push_back(info);
    }

    float gx = 0.f;
    float gy = 0.f;
    int n = 0;
    for (const auto& e : res.eyes) {
        if (!e.hasPupil || e.box.width < 8)
            continue;
        const float nx = (e.pupil.x - (e.box.x + e.box.width * 0.5f)) /
                         (e.box.width * 0.5f);
        const float ny = (e.pupil.y - (e.box.y + e.box.height * 0.5f)) /
                         (e.box.height * 0.5f);
        gx += nx;
        gy += ny;
        ++n;
    }

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / static_cast<float>(n), gy / static_cast<float>(n));
        raw.x = clampf(raw.x, -1.f, 1.f);
        raw.y = clampf(raw.y, -1.f, 1.f);
        rawEye_ = raw;

        if (calib_.eyeValid) {
            float ex = (raw.x - calib_.eyeCenter.x) / calib_.eyeScale.x;
            float ey = (raw.y - calib_.eyeCenter.y) / calib_.eyeScale.y;
            ex = clampf(ex, -1.f, 1.f);
            ey = clampf(ey, -1.f, 1.f);
            smoothGaze_ = smoothGaze_ * 0.6f + cv::Point2f(ex, ey) * 0.4f;
        } else {
            if (!eyeBiasInit_) {
                eyeBias_ = raw;
                eyeBiasInit_ = true;
                eyeBiasN_ = 0;
            }
            const float rate = (eyeBiasN_++ < 60) ? 0.05f : 0.0005f;
            eyeBias_ = eyeBias_ * (1.f - rate) + raw * rate;
            raw -= eyeBias_;

            const float ex = autoRange(raw.x, extX_, 0.12f, 0.9f);
            const float ey = autoRange(raw.y, extY_, 0.12f, 0.9f);
            smoothGaze_ = smoothGaze_ * 0.6f + cv::Point2f(ex, ey) * 0.4f;
        }
    } else {
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }

    res.rawEye = rawEye_;
    res.gazeEye = smoothGaze_;

    bool poseFresh = false;
    cv::Point2f headRaw(0.f, 0.f);
    res.gazeHead = estimateHead(res, poseFresh, headRaw);
    res.poseFresh = poseFresh;
    res.rawHead = headRaw;

    updateCalibration(rawEye_, headRaw, n > 0, true);

    cv::Point2f ctl;
    switch (mode_) {
    case ControlMode::EyeOnly:
        ctl = res.gazeEye;
        break;
    case ControlMode::HeadOnly:
        ctl = res.gazeHead;
        break;
    case ControlMode::Fused:
    default:
        ctl = cv::Point2f(kEyeWeight * res.gazeEye.x + kHeadWeight * res.gazeHead.x,
                          kEyeWeight * res.gazeEye.y + kHeadWeight * res.gazeHead.y);
        break;
    }
    ctl.x = clampf(ctl.x, -1.f, 1.f);
    ctl.y = clampf(ctl.y, -1.f, 1.f);
    lastCtl_ = ctl;
    res.gaze = ctl;
    return res;
}
