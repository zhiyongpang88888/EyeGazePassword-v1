// GazeTracker.cpp
#include "GazeTracker.h"
#include <iostream>
#include <cmath>

bool GazeTracker::load(const std::string& cascadeDir) {
    bool okFace = faceCascade_.load(cascadeDir + "/haarcascade_frontalface_alt2.xml");
    bool okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye) okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut) {
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 8 || roi.height < 8) return false;

    // 去掉上方 20%（防眉毛）
    cv::Rect inner(roi.x, roi.y + roi.height * 2 / 10, roi.width, roi.height * 8 / 10);
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 8 || inner.height < 8) return false;

    cv::Mat eye = gray(inner);
    cv::GaussianBlur(eye, eye, cv::Size(3, 3), 0);

    // 核心：找最暗的 15% 的像素，它绝对是黑眼珠！
    double minVal, maxVal;
    cv::minMaxLoc(eye, &minVal, &maxVal);
    float threshold = minVal + (maxVal - minVal) * 0.15f;

    // 二值化，提取黑眼珠
    cv::Mat bin = (eye < threshold);

    cv::Moments m = cv::moments(bin, true);
    if (m.m00 < 10.0) return false;

    // 返回黑眼珠质心
    pupilOut.x = inner.x + (float)(m.m10 / m.m00);
    pupilOut.y = inner.y + (float)(m.m01 / m.m00);
    return true;
}

TrackResult GazeTracker::process(const cv::Mat& frame) {
    TrackResult res;
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray, gray);

    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) return res;

    res.faceFound = true;
    res.faceBox = faces[0];

    cv::Rect upper(res.faceBox.x, res.faceBox.y, res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
        cv::Size(res.faceBox.width / 12, res.faceBox.height / 14));

    float gx = 0, gy = 0; int n = 0;

    for (int i = 0; i < eyes.size() && i < 2; i++) {
        EyeInfo info;
        info.box = eyes[i] + cv::Point(upper.x, upper.y);

        // 眼框锁定：如果新框和旧框位置没差太多，强行用旧框，绝对不许抖
        if (hasLastEye_[i]) {
            if (std::abs(info.box.x - lastEyeBox_[i].x) < info.box.width &&
                std::abs(info.box.y - lastEyeBox_[i].y) < info.box.height) {
                info.box = lastEyeBox_[i];
            }
        }
        lastEyeBox_[i] = info.box;
        hasLastEye_[i] = true;

        info.hasPupil = findPupil(gray, info.box, info.pupil);
        res.eyes.push_back(info);

        if (info.hasPupil) {
            // 计算相对偏移
            float nx = (info.pupil.x - (info.box.x + info.box.width * 0.5f)) / (info.box.width * 0.5f);
            float ny = (info.pupil.y - (info.box.y + info.box.height * 0.5f)) / (info.box.height * 0.5f);
            gx += nx; gy += ny; n++;
        }
    }

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / n, gy / n);

        // C 键校准
        if (calibrateNext_) {
            gazeBias_ = raw;
            smoothGaze_ = { 0.f, 0.f }; // 重置光标位置
            calibrateNext_ = false;
            res.isJustCalibrated = true;
            std::cout << "[CALIBRATE] 视线基准已重置\n";
        }
        raw.x -= gazeBias_.x;
        raw.y -= gazeBias_.y;

        // 核心：固定放大 8 倍！不搞动态量程，保证四边绝对均匀！
        raw.x *= 8.0f;
        raw.y *= 8.0f;

        // 限制范围
        raw.x = std::max(-1.f, std::min(1.f, raw.x));
        raw.y = std::max(-1.f, std::min(1.f, raw.y));

        // 轻量平滑：既跟手又不会抖成帕金森
        smoothGaze_ = smoothGaze_ * 0.6f + raw * 0.4f;
    }
    else {
        if (++framesLostEyes_ > 10) {
            smoothGaze_ *= 0.9f;
        }
    }
    res.gaze = smoothGaze_;
    return res;
}