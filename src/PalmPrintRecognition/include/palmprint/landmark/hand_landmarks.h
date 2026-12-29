#pragma once

#include <QString>

#include <opencv2/core/types.hpp>

#include <array>

namespace palmprint::landmark {

enum class HandSide {
    Unknown,
    Left,
    Right
};

enum class LandmarkFailure {
    None,
    EmptyImage,
    ModelMissing,
    ModelLoadFailed,
    InferenceFailed,
    InvalidOutput,
    NoHand,
    LowConfidence
};

struct HandLandmarks {
    std::array<cv::Point2f, 21> points{};
    std::array<float, 21> depth{};
    // MediaPipe Hand Landmarker does not expose per-point visibility. These
    // entries intentionally carry the model's hand-presence confidence.
    std::array<float, 21> confidence{};
    HandSide side = HandSide::Unknown;
    float detectionConfidence = 0.0F;
    float presenceConfidence = 0.0F;
    float handednessConfidence = 0.0F;
};

struct LandmarkResult {
    HandLandmarks hand;
    LandmarkFailure failure = LandmarkFailure::None;
    QString message;

    [[nodiscard]] bool ok() const noexcept {
        return failure == LandmarkFailure::None;
    }
};

QString handSideName(HandSide side);

}  // namespace palmprint::landmark
