#include "palmprint/capture/frame_quality.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace palmprint::capture {
namespace {

double clamp01(double value) {
    return std::clamp(value, 0.0, 1.0);
}

}  // namespace

FrameQualityMetrics FrameQualityEvaluator::evaluate(const cv::Mat& frame) {
    FrameQualityMetrics metrics;
    if (frame.empty()) {
        return metrics;
    }

    cv::Mat gray;
    if (frame.channels() == 1) {
        gray = frame;
    } else if (frame.channels() == 3) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else if (frame.channels() == 4) {
        cv::cvtColor(frame, gray, cv::COLOR_BGRA2GRAY);
    } else {
        return metrics;
    }

    cv::Mat gray8;
    if (gray.depth() == CV_8U) {
        gray8 = gray;
    } else {
        cv::normalize(gray, gray8, 0.0, 255.0, cv::NORM_MINMAX, CV_8U);
    }

    cv::Mat laplacian;
    cv::Laplacian(gray8, laplacian, CV_64F);
    cv::Scalar mean;
    cv::Scalar standardDeviation;
    cv::meanStdDev(laplacian, mean, standardDeviation);

    metrics.sharpness = standardDeviation[0] * standardDeviation[0];
    metrics.brightness = cv::mean(gray8)[0];

    const double brightnessDistance = std::abs(metrics.brightness - 127.5) / 127.5;
    metrics.brightnessScore = clamp01(1.0 - brightnessDistance);
    const double sharpnessScore = clamp01(1.0 - std::exp(-metrics.sharpness / 150.0));
    metrics.overallScore = clamp01(0.75 * sharpnessScore + 0.25 * metrics.brightnessScore);
    metrics.acceptable = metrics.sharpness >= 20.0 &&
                         metrics.brightness >= 35.0 &&
                         metrics.brightness <= 220.0;
    return metrics;
}

bool BestFrameSelector::consider(const cv::Mat& frame) {
    ++candidateCount_;
    const FrameQualityMetrics metrics = FrameQualityEvaluator::evaluate(frame);
    if (frame.empty() || !metrics.acceptable) {
        return false;
    }

    if (bestFrame_.empty() || metrics.overallScore > bestMetrics_.overallScore) {
        bestFrame_ = frame.clone();
        bestMetrics_ = metrics;
        return true;
    }
    return false;
}

void BestFrameSelector::reset() {
    bestFrame_.release();
    bestMetrics_ = {};
    candidateCount_ = 0;
}

bool BestFrameSelector::hasBestFrame() const noexcept {
    return !bestFrame_.empty();
}

cv::Mat BestFrameSelector::bestFrame() const {
    return bestFrame_.clone();
}

FrameQualityMetrics BestFrameSelector::bestMetrics() const noexcept {
    return bestMetrics_;
}

std::size_t BestFrameSelector::candidateCount() const noexcept {
    return candidateCount_;
}

}  // namespace palmprint::capture
