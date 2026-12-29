#include "palmprint/roi/palm_roi_extractor.h"

#include <opencv2/imgproc.hpp>
#include <opencv2/geometry/2d.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace palmprint::roi {
namespace {

NormalizedPalmRoi fail(PalmRoiFailure failure, const QString& reason) {
    NormalizedPalmRoi result;
    result.failure = failure;
    result.failureReason = reason;
    return result;
}

bool finitePoint(const cv::Point2f& point) {
    return std::isfinite(point.x) && std::isfinite(point.y);
}

float vectorLength(const cv::Point2f& vector) {
    return std::sqrt(vector.dot(vector));
}

cv::Point2f principalMcpAxis(const std::array<cv::Point2f, 4>& points,
                             const cv::Point2f& center) {
    double xx = 0.0;
    double xy = 0.0;
    double yy = 0.0;
    for (const cv::Point2f& point : points) {
        const double x = point.x - center.x;
        const double y = point.y - center.y;
        xx += x * x;
        xy += x * y;
        yy += y * y;
    }
    const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
    cv::Point2f axis(static_cast<float>(std::cos(angle)),
                     static_cast<float>(std::sin(angle)));
    if (axis.dot(points.back() - points.front()) < 0.0F) axis *= -1.0F;
    return axis;
}

}  // namespace

NormalizedPalmRoi PalmRoiExtractor::extract(
    const cv::Mat& source,
    const landmark::HandLandmarks& landmarks,
    const PalmRoiOptions& options) {
    if (source.empty()) {
        return fail(PalmRoiFailure::EmptyImage, QStringLiteral("ROI 失败：输入图像为空。"));
    }
    if (options.outputSize <= 1) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：输出尺寸必须大于 1。"));
    }

    constexpr int structuralIndices[] = {0, 5, 9, 13, 17};
    for (int index : structuralIndices) {
        const std::size_t offset = static_cast<std::size_t>(index);
        if (landmarks.confidence[offset] < options.minimumLandmarkConfidence) {
            return fail(
                PalmRoiFailure::LowConfidence,
                QStringLiteral("ROI 失败：结构关键点 #%1 置信度 %2 低于阈值 %3。")
                    .arg(index)
                    .arg(landmarks.confidence[offset], 0, 'f', 3)
                    .arg(options.minimumLandmarkConfidence, 0, 'f', 2));
        }
        if (!finitePoint(landmarks.points[offset])) {
            return fail(PalmRoiFailure::DegenerateGeometry,
                        QStringLiteral("ROI 失败：关键点包含 NaN 或无穷值。"));
        }
    }

    const cv::Point2f wrist = landmarks.points[0];
    const cv::Point2f indexMcp = landmarks.points[5];
    const cv::Point2f middleMcp = landmarks.points[9];
    const cv::Point2f ringMcp = landmarks.points[13];
    const cv::Point2f pinkyMcp = landmarks.points[17];
    const std::array<cv::Point2f, 4> mcpPoints = {
        indexMcp, middleMcp, ringMcp, pinkyMcp
    };
    const cv::Point2f mcpCenter =
        (indexMcp + middleMcp + ringMcp + pinkyMcp) * 0.25F;

    cv::Point2f across = principalMcpAxis(mcpPoints, mcpCenter);
    float minimumProjection = std::numeric_limits<float>::max();
    float maximumProjection = std::numeric_limits<float>::lowest();
    for (const cv::Point2f& point : mcpPoints) {
        const float projection = (point - mcpCenter).dot(across);
        minimumProjection = std::min(minimumProjection, projection);
        maximumProjection = std::max(maximumProjection, projection);
    }
    const float mcpWidth = maximumProjection - minimumProjection;
    if (!std::isfinite(mcpWidth) || mcpWidth < 8.0F) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：掌指关节横向尺度退化。"));
    }

    const cv::Point2f normal(-across.y, across.x);
    float maximumLineResidual = 0.0F;
    for (const cv::Point2f& point : mcpPoints) {
        maximumLineResidual =
            std::max(maximumLineResidual, std::abs((point - mcpCenter).dot(normal)));
    }
    if (maximumLineResidual / mcpWidth > options.maximumMcpLineResidual) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：掌指关节排列弯曲或侧倾过大，请正对镜头并自然张开手掌。"));
    }

    cv::Point2f down = wrist - mcpCenter;
    const float wristLateralOffset = std::abs(down.dot(across)) / mcpWidth;
    if (!std::isfinite(wristLateralOffset) ||
        wristLateralOffset > options.maximumWristLateralOffset) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：腕部横向偏移过大，请让手掌正对镜头。"));
    }
    down -= across * down.dot(across);
    const float palmLength = vectorLength(down);
    if (!std::isfinite(palmLength) || palmLength < 8.0F) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：腕部到掌指关节的纵向尺度退化。"));
    }
    const float palmAspectRatio = palmLength / mcpWidth;
    if (!std::isfinite(palmAspectRatio) ||
        palmAspectRatio < options.minimumPalmAspectRatio ||
        palmAspectRatio > options.maximumPalmAspectRatio) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：掌心长宽比例异常（%1），请调整距离和正对姿态。")
                        .arg(palmAspectRatio, 0, 'f', 2));
    }
    down *= 1.0F / palmLength;

    const float topHalfWidth = mcpWidth * 0.55F;
    const float bottomHalfWidth = mcpWidth * 0.48F;
    const cv::Point2f topCenter = mcpCenter + down * (palmLength * 0.08F);
    const cv::Point2f bottomCenter = mcpCenter + down * (palmLength * 0.88F);

    std::array<cv::Point2f, 4> corners = {
        topCenter - across * topHalfWidth,
        topCenter + across * topHalfWidth,
        bottomCenter + across * bottomHalfWidth,
        bottomCenter - across * bottomHalfWidth
    };
    for (const cv::Point2f& point : corners) {
        if (!finitePoint(point)) {
            return fail(PalmRoiFailure::DegenerateGeometry,
                        QStringLiteral("ROI 失败：四边形包含无效坐标。"));
        }
        if (point.x < 0.0F || point.y < 0.0F ||
            point.x > static_cast<float>(source.cols - 1) ||
            point.y > static_cast<float>(source.rows - 1)) {
            return fail(
                PalmRoiFailure::OutOfBounds,
                QStringLiteral("ROI 失败：掌心四边形越出图像边界；请让完整手掌和腕部进入画面。"));
        }
    }

    std::vector<cv::Point2f> contour(corners.begin(), corners.end());
    const double area = std::abs(cv::contourArea(contour));
    if (!std::isfinite(area) || area < options.minimumArea || !cv::isContourConvex(contour)) {
        return fail(
            PalmRoiFailure::DegenerateGeometry,
            QStringLiteral("ROI 失败：掌心四边形退化或面积过小（%1 px²）。")
                .arg(area, 0, 'f', 1));
    }

    const float maximum = static_cast<float>(options.outputSize - 1);
    const std::array<cv::Point2f, 4> destination = {
        cv::Point2f(0.0F, 0.0F),
        cv::Point2f(maximum, 0.0F),
        cv::Point2f(maximum, maximum),
        cv::Point2f(0.0F, maximum)
    };
    const cv::Mat transform = cv::getPerspectiveTransform(corners.data(), destination.data());
    if (transform.empty() || std::abs(cv::determinant(transform)) < 1.0e-10) {
        return fail(PalmRoiFailure::DegenerateGeometry,
                    QStringLiteral("ROI 失败：透视变换矩阵退化。"));
    }

    NormalizedPalmRoi result;
    result.sourceCorners = corners;
    cv::Mat floatTransform;
    transform.convertTo(floatTransform, CV_32F);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            result.sourceToRoi(row, column) = floatTransform.at<float>(row, column);
        }
    }
    cv::warpPerspective(source,
                        result.image,
                        transform,
                        cv::Size(options.outputSize, options.outputSize),
                        cv::INTER_LINEAR,
                        cv::BORDER_REPLICATE);
    if (result.image.empty() || result.image.cols != options.outputSize ||
        result.image.rows != options.outputSize) {
        return fail(PalmRoiFailure::WarpFailed,
                    QStringLiteral("ROI 失败：透视归一化未产生目标尺寸图像。"));
    }
    result.failure = PalmRoiFailure::None;
    return result;
}

}  // namespace palmprint::roi
