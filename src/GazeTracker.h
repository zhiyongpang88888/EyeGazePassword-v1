// GazeTracker.h
#pragma once
#include <opencv2/opencv.hpp>

struct EyeInfo {
    cv::Rect box;
    cv::Point2f pupil;
    bool hasPupil = false;
};

struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    cv::Point2f gaze = { 0.f, 0.f };
    bool isJustCalibrated = false;
};

class GazeTracker {
public:
    bool load(const std::string& cascadeDir);
    TrackResult process(const cv::Mat& frame);
    void calibrate() { calibrateNext_ = true; }

private:
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut);

    // 防抖与校准状态
    cv::Point2f smoothGaze_{ 0.f, 0.f };
    cv::Point2f gazeBias_{ 0.f, 0.f };
    bool calibrateNext_ = false;
    bool kfInited_ = false;
    int framesLostEyes_ = 0;

    // ===== 新增：四象限独立量程记录 =====
    float maxXPos_ = 0.01f; // 向右极值
    float maxXNeg_ = 0.01f; // 向左极值
    float maxYPos_ = 0.01f; // 向下极值
    float maxYNeg_ = 0.01f; // 向上极值

    // 锁定眼框
    cv::Rect lastEyeBox_[2];
    bool hasLastEye_[2] = { false, false };
};