#pragma once

#include <chrono>
#include <opencv2/core.hpp>

struct SelectionResult {
    int cell = 0;
    float progress = 0.f;
    bool selected = false;
};

// Maps gaze coordinates to a grid cell and confirms selections by dwell time.
class GazeSelector {
public:
    using Clock = std::chrono::steady_clock;

    explicit GazeSelector(std::chrono::milliseconds dwellTime = std::chrono::milliseconds(1000));

    SelectionResult update(const cv::Point2f& gaze, bool trackingValid, Clock::time_point now);
    SelectionResult updateCell(int cell, bool trackingValid, Clock::time_point now);
    void reset();

private:
    int mapToCell(const cv::Point2f& gaze) const;

    std::chrono::milliseconds dwellTime_;
    int currentCell_ = 0;
    int stableFrames_ = 0;
    int selectedCell_ = 0;
    bool armed_ = true;
    Clock::time_point dwellStart_{};
};
