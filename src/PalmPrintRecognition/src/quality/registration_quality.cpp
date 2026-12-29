#include "palmprint/quality/registration_quality.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QLoggingCategory>
#include <QSettings>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

Q_LOGGING_CATEGORY(palmQualityLog, "palmprint.quality")

namespace palmprint::quality {
namespace {

double clamp01(double value) { return std::clamp(value, 0.0, 1.0); }
bool finitePoint(const cv::Point2f& point) { return std::isfinite(point.x) && std::isfinite(point.y); }
double vectorLength(const cv::Point2f& value) { return std::sqrt(static_cast<double>(value.dot(value))); }

double directionCosine(const cv::Point2f& first, const cv::Point2f& second) {
    const double denominator = vectorLength(first) * vectorLength(second);
    return denominator > 1.0e-9
               ? std::clamp(static_cast<double>(first.dot(second)) / denominator, -1.0, 1.0)
               : -1.0;
}

void addIssue(PalmQualityReport& report, QualityIssueCode code, bool hard,
              const QString& message, const QString& suggestion) {
    report.issues.push_back({code, hard, message, suggestion});
    report.hardFailure = report.hardFailure || hard;
}

double brightnessScore(double brightness, const PalmQualityOptions& options) {
    if (brightness >= options.idealBrightnessMinimum &&
        brightness <= options.idealBrightnessMaximum) return 1.0;
    if (brightness < options.idealBrightnessMinimum) {
        return clamp01((brightness - options.brightnessScoreMinimum) /
                       (options.idealBrightnessMinimum - options.brightnessScoreMinimum));
    }
    return clamp01((options.brightnessScoreMaximum - brightness) /
                   (options.brightnessScoreMaximum - options.idealBrightnessMaximum));
}

double normalizedCoverageScore(double coverage, const PalmQualityOptions& options) {
    if (coverage <= options.minimumPalmCoverage || coverage >= options.maximumPalmCoverage) return 0.0;
    if (coverage >= options.idealPalmCoverageMinimum &&
        coverage <= options.idealPalmCoverageMaximum) return 1.0;
    if (coverage < options.idealPalmCoverageMinimum) {
        return clamp01((coverage - options.minimumPalmCoverage) /
                       (options.idealPalmCoverageMinimum - options.minimumPalmCoverage));
    }
    return clamp01((options.maximumPalmCoverage - coverage) /
                   (options.maximumPalmCoverage - options.idealPalmCoverageMaximum));
}

bool finiteImage(const cv::Mat& image) {
    if (image.empty()) return false;
    if (image.depth() != CV_32F && image.depth() != CV_64F) return true;
    return cv::checkRange(image, true, nullptr, -std::numeric_limits<double>::max(),
                          std::numeric_limits<double>::max());
}

cv::Point2f principalAxis(const std::array<cv::Point2f, 4>& points,
                          const cv::Point2f& center) {
    double xx = 0.0, xy = 0.0, yy = 0.0;
    for (const auto& point : points) {
        const double x = point.x - center.x;
        const double y = point.y - center.y;
        xx += x * x; xy += x * y; yy += y * y;
    }
    const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
    cv::Point2f axis(static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)));
    if (axis.dot(points.back() - points.front()) < 0.0F) axis *= -1.0F;
    return axis;
}

double setting(QSettings& settings, const char* key, double fallback) {
    return settings.value(QString::fromLatin1(key), fallback).toDouble();
}

}  // namespace

QString qualityIssueCodeName(QualityIssueCode code) {
    switch (code) {
    case QualityIssueCode::EmptyInput: return QStringLiteral("empty_input");
    case QualityIssueCode::NonFiniteValue: return QStringLiteral("non_finite");
    case QualityIssueCode::NoHand: return QStringLiteral("no_hand");
    case QualityIssueCode::Blurred: return QStringLiteral("blurred");
    case QualityIssueCode::LowTexture: return QStringLiteral("low_texture");
    case QualityIssueCode::TooDark: return QStringLiteral("too_dark");
    case QualityIssueCode::Overexposed: return QStringLiteral("overexposed");
    case QualityIssueCode::PalmTooSmall: return QStringLiteral("palm_too_small");
    case QualityIssueCode::PalmTooLarge: return QStringLiteral("palm_too_large");
    case QualityIssueCode::IncompleteLandmarks: return QStringLiteral("incomplete_landmarks");
    case QualityIssueCode::RoiOutOfBounds: return QStringLiteral("roi_out_of_bounds");
    case QualityIssueCode::InvalidPose: return QStringLiteral("invalid_pose");
    case QualityIssueCode::ClosedOrOccludedPalm: return QStringLiteral("closed_or_occluded_palm");
    case QualityIssueCode::PalmSurfaceUnverified: return QStringLiteral("palm_surface_unverified");
    case QualityIssueCode::LowConfidence: return QStringLiteral("low_confidence");
    case QualityIssueCode::UnstableCapture: return QStringLiteral("unstable_capture");
    case QualityIssueCode::LowOverallScore: return QStringLiteral("low_overall_score");
    }
    return QStringLiteral("unknown");
}

QStringList PalmQualityReport::suggestions() const {
    QStringList result;
    for (const auto& issue : issues) {
        if (!issue.suggestion.isEmpty() && !result.contains(issue.suggestion)) result.push_back(issue.suggestion);
    }
    return result;
}

QString PalmQualityReport::diagnosticSummary() const {
    QStringList codes;
    for (const auto& issue : issues) codes << qualityIssueCodeName(issue.code);
    return QStringLiteral("%1 total=%2 accepted=%3 hard=%4 texture=%5 illumination=%6 coverage=%7 completeness=%8 pose=%9 confidence=%10 palm_surface=%11 line_density=%12 ridge_mean=%13 ridge_ratio=%14 finger_min=%15 finger_mean=%16 joint_min=%17 joint_mean=%18 issues=[%19]")
        .arg(diagnosticVersion).arg(overallScore, 0, 'f', 4).arg(acceptable ? 1 : 0)
        .arg(hardFailure ? 1 : 0).arg(textureScore, 0, 'f', 4)
        .arg(illuminationScore, 0, 'f', 4).arg(coverageScore, 0, 'f', 4)
        .arg(completenessScore, 0, 'f', 4).arg(poseScore, 0, 'f', 4)
        .arg(confidenceScore, 0, 'f', 4).arg(palmSurfaceScore, 0, 'f', 4)
        .arg(palmLineDensity, 0, 'f', 4).arg(palmRidgeMean, 0, 'f', 4)
        .arg(palmRidgePixelRatio, 0, 'f', 4).arg(minimumFingerExtension, 0, 'f', 4)
        .arg(meanFingerExtension, 0, 'f', 4).arg(minimumFingerJointCosine, 0, 'f', 4)
        .arg(meanFingerJointCosine, 0, 'f', 4).arg(codes.join(QLatin1Char(',')));
}

QJsonObject PalmQualityReport::toJson() const {
    QJsonArray issueArray;
    for (const auto& issue : issues) {
        issueArray.append(QJsonObject{{QStringLiteral("code"), qualityIssueCodeName(issue.code)},
                                      {QStringLiteral("hard"), issue.hardFailure},
                                      {QStringLiteral("message"), issue.message},
                                      {QStringLiteral("suggestion"), issue.suggestion}});
    }
    return QJsonObject{{QStringLiteral("diagnostic_version"), diagnosticVersion},
                       {QStringLiteral("sharpness"), sharpness},
                       {QStringLiteral("local_contrast"), localContrast},
                       {QStringLiteral("brightness"), brightness},
                       {QStringLiteral("dark_pixel_ratio"), darkPixelRatio},
                       {QStringLiteral("bright_pixel_ratio"), brightPixelRatio},
                       {QStringLiteral("palm_coverage"), palmCoverage},
                       {QStringLiteral("landmark_completeness"), landmarkCompleteness},
                       {QStringLiteral("mean_landmark_confidence"), meanLandmarkConfidence},
                       {QStringLiteral("minimum_finger_extension"), minimumFingerExtension},
                       {QStringLiteral("mean_finger_extension"), meanFingerExtension},
                       {QStringLiteral("minimum_finger_joint_cosine"), minimumFingerJointCosine},
                       {QStringLiteral("mean_finger_joint_cosine"), meanFingerJointCosine},
                       {QStringLiteral("palm_line_density"), palmLineDensity},
                       {QStringLiteral("palm_ridge_mean"), palmRidgeMean},
                       {QStringLiteral("palm_ridge_pixel_ratio"), palmRidgePixelRatio},
                       {QStringLiteral("palm_surface_score"), palmSurfaceScore},
                       {QStringLiteral("texture_score"), textureScore},
                       {QStringLiteral("illumination_score"), illuminationScore},
                       {QStringLiteral("coverage_score"), coverageScore},
                       {QStringLiteral("completeness_score"), completenessScore},
                       {QStringLiteral("pose_score"), poseScore},
                       {QStringLiteral("confidence_score"), confidenceScore},
                       {QStringLiteral("overall_score"), overallScore},
                       {QStringLiteral("geometry_evaluated"), geometryEvaluated},
                       {QStringLiteral("hard_failure"), hardFailure},
                       {QStringLiteral("accepted"), acceptable},
                       {QStringLiteral("issues"), issueArray}};
}

PalmQualityOptions PalmQualityEvaluator::loadOptions(const QString& iniPath,
                                                     QString* warningMessage) {
    PalmQualityOptions options;
    if (!QFileInfo::exists(iniPath)) {
        if (warningMessage) *warningMessage = QStringLiteral("质量配置不存在，使用 PQ1.1 工程默认值。");
        return options;
    }
    QSettings settings(iniPath, QSettings::IniFormat);
    options.minimumOverallScore = setting(settings, "quality/minimum_overall_score", options.minimumOverallScore);
    options.minimumSharpness = setting(settings, "quality/minimum_sharpness", options.minimumSharpness);
    options.minimumLocalContrast = setting(settings, "quality/minimum_local_contrast", options.minimumLocalContrast);
    options.minimumBrightness = setting(settings, "quality/minimum_brightness", options.minimumBrightness);
    options.maximumBrightness = setting(settings, "quality/maximum_brightness", options.maximumBrightness);
    options.idealBrightnessMinimum = setting(settings, "quality/ideal_brightness_minimum", options.idealBrightnessMinimum);
    options.idealBrightnessMaximum = setting(settings, "quality/ideal_brightness_maximum", options.idealBrightnessMaximum);
    options.brightnessScoreMinimum = setting(settings, "quality/brightness_score_minimum", options.brightnessScoreMinimum);
    options.brightnessScoreMaximum = setting(settings, "quality/brightness_score_maximum", options.brightnessScoreMaximum);
    options.darkPixelThreshold = settings.value(QStringLiteral("quality/dark_pixel_threshold"), options.darkPixelThreshold).toInt();
    options.brightPixelThreshold = settings.value(QStringLiteral("quality/bright_pixel_threshold"), options.brightPixelThreshold).toInt();
    options.maximumDarkPixelRatio = setting(settings, "quality/maximum_dark_pixel_ratio", options.maximumDarkPixelRatio);
    options.maximumBrightPixelRatio = setting(settings, "quality/maximum_bright_pixel_ratio", options.maximumBrightPixelRatio);
    options.clippingPenaltyRatio = setting(settings, "quality/clipping_penalty_ratio", options.clippingPenaltyRatio);
    options.minimumPalmCoverage = setting(settings, "quality/minimum_palm_coverage", options.minimumPalmCoverage);
    options.maximumPalmCoverage = setting(settings, "quality/maximum_palm_coverage", options.maximumPalmCoverage);
    options.idealPalmCoverageMinimum = setting(settings, "quality/ideal_palm_coverage_minimum", options.idealPalmCoverageMinimum);
    options.idealPalmCoverageMaximum = setting(settings, "quality/ideal_palm_coverage_maximum", options.idealPalmCoverageMaximum);
    options.minimumValidLandmarks = settings.value(QStringLiteral("quality/minimum_valid_landmarks"), options.minimumValidLandmarks).toInt();
    options.minimumLandmarkConfidence = setting(settings, "quality/minimum_landmark_confidence", options.minimumLandmarkConfidence);
    options.minimumDetectionConfidence = setting(settings, "quality/minimum_detection_confidence", options.minimumDetectionConfidence);
    options.minimumPresenceConfidence = setting(settings, "quality/minimum_presence_confidence", options.minimumPresenceConfidence);
    options.minimumHandednessConfidence = setting(settings, "quality/minimum_handedness_confidence", options.minimumHandednessConfidence);
    options.maximumMcpLineResidual = setting(settings, "quality/maximum_mcp_line_residual", options.maximumMcpLineResidual);
    options.maximumWristLateralOffset = setting(settings, "quality/maximum_wrist_lateral_offset", options.maximumWristLateralOffset);
    options.minimumPalmAspectRatio = setting(settings, "quality/minimum_palm_aspect_ratio", options.minimumPalmAspectRatio);
    options.maximumPalmAspectRatio = setting(settings, "quality/maximum_palm_aspect_ratio", options.maximumPalmAspectRatio);
    options.minimumFingerExtensionRatio = setting(settings, "quality/minimum_finger_extension_ratio", options.minimumFingerExtensionRatio);
    options.minimumMeanFingerExtensionRatio = setting(settings, "quality/minimum_mean_finger_extension_ratio", options.minimumMeanFingerExtensionRatio);
    options.minimumFingerJointCosine = setting(settings, "quality/minimum_finger_joint_cosine", options.minimumFingerJointCosine);
    options.minimumMeanFingerJointCosine = setting(settings, "quality/minimum_mean_finger_joint_cosine", options.minimumMeanFingerJointCosine);
    options.maximumTemporalJitter = setting(settings, "quality/maximum_temporal_jitter", options.maximumTemporalJitter);
    options.palmTextureInteriorMarginRatio = setting(settings, "quality/palm_texture_interior_margin_ratio", options.palmTextureInteriorMarginRatio);
    options.palmLineCannyLow = setting(settings, "quality/palm_line_canny_low", options.palmLineCannyLow);
    options.palmLineCannyHigh = setting(settings, "quality/palm_line_canny_high", options.palmLineCannyHigh);
    options.palmRidgeKernelSize = settings.value(QStringLiteral("quality/palm_ridge_kernel_size"), options.palmRidgeKernelSize).toInt();
    options.palmRidgeThreshold = setting(settings, "quality/palm_ridge_threshold", options.palmRidgeThreshold);
    options.minimumPalmLineDensity = setting(settings, "quality/minimum_palm_line_density", options.minimumPalmLineDensity);
    options.minimumPalmRidgeMean = setting(settings, "quality/minimum_palm_ridge_mean", options.minimumPalmRidgeMean);
    options.minimumPalmRidgePixelRatio = setting(settings, "quality/minimum_palm_ridge_pixel_ratio", options.minimumPalmRidgePixelRatio);
    options.minimumPalmEvidenceChecks = settings.value(QStringLiteral("quality/minimum_palm_evidence_checks"), options.minimumPalmEvidenceChecks).toInt();
    options.sharpnessScale = setting(settings, "quality/sharpness_scale", options.sharpnessScale);
    options.contrastScale = setting(settings, "quality/contrast_scale", options.contrastScale);
    options.sharpnessTextureWeight = setting(settings, "quality/sharpness_texture_weight", options.sharpnessTextureWeight);
    options.contrastTextureWeight = setting(settings, "quality/contrast_texture_weight", options.contrastTextureWeight);
    options.textureWeight = setting(settings, "quality/texture_weight", options.textureWeight);
    options.illuminationWeight = setting(settings, "quality/illumination_weight", options.illuminationWeight);
    options.coverageWeight = setting(settings, "quality/coverage_weight", options.coverageWeight);
    options.completenessWeight = setting(settings, "quality/completeness_weight", options.completenessWeight);
    options.poseWeight = setting(settings, "quality/pose_weight", options.poseWeight);
    options.confidenceWeight = setting(settings, "quality/confidence_weight", options.confidenceWeight);
    const double weightSum = options.textureWeight + options.illuminationWeight + options.coverageWeight +
                             options.completenessWeight + options.poseWeight + options.confidenceWeight;
    const double textureSubWeightSum = options.sharpnessTextureWeight + options.contrastTextureWeight;
    if (!std::isfinite(weightSum) || weightSum <= 0.0 ||
        !std::isfinite(textureSubWeightSum) || textureSubWeightSum <= 0.0 ||
        options.minimumOverallScore < 0.0 ||
        options.minimumOverallScore > 1.0 || options.minimumPalmCoverage < 0.0 ||
        options.maximumPalmCoverage <= options.minimumPalmCoverage ||
        options.idealPalmCoverageMinimum <= options.minimumPalmCoverage ||
        options.idealPalmCoverageMaximum >= options.maximumPalmCoverage ||
        options.idealPalmCoverageMinimum >= options.idealPalmCoverageMaximum ||
        options.brightnessScoreMinimum >= options.idealBrightnessMinimum ||
        options.idealBrightnessMinimum >= options.idealBrightnessMaximum ||
        options.idealBrightnessMaximum >= options.brightnessScoreMaximum ||
        options.darkPixelThreshold < 0 || options.darkPixelThreshold > 255 ||
        options.brightPixelThreshold < 0 || options.brightPixelThreshold > 255 ||
        options.darkPixelThreshold >= options.brightPixelThreshold ||
        options.clippingPenaltyRatio <= 0.0 || options.sharpnessScale <= 0.0 ||
        options.contrastScale <= 0.0 ||
        options.minimumValidLandmarks < 1 || options.minimumValidLandmarks > 21 ||
        options.minimumFingerExtensionRatio <= 0.0 || options.minimumFingerExtensionRatio > 1.0 ||
        options.minimumMeanFingerExtensionRatio <= 0.0 || options.minimumMeanFingerExtensionRatio > 1.0 ||
        options.minimumFingerJointCosine <= -1.0 || options.minimumFingerJointCosine > 1.0 ||
        options.minimumMeanFingerJointCosine <= -1.0 || options.minimumMeanFingerJointCosine > 1.0 ||
        options.palmTextureInteriorMarginRatio < 0.0 || options.palmTextureInteriorMarginRatio >= 0.45 ||
        options.palmLineCannyLow <= 0.0 || options.palmLineCannyHigh <= options.palmLineCannyLow ||
        options.palmRidgeKernelSize < 3 || options.palmRidgeKernelSize % 2 == 0 ||
        options.palmRidgeThreshold <= 0.0 || options.minimumPalmLineDensity <= 0.0 ||
        options.minimumPalmRidgeMean <= 0.0 || options.minimumPalmRidgePixelRatio <= 0.0 ||
        options.minimumPalmRidgePixelRatio > 1.0 || options.minimumPalmEvidenceChecks < 1 ||
        options.minimumPalmEvidenceChecks > 3) {
        if (warningMessage) *warningMessage = QStringLiteral("质量阈值或权重配置无效，使用 PQ1.1 工程默认值。");
        return {};
    }
    return options;
}

PalmQualityReport PalmQualityEvaluator::evaluateRoi(const cv::Mat& normalizedRoi,
                                                    const PalmQualityOptions& options) {
    PalmQualityContext context;
    context.normalizedRoi = normalizedRoi;
    context.requireGeometry = false;
    return evaluate(context, options);
}

PalmQualityReport PalmQualityEvaluator::evaluate(const PalmQualityContext& context,
                                                 const PalmQualityOptions& options) {
    PalmQualityReport report;
    const cv::Mat& roi = context.normalizedRoi;
    if (roi.empty()) {
        addIssue(report, QualityIssueCode::EmptyInput, true, QStringLiteral("掌心 ROI 为空。"),
                 QStringLiteral("请重新检测完整手掌并生成 ROI。"));
    } else if (!finiteImage(roi)) {
        addIssue(report, QualityIssueCode::NonFiniteValue, true, QStringLiteral("图像包含 NaN 或无穷值。"),
                 QStringLiteral("请重新采集图像。"));
    } else if (roi.depth() != CV_8U || (roi.channels() != 1 && roi.channels() != 3 && roi.channels() != 4)) {
        addIssue(report, QualityIssueCode::EmptyInput, true,
                 QStringLiteral("ROI 必须是 8 位灰度、BGR 或 BGRA 图像。"),
                 QStringLiteral("请重新生成标准 256×256 ROI。"));
    } else {
        cv::Mat gray;
        if (roi.channels() == 1) gray = roi;
        else cv::cvtColor(roi, gray, roi.channels() == 3 ? cv::COLOR_BGR2GRAY : cv::COLOR_BGRA2GRAY);
        if (gray.size() != cv::Size(256, 256)) {
            cv::resize(gray, gray, cv::Size(256, 256), 0.0, 0.0,
                       gray.total() > 256U * 256U ? cv::INTER_AREA : cv::INTER_CUBIC);
        }
        report.brightness = cv::mean(gray)[0];
        cv::Mat darkMask, brightMask;
        cv::compare(gray, options.darkPixelThreshold, darkMask, cv::CMP_LE);
        cv::compare(gray, options.brightPixelThreshold, brightMask, cv::CMP_GE);
        report.darkPixelRatio = static_cast<double>(cv::countNonZero(darkMask)) / gray.total();
        report.brightPixelRatio = static_cast<double>(cv::countNonZero(brightMask)) / gray.total();
        report.clippedPixelRatio = report.darkPixelRatio + report.brightPixelRatio;
        cv::Mat enhanced;
        cv::createCLAHE(2.0, cv::Size(8, 8))->apply(gray, enhanced);
        cv::Mat gx, gy;
        cv::Sobel(enhanced, gx, CV_32F, 1, 0, 3);
        cv::Sobel(enhanced, gy, CV_32F, 0, 1, 3);
        report.sharpness = std::sqrt(cv::mean(gx.mul(gx) + gy.mul(gy))[0]);
        cv::Mat enhancedFloat, localMean, localSquare;
        enhanced.convertTo(enhancedFloat, CV_32F);
        cv::blur(enhancedFloat, localMean, cv::Size(9, 9));
        cv::blur(enhancedFloat.mul(enhancedFloat), localSquare, cv::Size(9, 9));
        cv::Mat localVariance = localSquare - localMean.mul(localMean);
        cv::max(localVariance, 0.0, localVariance);
        cv::sqrt(localVariance, localVariance);
        report.localContrast = cv::mean(localVariance)[0];
        report.sharpnessScore = clamp01(1.0 - std::exp(-report.sharpness / options.sharpnessScale));
        report.contrastScore = clamp01(1.0 - std::exp(-report.localContrast / options.contrastScale));
        const double textureSubWeightSum = options.sharpnessTextureWeight +
                                           options.contrastTextureWeight;
        report.textureScore = (options.sharpnessTextureWeight * report.sharpnessScore +
                               options.contrastTextureWeight * report.contrastScore) /
                              textureSubWeightSum;
        report.illuminationScore = brightnessScore(report.brightness, options) *
                                   clamp01(1.0 - report.clippedPixelRatio /
                                                   options.clippingPenaltyRatio);

        const int margin = std::clamp(
            static_cast<int>(std::lround(std::min(gray.cols, gray.rows) *
                                         options.palmTextureInteriorMarginRatio)),
            0,
            std::min(gray.cols, gray.rows) / 3);
        const cv::Rect interiorRect(
            margin, margin, gray.cols - margin * 2, gray.rows - margin * 2);
        const cv::Mat interior = enhanced(interiorRect);
        cv::Mat palmEdges;
        cv::Canny(interior,
                  palmEdges,
                  options.palmLineCannyLow,
                  options.palmLineCannyHigh);
        report.palmLineDensity =
            static_cast<double>(cv::countNonZero(palmEdges)) /
            static_cast<double>(interior.total());

        cv::Mat blackHat;
        const cv::Mat ridgeKernel = cv::getStructuringElement(
            cv::MORPH_ELLIPSE,
            cv::Size(options.palmRidgeKernelSize, options.palmRidgeKernelSize));
        cv::morphologyEx(interior, blackHat, cv::MORPH_BLACKHAT, ridgeKernel);
        report.palmRidgeMean = cv::mean(blackHat)[0];
        cv::Mat ridgeMask;
        cv::compare(blackHat, options.palmRidgeThreshold, ridgeMask, cv::CMP_GT);
        report.palmRidgePixelRatio =
            static_cast<double>(cv::countNonZero(ridgeMask)) /
            static_cast<double>(interior.total());

        const int palmEvidenceChecks =
            (report.palmLineDensity >= options.minimumPalmLineDensity ? 1 : 0) +
            (report.palmRidgeMean >= options.minimumPalmRidgeMean ? 1 : 0) +
            (report.palmRidgePixelRatio >= options.minimumPalmRidgePixelRatio ? 1 : 0);
        report.palmSurfaceScore = clamp01(
            (clamp01(report.palmLineDensity / options.minimumPalmLineDensity) +
             clamp01(report.palmRidgeMean / options.minimumPalmRidgeMean) +
             clamp01(report.palmRidgePixelRatio /
                     options.minimumPalmRidgePixelRatio)) /
            3.0);
        if (palmEvidenceChecks < options.minimumPalmEvidenceChecks) {
            addIssue(
                report,
                QualityIssueCode::PalmSurfaceUnverified,
                true,
                QStringLiteral("掌心内部的掌纹线状证据不足，可能是手背、失焦或掌心被遮挡。"),
                QStringLiteral("请让掌面正对镜头、自然张开，并确保掌纹清晰可见。"));
        }
        if (report.brightness < options.minimumBrightness || report.darkPixelRatio > options.maximumDarkPixelRatio) {
            addIssue(report, QualityIssueCode::TooDark, true, QStringLiteral("掌心过暗或暗部截断过多。"),
                     QStringLiteral("改善光线：增加均匀正面光，避免背光。"));
        }
        if (report.brightness > options.maximumBrightness || report.brightPixelRatio > options.maximumBrightPixelRatio) {
            addIssue(report, QualityIssueCode::Overexposed, true, QStringLiteral("掌心过亮或高光过曝。"),
                     QStringLiteral("改善光线：降低曝光并避开强光直射。"));
        }
        if (report.sharpness < options.minimumSharpness) {
            addIssue(report, QualityIssueCode::Blurred, true, QStringLiteral("掌纹边缘响应不足。"),
                     QStringLiteral("稳定手掌并等待相机对焦。"));
        }
        if (report.localContrast < options.minimumLocalContrast) {
            addIssue(report, QualityIssueCode::LowTexture, true, QStringLiteral("掌纹局部对比度不足。"),
                     QStringLiteral("使用柔和侧前方光线增强纹理。"));
        }
    }

    report.coverageScore = report.completenessScore = report.poseScore = report.confidenceScore = 1.0;
    if (context.requireGeometry) {
        report.geometryEvaluated = true;
        if (context.sourceImage.empty() || !finiteImage(context.sourceImage)) {
            addIssue(report, context.sourceImage.empty() ? QualityIssueCode::EmptyInput : QualityIssueCode::NonFiniteValue,
                     true, QStringLiteral("原始采集图像为空或包含非有限值。"),
                     QStringLiteral("请重新采集图像。"));
        }
        if (!context.landmarks.has_value()) {
            addIssue(report, QualityIssueCode::NoHand, true,
                     context.upstreamFailure.isEmpty() ? QStringLiteral("未检测到可信手掌。") : context.upstreamFailure,
                     QStringLiteral("将完整手掌放入画面并正对镜头。"));
            report.coverageScore = report.completenessScore = report.poseScore = report.confidenceScore = 0.0;
        } else if (!context.sourceImage.empty()) {
            const auto& hand = *context.landmarks;
            int validPoints = 0;
            double confidenceSum = 0.0;
            float minX = static_cast<float>(context.sourceImage.cols), minY = static_cast<float>(context.sourceImage.rows);
            float maxX = 0.0F, maxY = 0.0F;
            for (std::size_t i = 0; i < hand.points.size(); ++i) {
                const auto& point = hand.points[i];
                const double confidence = hand.confidence[i];
                if (finitePoint(point) && std::isfinite(confidence) && confidence >= options.minimumLandmarkConfidence &&
                    point.x >= 0.0F && point.y >= 0.0F && point.x <= context.sourceImage.cols - 1 &&
                    point.y <= context.sourceImage.rows - 1) {
                    ++validPoints; confidenceSum += confidence;
                    minX = std::min(minX, point.x); minY = std::min(minY, point.y);
                    maxX = std::max(maxX, point.x); maxY = std::max(maxY, point.y);
                }
            }
            report.landmarkCompleteness = static_cast<double>(validPoints) / 21.0;
            report.completenessScore = report.landmarkCompleteness;
            report.meanLandmarkConfidence = validPoints > 0 ? confidenceSum / validPoints : 0.0;
            const double confidenceFloor = std::min({static_cast<double>(hand.detectionConfidence),
                                                     static_cast<double>(hand.presenceConfidence),
                                                     static_cast<double>(hand.handednessConfidence),
                                                     report.meanLandmarkConfidence});
            report.confidenceScore = clamp01((confidenceFloor - 0.35) / 0.55);
            if (validPoints < options.minimumValidLandmarks) {
                addIssue(report, QualityIssueCode::IncompleteLandmarks, true,
                         QStringLiteral("有效关键点只有 %1/21。").arg(validPoints),
                         QStringLiteral("让完整手掌和全部手指进入画面。"));
            }
            if (hand.side == landmark::HandSide::Unknown || !std::isfinite(hand.detectionConfidence) ||
                !std::isfinite(hand.presenceConfidence) || !std::isfinite(hand.handednessConfidence) ||
                hand.detectionConfidence < options.minimumDetectionConfidence ||
                hand.presenceConfidence < options.minimumPresenceConfidence ||
                hand.handednessConfidence < options.minimumHandednessConfidence) {
                addIssue(report, QualityIssueCode::LowConfidence, true,
                         QStringLiteral("整手、presence 或手别置信度不足。"),
                         QStringLiteral("保持手掌清晰、正对并减少背景干扰。"));
            }
            if (validPoints > 0) {
                report.palmCoverage = static_cast<double>(std::max(0.0F, maxX - minX) * std::max(0.0F, maxY - minY)) /
                                      static_cast<double>(context.sourceImage.total());
                report.coverageScore = normalizedCoverageScore(report.palmCoverage, options);
                if (report.palmCoverage < options.minimumPalmCoverage) {
                    addIssue(report, QualityIssueCode::PalmTooSmall, true,
                             QStringLiteral("手掌在画面中太小（覆盖 %1%）。").arg(report.palmCoverage * 100.0, 0, 'f', 1),
                             QStringLiteral("请靠近摄像头。"));
                } else if (report.palmCoverage > options.maximumPalmCoverage) {
                    addIssue(report, QualityIssueCode::PalmTooLarge, true,
                             QStringLiteral("手掌过近或被裁切（覆盖 %1%）。").arg(report.palmCoverage * 100.0, 0, 'f', 1),
                             QStringLiteral("请远离摄像头并保留手腕边界。"));
                }
            }

            constexpr std::array<int, 4> mcpIndices = {5, 9, 13, 17};
            bool structuralFinite = finitePoint(hand.points[0]);
            std::array<cv::Point2f, 4> mcps{};
            cv::Point2f center;
            for (std::size_t i = 0; i < mcpIndices.size(); ++i) {
                mcps[i] = hand.points[static_cast<std::size_t>(mcpIndices[i])];
                structuralFinite = structuralFinite && finitePoint(mcps[i]);
                center += mcps[i];
            }
            center *= 0.25F;
            if (!structuralFinite) {
                addIssue(report, QualityIssueCode::NonFiniteValue, true,
                         QStringLiteral("结构关键点包含 NaN 或无穷值。"), QStringLiteral("请重新采集图像。"));
                report.poseScore = 0.0;
            } else {
                cv::Point2f across = principalAxis(mcps, center);
                float minProjection = std::numeric_limits<float>::max();
                float maxProjection = std::numeric_limits<float>::lowest();
                for (const auto& point : mcps) {
                    const float projection = (point - center).dot(across);
                    minProjection = std::min(minProjection, projection); maxProjection = std::max(maxProjection, projection);
                }
                const double width = maxProjection - minProjection;
                const cv::Point2f normal(-across.y, across.x);
                double lineResidual = 0.0;
                for (const auto& point : mcps) lineResidual = std::max(lineResidual, std::abs(static_cast<double>((point - center).dot(normal))));
                cv::Point2f wristVector = hand.points[0] - center;
                const double lateral = width > 0.0 ? std::abs(wristVector.dot(across)) / width : 1e9;
                wristVector -= across * wristVector.dot(across);
                const double aspect = width > 0.0 ? vectorLength(wristVector) / width : 0.0;
                const double normalizedResidual = width > 0.0 ? lineResidual / width : 1e9;
                const double posePressure = std::max({normalizedResidual / options.maximumMcpLineResidual,
                                                      lateral / options.maximumWristLateralOffset,
                                                      aspect < options.minimumPalmAspectRatio
                                                          ? (options.minimumPalmAspectRatio - aspect) / options.minimumPalmAspectRatio
                                                          : (aspect > options.maximumPalmAspectRatio
                                                                 ? (aspect - options.maximumPalmAspectRatio) / options.maximumPalmAspectRatio
                                                                 : 0.0)});
                report.poseDeviation = posePressure;
                report.poseScore = clamp01(1.0 - posePressure * 0.65);
                if (!std::isfinite(width) || width < 8.0 || normalizedResidual > options.maximumMcpLineResidual ||
                    lateral > options.maximumWristLateralOffset || aspect < options.minimumPalmAspectRatio ||
                    aspect > options.maximumPalmAspectRatio) {
                    addIssue(report, QualityIssueCode::InvalidPose, true,
                             QStringLiteral("掌指排列、腕部偏移或掌心比例显示姿态异常。"),
                             QStringLiteral("保持手掌正对镜头并自然张开。"));
                }

                constexpr std::array<std::array<int, 4>, 4> fingerIndices = {{
                    {{5, 6, 7, 8}},
                    {{9, 10, 11, 12}},
                    {{13, 14, 15, 16}},
                    {{17, 18, 19, 20}}
                }};
                bool fingerGeometryValid = true;
                report.minimumFingerExtension = 1.0;
                report.meanFingerExtension = 0.0;
                report.minimumFingerJointCosine = 1.0;
                report.meanFingerJointCosine = 0.0;
                int jointCount = 0;
                for (const auto& finger : fingerIndices) {
                    double chainLength = 0.0;
                    for (int segment = 0; segment < 3; ++segment) {
                        const cv::Point2f& from =
                            hand.points[static_cast<std::size_t>(finger[segment])];
                        const cv::Point2f& to =
                            hand.points[static_cast<std::size_t>(finger[segment + 1])];
                        fingerGeometryValid = fingerGeometryValid && finitePoint(from) && finitePoint(to);
                        chainLength += vectorLength(to - from);
                    }
                    if (!std::isfinite(chainLength) || chainLength <= 1.0e-6) {
                        fingerGeometryValid = false;
                        continue;
                    }
                    const double extension =
                        vectorLength(hand.points[static_cast<std::size_t>(finger[3])] -
                                     hand.points[static_cast<std::size_t>(finger[0])]) /
                        chainLength;
                    report.minimumFingerExtension =
                        std::min(report.minimumFingerExtension, extension);
                    report.meanFingerExtension += extension;

                    for (int joint = 0; joint < 2; ++joint) {
                        const cv::Point2f first =
                            hand.points[static_cast<std::size_t>(finger[joint + 1])] -
                            hand.points[static_cast<std::size_t>(finger[joint])];
                        const cv::Point2f second =
                            hand.points[static_cast<std::size_t>(finger[joint + 2])] -
                            hand.points[static_cast<std::size_t>(finger[joint + 1])];
                        const double cosine = directionCosine(first, second);
                        report.minimumFingerJointCosine =
                            std::min(report.minimumFingerJointCosine, cosine);
                        report.meanFingerJointCosine += cosine;
                        ++jointCount;
                    }
                }
                report.meanFingerExtension /= static_cast<double>(fingerIndices.size());
                if (jointCount > 0) {
                    report.meanFingerJointCosine /= static_cast<double>(jointCount);
                }

                const double openHandScore = fingerGeometryValid
                    ? std::min({
                          clamp01(report.minimumFingerExtension /
                                  options.minimumFingerExtensionRatio),
                          clamp01(report.meanFingerExtension /
                                  options.minimumMeanFingerExtensionRatio),
                          clamp01((report.minimumFingerJointCosine + 1.0) /
                                  (options.minimumFingerJointCosine + 1.0)),
                          clamp01((report.meanFingerJointCosine + 1.0) /
                                  (options.minimumMeanFingerJointCosine + 1.0))})
                    : 0.0;
                report.poseScore = std::min(report.poseScore, openHandScore);
                if (!fingerGeometryValid ||
                    report.minimumFingerExtension < options.minimumFingerExtensionRatio ||
                    report.meanFingerExtension < options.minimumMeanFingerExtensionRatio ||
                    report.minimumFingerJointCosine < options.minimumFingerJointCosine ||
                    report.meanFingerJointCosine < options.minimumMeanFingerJointCosine) {
                    addIssue(
                        report,
                        QualityIssueCode::ClosedOrOccludedPalm,
                        true,
                        QStringLiteral("手指弯曲或相互遮挡，掌心没有自然完整展开。"),
                        QStringLiteral("请将四指自然伸直并分开，拇指外展，让完整掌心可见。"));
                }
            }
        }
        if (!context.roiGeometryAvailable) {
            addIssue(report, QualityIssueCode::RoiOutOfBounds, true,
                     context.upstreamFailure.isEmpty() ? QStringLiteral("ROI 几何不可用。") : context.upstreamFailure,
                     QStringLiteral("让完整手掌和腕部进入画面。"));
            report.completenessScore = 0.0;
        } else if (!context.sourceImage.empty()) {
            for (const auto& corner : context.roiCorners) {
                if (!finitePoint(corner)) {
                    addIssue(report, QualityIssueCode::NonFiniteValue, true,
                             QStringLiteral("ROI 四角包含非有限值。"), QStringLiteral("请重新检测手掌。"));
                    break;
                }
                if (corner.x < 0.0F || corner.y < 0.0F || corner.x > context.sourceImage.cols - 1 ||
                    corner.y > context.sourceImage.rows - 1) {
                    addIssue(report, QualityIssueCode::RoiOutOfBounds, true,
                             QStringLiteral("ROI 四角越出图像边界。"),
                             QStringLiteral("请远离摄像头并让完整手掌进入画面。"));
                    break;
                }
            }
        }
        if (context.temporalJitter >= 0.0 && (!std::isfinite(context.temporalJitter) ||
            context.temporalJitter > options.maximumTemporalJitter)) {
            addIssue(report, QualityIssueCode::UnstableCapture, true, QStringLiteral("时序关键点抖动过大。"),
                     QStringLiteral("稳定手掌约一秒后重新采集。"));
        }
    }

    const double weightSum = options.textureWeight + options.illuminationWeight + options.coverageWeight +
                             options.completenessWeight + options.poseWeight + options.confidenceWeight;
    report.overallScore = weightSum > 0.0
        ? clamp01((options.textureWeight * report.textureScore + options.illuminationWeight * report.illuminationScore +
                   options.coverageWeight * report.coverageScore + options.completenessWeight * report.completenessScore +
                   options.poseWeight * report.poseScore + options.confidenceWeight * report.confidenceScore) / weightSum)
        : 0.0;
    if (!report.hardFailure && report.overallScore < options.minimumOverallScore) {
        addIssue(report, QualityIssueCode::LowOverallScore, false,
                 QStringLiteral("综合质量分低于工程门槛。"),
                 QStringLiteral("按提示改善距离、光线、姿态和稳定性。"));
    }
    report.acceptable = !report.hardFailure && report.overallScore >= options.minimumOverallScore;
    QStringList reasons;
    for (const auto& issue : report.issues) reasons << issue.message;
    report.failureReason = reasons.join(QStringLiteral(" "));
    qCInfo(palmQualityLog).noquote() << report.diagnosticSummary();
    return report;
}

}  // namespace palmprint::quality
