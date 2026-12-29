#pragma once

#include <opencv2/core/mat.hpp>

#include <cstddef>

namespace palmprint::capture {

struct FrameQualityMetrics {
    double sharpness = 0.0;
    double brightness = 0.0;
    double brightnessScore = 0.0;
    double overallScore = 0.0;
    bool acceptable = false;
};

class FrameQualityEvaluator final {
public:
    static FrameQualityMetrics evaluate(const cv::Mat& frame);
};

class BestFrameSelector final {
public:
    bool consider(const cv::Mat& frame);
    void reset();

    [[nodiscard]] bool hasBestFrame() const noexcept;
    [[nodiscard]] cv::Mat bestFrame() const;
    [[nodiscard]] FrameQualityMetrics bestMetrics() const noexcept;
    [[nodiscard]] std::size_t candidateCount() const noexcept;

private:
    cv::Mat bestFrame_;
    FrameQualityMetrics bestMetrics_;
    std::size_t candidateCount_ = 0;
};

}  // namespace palmprint::capture
