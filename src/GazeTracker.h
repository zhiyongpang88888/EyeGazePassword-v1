#pragma once
#pragma warning(disable: 6294 6269 26495 26439 6201)
#include <opencv2/opencv.hpp>
#include <vector>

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
};

class GazeTracker {
public:
    bool load(const std::string& cascadeDir);
    TrackResult process(const cv::Mat& frame);

private:
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    cv::Point2f smoothGaze_{ 0.f, 0.f };
    int framesLostEyes_ = 0;

    // 光流辅助跟踪状态
    cv::Mat prevGray_;
    std::vector<cv::Point2f> prevPupils_;
    bool hasPrev_ = false;

    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut);
};