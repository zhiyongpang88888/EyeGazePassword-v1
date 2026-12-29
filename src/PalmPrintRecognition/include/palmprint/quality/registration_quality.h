#pragma once

#include "palmprint/landmark/hand_landmarks.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <opencv2/core/mat.hpp>

#include <array>
#include <optional>
#include <vector>

namespace palmprint::quality {

enum class QualityIssueCode {
    EmptyInput, NonFiniteValue, NoHand, Blurred, LowTexture, TooDark,
    Overexposed, PalmTooSmall, PalmTooLarge, IncompleteLandmarks,
    RoiOutOfBounds, InvalidPose, ClosedOrOccludedPalm, PalmSurfaceUnverified,
    LowConfidence, UnstableCapture, LowOverallScore
};

struct QualityIssue {
    QualityIssueCode code = QualityIssueCode::EmptyInput;
    bool hardFailure = false;
    QString message;
    QString suggestion;
};

struct PalmQualityOptions {
    double minimumOverallScore = 0.35;
    double minimumSharpness = 6.0;
    double minimumLocalContrast = 1.5;
    double minimumBrightness = 35.0;
    double maximumBrightness = 225.0;
    double idealBrightnessMinimum = 65.0;
    double idealBrightnessMaximum = 205.0;
    double brightnessScoreMinimum = 25.0;
    double brightnessScoreMaximum = 240.0;
    int darkPixelThreshold = 20;
    int brightPixelThreshold = 245;
    double maximumDarkPixelRatio = 0.35;
    double maximumBrightPixelRatio = 0.35;
    double clippingPenaltyRatio = 0.30;
    double minimumPalmCoverage = 0.06;
    double maximumPalmCoverage = 0.80;
    double idealPalmCoverageMinimum = 0.18;
    double idealPalmCoverageMaximum = 0.55;
    int minimumValidLandmarks = 18;
    double minimumLandmarkConfidence = 0.50;
    double minimumDetectionConfidence = 0.50;
    double minimumPresenceConfidence = 0.50;
    double minimumHandednessConfidence = 0.50;
    double maximumMcpLineResidual = 0.35;
    double maximumWristLateralOffset = 0.75;
    double minimumPalmAspectRatio = 0.30;
    double maximumPalmAspectRatio = 2.50;
    double minimumFingerExtensionRatio = 0.80;
    double minimumMeanFingerExtensionRatio = 0.88;
    double minimumFingerJointCosine = 0.20;
    double minimumMeanFingerJointCosine = 0.70;
    double maximumTemporalJitter = 0.08;
    double palmTextureInteriorMarginRatio = 0.10;
    double palmLineCannyLow = 30.0;
    double palmLineCannyHigh = 90.0;
    int palmRidgeKernelSize = 15;
    double palmRidgeThreshold = 8.0;
    double minimumPalmLineDensity = 0.018;
    double minimumPalmRidgeMean = 4.5;
    double minimumPalmRidgePixelRatio = 0.14;
    int minimumPalmEvidenceChecks = 2;
    double sharpnessScale = 28.0;
    double contrastScale = 7.0;
    double sharpnessTextureWeight = 0.65;
    double contrastTextureWeight = 0.35;
    double textureWeight = 0.28;
    double illuminationWeight = 0.18;
    double coverageWeight = 0.14;
    double completenessWeight = 0.14;
    double poseWeight = 0.14;
    double confidenceWeight = 0.12;
};

struct PalmQualityContext {
    cv::Mat sourceImage;
    cv::Mat normalizedRoi;
    std::optional<landmark::HandLandmarks> landmarks;
    std::array<cv::Point2f, 4> roiCorners{};
    bool roiGeometryAvailable = false;
    bool requireGeometry = true;
    QString upstreamFailure;
    double temporalJitter = -1.0;
    int temporalFrameCount = 0;
};

struct PalmQualityReport {
    static constexpr int AlgorithmVersion = 2;
    QString diagnosticVersion = QStringLiteral("PQ1.1");
    double sharpness = 0.0;
    double localContrast = 0.0;
    double brightness = 0.0;
    double darkPixelRatio = 0.0;
    double brightPixelRatio = 0.0;
    double clippedPixelRatio = 1.0;
    double palmCoverage = 0.0;
    double landmarkCompleteness = 0.0;
    double meanLandmarkConfidence = 0.0;
    double poseDeviation = 0.0;
    double minimumFingerExtension = 0.0;
    double meanFingerExtension = 0.0;
    double minimumFingerJointCosine = -1.0;
    double meanFingerJointCosine = -1.0;
    double palmLineDensity = 0.0;
    double palmRidgeMean = 0.0;
    double palmRidgePixelRatio = 0.0;
    double palmSurfaceScore = 0.0;
    double sharpnessScore = 0.0;
    double contrastScore = 0.0;
    double textureScore = 0.0;
    double illuminationScore = 0.0;
    double coverageScore = 0.0;
    double completenessScore = 0.0;
    double poseScore = 0.0;
    double confidenceScore = 0.0;
    double overallScore = 0.0;
    bool geometryEvaluated = false;
    bool hardFailure = false;
    bool acceptable = false;
    QString failureReason;
    std::vector<QualityIssue> issues;

    [[nodiscard]] QStringList suggestions() const;
    [[nodiscard]] QString diagnosticSummary() const;
    [[nodiscard]] QJsonObject toJson() const;
};

using RegistrationQualityReport = PalmQualityReport;

class PalmQualityEvaluator final {
public:
    static PalmQualityOptions loadOptions(const QString& iniPath,
                                          QString* warningMessage = nullptr);
    static PalmQualityReport evaluate(const PalmQualityContext& context,
                                      const PalmQualityOptions& options = {});
    static PalmQualityReport evaluateRoi(const cv::Mat& normalizedRoi,
                                         const PalmQualityOptions& options = {});
};

class RegistrationQualityEvaluator final {
public:
    static RegistrationQualityReport evaluate(const cv::Mat& normalizedRoi) {
        return PalmQualityEvaluator::evaluateRoi(normalizedRoi);
    }
};

QString qualityIssueCodeName(QualityIssueCode code);

}  // namespace palmprint::quality
