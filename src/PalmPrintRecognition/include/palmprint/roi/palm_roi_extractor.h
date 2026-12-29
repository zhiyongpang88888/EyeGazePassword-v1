#pragma once

#include "palmprint/landmark/hand_landmarks.h"

#include <QString>

#include <opencv2/core/mat.hpp>

#include <array>

namespace palmprint::roi {

enum class PalmRoiFailure {
    None,
    EmptyImage,
    LowConfidence,
    OutOfBounds,
    DegenerateGeometry,
    WarpFailed
};

struct PalmRoiOptions {
    int outputSize = 256;
    float minimumLandmarkConfidence = 0.5F;
    float minimumArea = 400.0F;
    float minimumPalmAspectRatio = 0.30F;
    float maximumPalmAspectRatio = 2.50F;
    float maximumWristLateralOffset = 0.75F;
    float maximumMcpLineResidual = 0.35F;
};

struct NormalizedPalmRoi {
    cv::Mat image;
    cv::Matx33f sourceToRoi = cv::Matx33f::eye();
    std::array<cv::Point2f, 4> sourceCorners{};
    PalmRoiFailure failure = PalmRoiFailure::None;
    QString failureReason;

    [[nodiscard]] bool ok() const noexcept {
        return failure == PalmRoiFailure::None && !image.empty();
    }
};

class PalmRoiExtractor final {
public:
    static NormalizedPalmRoi extract(
        const cv::Mat& source,
        const landmark::HandLandmarks& landmarks,
        const PalmRoiOptions& options = {});
};

}  // namespace palmprint::roi
