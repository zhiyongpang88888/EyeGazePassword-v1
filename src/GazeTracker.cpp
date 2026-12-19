#pragma warning(disable: 6294 6269 26495 26439 6201)
#include <opencv2/opencv.hpp>
#include "GazeTracker.h"

bool GazeTracker::load(const std::string& cascadeDir)
{
    bool okFace = faceCascade_.load(cascadeDir + "/haarcascade_frontalface_alt2.xml");
    bool okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye)
        okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut)
{
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 8 || roi.height < 8) return false;

    cv::Rect inner(roi.x + roi.width / 10, roi.y + roi.height / 10,
        roi.width * 8 / 10, roi.height * 8 / 10);
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 8 || inner.height < 8) return false;

    cv::Mat eye;
    cv::GaussianBlur(gray(inner), eye, cv::Size(3, 3), 0);

    cv::Mat bin;
    cv::threshold(eye, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);

    cv::Mat labels, stats, centroids;
    int ncomp = cv::connectedComponentsWithStats(bin, labels, stats, centroids, 8, CV_32S);
    int best = -1;
    double bestScore = -1;
    for (int i = 1; i < ncomp; i++) {
        int area = stats.at<int>(i, cv::CC_STAT_AREA);
        if (area < 15) continue;
        int w = stats.at<int>(i, cv::CC_STAT_WIDTH);
        int h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        if (w < 4 || h < 4) continue;
        float aspect = (float)w / h;
        if (aspect < 0.4f || aspect > 2.5f) continue;
        double score = area * (1.0 - std::fabs(aspect - 1.0));
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) return false;

    pupilOut.x = inner.x + (float)centroids.at<double>(best, 0);
    pupilOut.y = inner.y + (float)centroids.at<double>(best, 1);
    return true;
}

TrackResult GazeTracker::process(const cv::Mat& frame)
{
    TrackResult res;
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray, gray);

    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) {
        hasPrev_ = false;
        prevPupils_.clear();
        return res;
    }

    res.faceFound = true;
    res.faceBox = faces[0];

    cv::Rect upper(res.faceBox.x, res.faceBox.y,
        res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
        cv::Size(res.faceBox.width / 12, res.faceBox.height / 14));

    for (auto& e : eyes) {
        EyeInfo info;
        info.box = e + cv::Point(upper.x, upper.y);

        bool tracked = false;
        if (hasPrev_ && !prevGray_.empty() &&
            prevGray_.size() == gray.size() && prevGray_.type() == gray.type()) {
            cv::Point2f boxCenter(info.box.x + info.box.width * 0.5f,
                info.box.y + info.box.height * 0.5f);
            int bestIdx = -1;
            float bestDist = 1e9f;
            for (size_t k = 0; k < prevPupils_.size(); ++k) {
                if (prevPupils_[k].x < 0) continue;
                float d = (float)cv::norm(prevPupils_[k] - boxCenter);
                if (d < bestDist) { bestDist = d; bestIdx = (int)k; }
            }
            float maxDist = std::max(info.box.width, info.box.height) * 1.5f;
            if (bestIdx >= 0 && bestDist < maxDist) {
                std::vector<cv::Point2f> p0{ prevPupils_[bestIdx] }, p1;
                std::vector<uchar> st;
                std::vector<float> err;
                cv::calcOpticalFlowPyrLK(prevGray_, gray, p0, p1, st, err,
                    cv::Size(21, 21), 3);
                if (st.size() == 1 && st[0] && info.box.contains(p1[0])) {
                    info.pupil = p1[0];
                    info.hasPupil = true;
                    tracked = true;
                }
            }
        }
        if (!tracked)
            info.hasPupil = findPupil(gray, info.box, info.pupil);

        res.eyes.push_back(info);
    }

    prevGray_ = gray.clone();
    prevPupils_.clear();
    for (auto& e : res.eyes)
        prevPupils_.push_back(e.hasPupil ? e.pupil : cv::Point2f(-1.f, -1.f));
    hasPrev_ = true;

    float gx = 0, gy = 0; int n = 0;
    float faceCX = res.faceBox.x + res.faceBox.width * 0.5f;
    float faceCY = res.faceBox.y + res.faceBox.height * 0.35f;
    for (auto& e : res.eyes) {
        if (!e.hasPupil) continue;
        float nx = (e.pupil.x - faceCX) / (res.faceBox.width * 0.5f);
        float ny = (e.pupil.y - faceCY) / (res.faceBox.width * 0.5f);
        gx += nx; gy += ny; ++n;
    }

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / n, gy / n);
        const float ax = 0.10f;
        const float ay = 0.10f;
        raw.x = std::max(-1.f, std::min(1.f, raw.x / ax * 0.9f));
        raw.y = std::max(-1.f, std::min(1.f, raw.y / ay * 0.9f));

        smoothGaze_ = smoothGaze_ * 0.6f + raw * 0.4f;
    }
    else {
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.gaze = smoothGaze_;
    return res;
}