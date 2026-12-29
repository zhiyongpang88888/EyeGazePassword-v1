#pragma once

#include "palmprint/landmark/hand_landmarks.h"

#include <opencv2/core/mat.hpp>

#include <array>

namespace palmprint::landmark {

cv::Mat drawHandLandmarks(const cv::Mat& image,
                          const HandLandmarks& landmarks,
                          const std::array<cv::Point2f, 4>* roiCorners = nullptr);

}  // namespace palmprint::landmark
