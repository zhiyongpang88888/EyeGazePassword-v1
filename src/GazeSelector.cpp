#include "GazeSelector.h"

#include <algorithm>
#include <cmath>

GazeSelector::GazeSelector(std::chrono::milliseconds dwellTime)
    : dwellTime_(dwellTime)
{
}

int GazeSelector::mapToCell(const cv::Point2f& gaze) const
{
    constexpr float deadZone = 0.35f;
    constexpr float idleZone = 0.15f;
    if (std::fabs(gaze.x) < idleZone && std::fabs(gaze.y) < idleZone)
        return 0;

    const int column = gaze.x < -deadZone ? 0 : (gaze.x > deadZone ? 2 : 1);
    const int row = gaze.y < -deadZone ? 0 : (gaze.y > deadZone ? 2 : 1);
    return row * 3 + column + 1;
}

SelectionResult GazeSelector::update(const cv::Point2f& gaze, bool trackingValid,
                                     Clock::time_point now)
{
    const int targetCell = trackingValid ? mapToCell(gaze) : 0;
    return updateCell(targetCell, trackingValid, now);
}

SelectionResult GazeSelector::updateCell(int cell, bool trackingValid,
                                         Clock::time_point now)
{
    SelectionResult result;
    const int targetCell = trackingValid && cell >= 1 && cell <= 9 ? cell : 0;

    if (targetCell == 0) {
        currentCell_ = 0;
        stableFrames_ = 0;
        selectedCell_ = 0;
        armed_ = true;
        return result;
    }

    if (!armed_) {
        if (targetCell == selectedCell_) {
            // 已经选中过这个格子：不再触发选择（防止同一个数字重复输入），
            // 但候选格仍要显示出来，用户才能看到自己正（还）看着哪一格。
            result.cell = targetCell;
            return result;
        }
        armed_ = true;
        selectedCell_ = 0;
    }

    if (targetCell != currentCell_) {
        currentCell_ = targetCell;
        stableFrames_ = 1;
        dwellStart_ = now;
    } else {
        ++stableFrames_;
    }

    result.cell = currentCell_;
    if (stableFrames_ < 3)
        return result;

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - dwellStart_);
    result.progress = dwellTime_.count() <= 0
        ? 1.f
        : std::min(1.f, static_cast<float>(elapsed.count()) / dwellTime_.count());
    if (result.progress >= 1.f) {
        result.selected = true;
        selectedCell_ = currentCell_;
        armed_ = false;
        currentCell_ = 0;
        stableFrames_ = 0;
    }
    return result;
}

void GazeSelector::reset()
{
    currentCell_ = 0;
    stableFrames_ = 0;
    selectedCell_ = 0;
    armed_ = true;
    dwellStart_ = Clock::time_point{};
}
