#include "palmprint/landmark/temporal_landmark_filter.h"

#include <QFileInfo>
#include <QSettings>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace palmprint::landmark {
namespace {

constexpr std::array<int, 5> StructuralIndices = {0, 5, 9, 13, 17};

float pointDistance(const cv::Point2f& first, const cv::Point2f& second) {
    const cv::Point2f difference = first - second;
    return std::sqrt(difference.dot(difference));
}

bool finiteHand(const HandLandmarks& hand) {
    for (const cv::Point2f& point : hand.points) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y)) return false;
    }
    for (float depth : hand.depth) {
        if (!std::isfinite(depth)) return false;
    }
    for (float confidence : hand.confidence) {
        if (!std::isfinite(confidence)) return false;
    }
    return std::isfinite(hand.detectionConfidence) &&
           std::isfinite(hand.presenceConfidence) &&
           std::isfinite(hand.handednessConfidence);
}

float palmScale(const HandLandmarks& hand) {
    const float width = pointDistance(hand.points[5], hand.points[17]);
    const cv::Point2f mcpCenter =
        (hand.points[5] + hand.points[9] + hand.points[13] + hand.points[17]) * 0.25F;
    const float length = pointDistance(hand.points[0], mcpCenter);
    return std::max({width, length, 1.0F});
}

float median(std::vector<float> values) {
    if (values.empty()) return 0.0F;
    const std::size_t middle = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle),
                     values.end());
    const float upper = values[middle];
    if (values.size() % 2 != 0) return upper;
    std::nth_element(values.begin(),
                     values.begin() + static_cast<std::ptrdiff_t>(middle - 1),
                     values.begin() + static_cast<std::ptrdiff_t>(middle));
    return (values[middle - 1] + upper) * 0.5F;
}

}  // namespace

float normalizedStructuralDistance(const HandLandmarks& first,
                                   const HandLandmarks& second) {
    double squaredDistance = 0.0;
    for (int index : StructuralIndices) {
        const cv::Point2f difference =
            first.points[static_cast<std::size_t>(index)] -
            second.points[static_cast<std::size_t>(index)];
        squaredDistance += static_cast<double>(difference.dot(difference));
    }
    const double rms = std::sqrt(squaredDistance / StructuralIndices.size());
    return static_cast<float>(rms / palmScale(second));
}

TemporalLandmarkFilter::TemporalLandmarkFilter(TemporalLandmarkOptions options)
    : options_(options) {
    options_.windowSize = std::max<std::size_t>(options_.windowSize, 1);
    options_.minimumStableFrames =
        std::clamp(options_.minimumStableFrames, std::size_t{1}, options_.windowSize);
    options_.frameSamplingInterval = std::max(options_.frameSamplingInterval, 1);
    options_.maximumOutlierMotion = std::max(options_.maximumOutlierMotion, 0.01F);
    options_.maximumNormalizedJitter =
        std::max(options_.maximumNormalizedJitter, 0.001F);
}

TemporalLandmarkOptions TemporalLandmarkFilter::loadOptions(
    const QString& iniPath, QString* warningMessage) {
    TemporalLandmarkOptions options;
    if (!QFileInfo::exists(iniPath)) {
        if (warningMessage != nullptr) {
            *warningMessage = QStringLiteral("关键点时序配置不存在，使用内置默认值：%1")
                                  .arg(iniPath);
        }
        return options;
    }

    QSettings settings(iniPath, QSettings::IniFormat);
    options.windowSize = static_cast<std::size_t>(settings.value(
        QStringLiteral("landmark_temporal/window_size"),
        static_cast<qulonglong>(options.windowSize)).toULongLong());
    options.minimumStableFrames = static_cast<std::size_t>(settings.value(
        QStringLiteral("landmark_temporal/minimum_stable_frames"),
        static_cast<qulonglong>(options.minimumStableFrames)).toULongLong());
    options.frameSamplingInterval = settings.value(
        QStringLiteral("landmark_temporal/frame_sampling_interval"),
        options.frameSamplingInterval).toInt();
    options.maximumOutlierMotion = settings.value(
        QStringLiteral("landmark_temporal/maximum_outlier_motion"),
        options.maximumOutlierMotion).toFloat();
    options.maximumNormalizedJitter = settings.value(
        QStringLiteral("landmark_temporal/maximum_normalized_jitter"),
        options.maximumNormalizedJitter).toFloat();

    const bool valid = options.windowSize >= 3 && options.windowSize <= 9 &&
                       options.minimumStableFrames >= 3 &&
                       options.minimumStableFrames <= options.windowSize &&
                       options.frameSamplingInterval >= 1 &&
                       options.frameSamplingInterval <= 30 &&
                       std::isfinite(options.maximumOutlierMotion) &&
                       options.maximumOutlierMotion >= 0.10F &&
                       options.maximumOutlierMotion <= 1.0F &&
                       std::isfinite(options.maximumNormalizedJitter) &&
                       options.maximumNormalizedJitter >= 0.01F &&
                       options.maximumNormalizedJitter <= 0.50F;
    if (!valid) {
        if (warningMessage != nullptr) {
            *warningMessage = QStringLiteral("关键点时序配置越界，使用内置工程默认值。");
        }
        return {};
    }
    return options;
}

void TemporalLandmarkFilter::reset() {
    history_.clear();
}

TemporalLandmarkResult TemporalLandmarkFilter::update(const HandLandmarks& sample) {
    TemporalLandmarkResult result;
    if (!finiteHand(sample)) {
        result.message = QStringLiteral("关键点包含 NaN 或无穷值。");
        return result;
    }

    if (history_.size() >= 2) {
        const HandLandmarks reference = medianHand();
        const float motion = normalizedStructuralDistance(sample, reference);
        if (!std::isfinite(motion) || motion > options_.maximumOutlierMotion) {
            result.hand = reference;
            result.acceptedFrameCount = history_.size();
            result.normalizedJitter = normalizedJitter(reference);
            result.stable = history_.size() >= options_.minimumStableFrames &&
                            result.normalizedJitter <= options_.maximumNormalizedJitter;
            result.message = QStringLiteral("已抑制一次关键点跳变（归一化位移 %1）。")
                                 .arg(motion, 0, 'f', 3);
            return result;
        }
    }

    history_.push_back(sample);
    while (history_.size() > options_.windowSize) history_.pop_front();

    result.hand = medianHand();
    result.sampleAccepted = true;
    result.acceptedFrameCount = history_.size();
    result.normalizedJitter = normalizedJitter(result.hand);
    result.stable = history_.size() >= options_.minimumStableFrames &&
                    result.normalizedJitter <= options_.maximumNormalizedJitter;
    result.message = result.stable
                         ? QStringLiteral("关键点时序已稳定。")
                         : QStringLiteral("正在收集稳定关键点序列。");
    return result;
}

const TemporalLandmarkOptions& TemporalLandmarkFilter::options() const noexcept {
    return options_;
}

HandLandmarks TemporalLandmarkFilter::medianHand() const {
    HandLandmarks result;
    if (history_.empty()) return result;

    for (std::size_t index = 0; index < result.points.size(); ++index) {
        std::vector<float> x;
        std::vector<float> y;
        std::vector<float> depth;
        std::vector<float> confidence;
        x.reserve(history_.size());
        y.reserve(history_.size());
        depth.reserve(history_.size());
        confidence.reserve(history_.size());
        for (const HandLandmarks& hand : history_) {
            x.push_back(hand.points[index].x);
            y.push_back(hand.points[index].y);
            depth.push_back(hand.depth[index]);
            confidence.push_back(hand.confidence[index]);
        }
        result.points[index] = cv::Point2f(median(std::move(x)), median(std::move(y)));
        result.depth[index] = median(std::move(depth));
        result.confidence[index] = median(std::move(confidence));
    }

    int leftVotes = 0;
    int rightVotes = 0;
    std::vector<float> detection;
    std::vector<float> presence;
    std::vector<float> handedness;
    detection.reserve(history_.size());
    presence.reserve(history_.size());
    handedness.reserve(history_.size());
    for (const HandLandmarks& hand : history_) {
        if (hand.side == HandSide::Left) ++leftVotes;
        if (hand.side == HandSide::Right) ++rightVotes;
        detection.push_back(hand.detectionConfidence);
        presence.push_back(hand.presenceConfidence);
        handedness.push_back(hand.handednessConfidence);
    }
    result.side = leftVotes == rightVotes
                      ? history_.back().side
                      : (leftVotes > rightVotes ? HandSide::Left : HandSide::Right);
    result.detectionConfidence = median(std::move(detection));
    result.presenceConfidence = median(std::move(presence));
    result.handednessConfidence = median(std::move(handedness));
    return result;
}

float TemporalLandmarkFilter::normalizedJitter(const HandLandmarks& reference) const {
    if (history_.size() <= 1) return 0.0F;
    std::vector<float> distances;
    distances.reserve(history_.size());
    for (const HandLandmarks& hand : history_) {
        distances.push_back(normalizedStructuralDistance(hand, reference));
    }
    return median(std::move(distances));
}

}  // namespace palmprint::landmark
