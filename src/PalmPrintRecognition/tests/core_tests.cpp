#include "palmprint/core/app_paths.h"
#include "palmprint/core/image_loader.h"
#include "palmprint/capture/frame_quality.h"
#include "palmprint/feature/deep_embedding.h"
#include "palmprint/landmark/opencv_dnn_hand_landmark_backend.h"
#include "palmprint/landmark/temporal_landmark_filter.h"
#include "palmprint/matching/feature_matcher.h"
#include "palmprint/preprocess/palm_preprocessor.h"
#include "palmprint/quality/registration_quality.h"
#include "palmprint/roi/palm_roi_extractor.h"
#include "palmprint/service/roi_feature_pipeline.h"
#include "palmprint/storage/database_manager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/geometry/2d.hpp>

#include <iostream>
#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <vector>

namespace {

class ScriptedDeepBackend final : public palmprint::feature::IDeepEmbeddingBackend {
public:
    enum class Behavior { Good, WrongShape, Nan, Inf };

    explicit ScriptedDeepBackend(Behavior behavior, int dimension = 8)
        : behavior_(behavior), dimension_(dimension) {}

    bool initialize(const QString&, QString*) override {
        initialized_ = true;
        return true;
    }

    palmprint::feature::DeepBackendOutput infer(
        const std::vector<float>& input,
        const std::vector<std::int64_t>& shape) override {
        palmprint::feature::DeepBackendOutput output;
        if (!initialized_ || shape.size() != 4 || shape[0] != 1 || shape[1] != 1 ||
            input.empty()) {
            output.errorMessage = QStringLiteral("scripted backend input shape rejected");
            return output;
        }
        const int produced = behavior_ == Behavior::WrongShape ? dimension_ - 1 : dimension_;
        output.shape = {1, produced};
        output.values.resize(static_cast<std::size_t>(produced));
        const std::size_t segment = std::max<std::size_t>(1, input.size() / output.values.size());
        for (std::size_t index = 0; index < output.values.size(); ++index) {
            const std::size_t begin = index * segment;
            const std::size_t end = std::min(input.size(), begin + segment);
            double sum = 0.0;
            for (std::size_t item = begin; item < end; ++item) {
                sum += input[item] * (1.0 + static_cast<double>((item + index) % 7) * 0.03);
            }
            output.values[index] = static_cast<float>(sum / std::max<std::size_t>(1, end - begin) +
                                                      0.01 * static_cast<double>(index + 1));
        }
        if (behavior_ == Behavior::Nan) {
            output.values.front() = std::numeric_limits<float>::quiet_NaN();
        } else if (behavior_ == Behavior::Inf) {
            output.values.front() = std::numeric_limits<float>::infinity();
        }
        return output;
    }

    QString backendName() const override { return QStringLiteral("scripted-test-backend"); }

private:
    Behavior behavior_;
    int dimension_;
    bool initialized_ = false;
};

bool require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        return false;
    }
    return true;
}

palmprint::landmark::HandLandmarks makeFixedLandmarks() {
    palmprint::landmark::HandLandmarks hand;
    hand.side = palmprint::landmark::HandSide::Right;
    hand.detectionConfidence = 0.95F;
    hand.presenceConfidence = 0.95F;
    hand.handednessConfidence = 0.9F;
    hand.confidence.fill(0.95F);

    hand.points = {
        cv::Point2f(320.0F, 445.0F),
        cv::Point2f(245.0F, 390.0F), cv::Point2f(220.0F, 350.0F),
        cv::Point2f(205.0F, 310.0F), cv::Point2f(195.0F, 270.0F),
        cv::Point2f(250.0F, 260.0F), cv::Point2f(238.0F, 205.0F),
        cv::Point2f(232.0F, 155.0F), cv::Point2f(230.0F, 110.0F),
        cv::Point2f(295.0F, 245.0F), cv::Point2f(292.0F, 180.0F),
        cv::Point2f(292.0F, 125.0F), cv::Point2f(292.0F, 75.0F),
        cv::Point2f(345.0F, 247.0F), cv::Point2f(350.0F, 185.0F),
        cv::Point2f(354.0F, 135.0F), cv::Point2f(358.0F, 92.0F),
        cv::Point2f(392.0F, 270.0F), cv::Point2f(410.0F, 220.0F),
        cv::Point2f(420.0F, 180.0F), cv::Point2f(428.0F, 145.0F)
    };
    return hand;
}

cv::Point2f transformPoint(const cv::Mat& affine, const cv::Point2f& point) {
    const double x = affine.at<double>(0, 0) * point.x +
                     affine.at<double>(0, 1) * point.y +
                     affine.at<double>(0, 2);
    const double y = affine.at<double>(1, 0) * point.x +
                     affine.at<double>(1, 1) * point.y +
                     affine.at<double>(1, 2);
    return cv::Point2f(static_cast<float>(x), static_cast<float>(y));
}

}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    QTemporaryDir temporaryDirectory(
        QDir::current().filePath(QStringLiteral("palmprint-tests-XXXXXX")));
    if (!require(temporaryDirectory.isValid(), "QTemporaryDir must be available")) {
        return 1;
    }

    std::cout << "Test workspace: "
              << temporaryDirectory.path().toLocal8Bit().constData() << '\n';

    bool passed = true;
    const QString databasePath =
        QDir(temporaryDirectory.path()).filePath(QStringLiteral("nested/palmprint.db"));

    {
        palmprint::storage::DatabaseManager manager;
        QString error;
        const bool initialized = manager.initialize(databasePath, &error);
        if (!initialized) {
            std::cerr << "Database error: " << error.toLocal8Bit().constData() << '\n';
        }
        passed &= require(initialized, "database initialization");
        passed &= require(manager.isOpen(), "database must be open after initialization");
        passed &= require(QFile::exists(databasePath), "database file must exist");

        const QString verificationConnection = QStringLiteral("schema_verification");
        {
            QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                               verificationConnection);
            database.setDatabaseName(databasePath);
            passed &= require(database.open(), "verification database connection must open");
            QSqlQuery query(database);
            passed &= require(query.exec(QStringLiteral(
                                  "SELECT name FROM sqlite_master WHERE type='table'")),
                              "sqlite_master query must execute");

            std::set<QString> tables;
            while (query.next()) {
                tables.insert(query.value(0).toString());
            }
            passed &= require(tables.count(QStringLiteral("users")) == 1,
                              "users table must exist");
            passed &= require(tables.count(QStringLiteral("palm_templates")) == 1,
                              "palm_templates table must exist");
            passed &= require(tables.count(QStringLiteral("recognition_logs")) == 1,
                              "recognition_logs table must exist");
        }
        QSqlDatabase::removeDatabase(verificationConnection);
    }

    const cv::Mat source(12, 16, CV_8UC3, cv::Scalar(10, 120, 240));
    std::vector<unsigned char> encoded;
    passed &= require(cv::imencode(".png", source, encoded),
                      "OpenCV PNG encoding must succeed");
    const QString imagePath =
        QDir(temporaryDirectory.path()).filePath(QStringLiteral("测试图像.png"));
    QFile imageFile(imagePath);
    const bool imageOpened = imageFile.open(QIODevice::WriteOnly);
    if (!imageOpened) {
        std::cerr << "Image file error: "
                  << imageFile.errorString().toLocal8Bit().constData() << '\n';
    }
    passed &= require(imageOpened, "test image with Unicode path must open");
    if (imageFile.isOpen()) {
        imageFile.write(reinterpret_cast<const char*>(encoded.data()),
                        static_cast<qint64>(encoded.size()));
        imageFile.close();
    }

    const palmprint::core::ImageLoadResult loadResult =
        palmprint::core::ImageLoader::load(imagePath);
    passed &= require(loadResult.ok(), "ImageLoader must decode a Unicode-path PNG");
    passed &= require(loadResult.image.size() == QSize(16, 12),
                      "decoded image dimensions must match");

    cv::Mat checkerboard(128, 128, CV_8UC3);
    for (int row = 0; row < checkerboard.rows; ++row) {
        for (int column = 0; column < checkerboard.cols; ++column) {
            const unsigned char value =
                ((row / 8 + column / 8) % 2 == 0) ? 35 : 220;
            checkerboard.at<cv::Vec3b>(row, column) = cv::Vec3b(value, value, value);
        }
    }
    cv::Mat blurred;
    cv::GaussianBlur(checkerboard, blurred, cv::Size(21, 21), 7.0);
    const auto clearMetrics =
        palmprint::capture::FrameQualityEvaluator::evaluate(checkerboard);
    const auto blurredMetrics =
        palmprint::capture::FrameQualityEvaluator::evaluate(blurred);
    passed &= require(clearMetrics.sharpness > blurredMetrics.sharpness,
                      "clear synthetic frame must be sharper than blurred frame");
    passed &= require(clearMetrics.overallScore > blurredMetrics.overallScore,
                      "clear synthetic frame must receive a better overall score");
    passed &= require(clearMetrics.acceptable,
                      "well-lit checkerboard must pass basic frame quality");

    palmprint::capture::BestFrameSelector selector;
    selector.consider(blurred);
    const bool clearBecameBest = selector.consider(checkerboard);
    selector.consider(cv::Mat(128, 128, CV_8UC3, cv::Scalar(0, 0, 0)));
    passed &= require(clearBecameBest, "clear frame must become the best candidate");
    passed &= require(selector.hasBestFrame(), "best frame selector must keep a frame");
    passed &= require(selector.candidateCount() == 3,
                      "best frame selector must count every candidate");
    passed &= require(selector.bestMetrics().overallScore == clearMetrics.overallScore,
                      "best frame metrics must match the clear frame");

    const palmprint::core::ImageLoadResult cameraConversion =
        palmprint::core::ImageLoader::fromCvMat(checkerboard);
    passed &= require(cameraConversion.ok(), "camera BGR frame must convert to QImage");
    passed &= require(cameraConversion.image.size() == QSize(128, 128),
                      "camera frame conversion dimensions must match");

    cv::Mat palmPattern(640, 640, CV_8UC3, cv::Scalar(28, 28, 28));
    cv::rectangle(palmPattern,
                  cv::Rect(245, 275, 150, 145),
                  cv::Scalar(50, 130, 230),
                  cv::FILLED);
    cv::circle(palmPattern,
               cv::Point(275, 315),
               22,
               cv::Scalar(230, 210, 40),
               cv::FILLED);
    cv::line(palmPattern,
             cv::Point(255, 390),
             cv::Point(375, 295),
             cv::Scalar(30, 240, 90),
             9,
             cv::LINE_AA);
    auto fixedHand = makeFixedLandmarks();

    palmprint::landmark::TemporalLandmarkOptions temporalOptions;
    temporalOptions.windowSize = 5;
    temporalOptions.minimumStableFrames = 3;
    temporalOptions.maximumOutlierMotion = 0.30F;
    temporalOptions.maximumNormalizedJitter = 0.08F;
    palmprint::landmark::TemporalLandmarkFilter temporalFilter(temporalOptions);
    palmprint::landmark::TemporalLandmarkResult temporalResult;
    for (int frame = 0; frame < 3; ++frame) {
        auto jittered = fixedHand;
        const float offset = frame == 0 ? -2.0F : (frame == 1 ? 1.5F : 0.5F);
        for (cv::Point2f& point : jittered.points) {
            point += cv::Point2f(offset, -offset * 0.5F);
        }
        temporalResult = temporalFilter.update(jittered);
    }
    passed &= require(temporalResult.stable &&
                          temporalResult.acceptedFrameCount == 3 &&
                          temporalResult.normalizedJitter < 0.08F,
                      "small landmark jitter must become a stable temporal result");
    auto jumpingHand = fixedHand;
    for (cv::Point2f& point : jumpingHand.points) {
        point += cv::Point2f(180.0F, -120.0F);
    }
    const auto jumpResult = temporalFilter.update(jumpingHand);
    passed &= require(!jumpResult.sampleAccepted && jumpResult.stable &&
                          jumpResult.acceptedFrameCount == 3,
                      "a gross landmark jump must be suppressed without destroying stability");
    passed &= require(
        palmprint::landmark::normalizedStructuralDistance(temporalResult.hand, fixedHand) <
            0.03F,
        "temporal coordinate median must stay close to the stationary palm");
    palmprint::landmark::TemporalLandmarkFilter invalidTemporalFilter(temporalOptions);
    auto invalidTemporalHand = fixedHand;
    invalidTemporalHand.points[9].x = std::numeric_limits<float>::quiet_NaN();
    passed &= require(!invalidTemporalFilter.update(invalidTemporalHand).sampleAccepted,
                      "non-finite temporal landmarks must fail explicitly");

    palmprint::landmark::TemporalLandmarkFilter movingFilter(temporalOptions);
    for (float offset : {-20.0F, 0.0F, 20.0F}) {
        auto moving = fixedHand;
        for (cv::Point2f& point : moving.points) point.x += offset;
        temporalResult = movingFilter.update(moving);
    }
    passed &= require(!temporalResult.stable && temporalResult.normalizedJitter > 0.08F,
                      "a moving palm sequence must not be reported as stable");

    const auto fixedRoi =
        palmprint::roi::PalmRoiExtractor::extract(palmPattern, fixedHand);
    passed &= require(fixedRoi.ok(), "fixed landmarks must produce a valid ROI");
    passed &= require(fixedRoi.image.size() == cv::Size(256, 256),
                      "normalized palm ROI must be 256x256");
    passed &= require(std::abs(cv::determinant(cv::Mat(fixedRoi.sourceToRoi))) > 1.0e-8,
                      "ROI perspective transform must be non-degenerate");

    QString qualityConfigWarning;
    const auto qualityOptions = palmprint::quality::PalmQualityEvaluator::loadOptions(
        palmprint::core::AppPaths::defaultConfigPath(), &qualityConfigWarning);
    const bool qualityConfigLoaded =
        qualityConfigWarning.isEmpty() &&
        std::abs(qualityOptions.minimumOverallScore - 0.35) < 1.0e-12 &&
        std::abs(qualityOptions.textureWeight - 0.28) < 1.0e-12 &&
        std::abs(qualityOptions.confidenceWeight - 0.12) < 1.0e-12 &&
        qualityOptions.minimumValidLandmarks == 18 &&
        std::abs(qualityOptions.minimumFingerExtensionRatio - 0.80) < 1.0e-12 &&
        std::abs(qualityOptions.minimumMeanFingerExtensionRatio - 0.88) < 1.0e-12 &&
        std::abs(qualityOptions.minimumPalmLineDensity - 0.018) < 1.0e-12 &&
        std::abs(qualityOptions.minimumPalmRidgeMean - 4.5) < 1.0e-12 &&
        qualityOptions.minimumPalmEvidenceChecks == 2;
    if (!qualityConfigLoaded) {
        std::cerr << "PQ1.1 config warning: "
                  << qualityConfigWarning.toLocal8Bit().constData()
                  << "; config="
                  << palmprint::core::AppPaths::defaultConfigPath().toLocal8Bit().constData()
                  << '\n';
    }
    passed &= require(qualityConfigLoaded,
                      "PQ1.1 thresholds and weights must load from default.ini");
    palmprint::quality::PalmQualityContext qualityContext;
    qualityContext.sourceImage = palmPattern;
    qualityContext.normalizedRoi = fixedRoi.image.clone();
    // Add source-independent, palm-like dark creases to the synthetic ROI. The
    // PQ1.1 surface gate deliberately rejects the former flat colour fixture.
    for (int offset : {-22, 0, 22}) {
        cv::ellipse(qualityContext.normalizedRoi,
                    cv::Point(128, 132 + offset),
                    cv::Size(78, 30),
                    -8.0,
                    205.0,
                    338.0,
                    cv::Scalar(35, 45, 55),
                    3,
                    cv::LINE_AA);
    }
    qualityContext.landmarks = fixedHand;
    qualityContext.roiCorners = fixedRoi.sourceCorners;
    qualityContext.roiGeometryAvailable = true;
    const auto clearQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        qualityContext, qualityOptions);
    const auto hasIssue = [](const auto& report, palmprint::quality::QualityIssueCode code) {
        return std::any_of(report.issues.begin(), report.issues.end(),
                           [code](const auto& issue) { return issue.code == code; });
    };
    passed &= require(clearQuality.acceptable && !clearQuality.hardFailure &&
                          clearQuality.geometryEvaluated,
                      "clear frontal palm must pass the full PQ1 quality gate");

    auto blurredContext = qualityContext;
    cv::Mat qualityBlurredRoi;
    cv::GaussianBlur(fixedRoi.image, qualityBlurredRoi,
                     cv::Size(151, 151), 45.0);
    blurredContext.normalizedRoi = qualityBlurredRoi;
    const auto blurredQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        blurredContext, qualityOptions);
    passed &= require(!blurredQuality.acceptable &&
                          (hasIssue(blurredQuality, palmprint::quality::QualityIssueCode::Blurred) ||
                           hasIssue(blurredQuality, palmprint::quality::QualityIssueCode::LowTexture)),
                      "strong blur must be rejected with a texture-specific reason");

    auto darkContext = qualityContext;
    darkContext.normalizedRoi = cv::Mat(256, 256, CV_8UC3, cv::Scalar::all(5));
    const auto darkQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        darkContext, qualityOptions);
    passed &= require(!darkQuality.acceptable &&
                          hasIssue(darkQuality, palmprint::quality::QualityIssueCode::TooDark),
                      "dark palm must be rejected with lighting advice");
    auto brightContext = qualityContext;
    brightContext.normalizedRoi = cv::Mat(256, 256, CV_8UC3, cv::Scalar::all(252));
    const auto brightQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        brightContext, qualityOptions);
    passed &= require(!brightQuality.acceptable &&
                          hasIssue(brightQuality, palmprint::quality::QualityIssueCode::Overexposed),
                      "overexposed palm must be rejected explicitly");

    auto farContext = qualityContext;
    auto farHand = fixedHand;
    const cv::Point2f imageCenter(320.0F, 320.0F);
    for (auto& point : farHand.points) point = imageCenter + (point - imageCenter) * 0.25F;
    farContext.landmarks = farHand;
    const auto farQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        farContext, qualityOptions);
    passed &= require(!farQuality.acceptable &&
                          hasIssue(farQuality, palmprint::quality::QualityIssueCode::PalmTooSmall),
                      "small distant palm must be rejected with approach-camera advice");

    auto incompleteContext = qualityContext;
    auto incompleteHand = fixedHand;
    for (int index = 0; index < 5; ++index) incompleteHand.confidence[static_cast<std::size_t>(index)] = 0.1F;
    incompleteContext.landmarks = incompleteHand;
    const auto incompleteQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        incompleteContext, qualityOptions);
    passed &= require(!incompleteQuality.acceptable &&
                          hasIssue(incompleteQuality, palmprint::quality::QualityIssueCode::IncompleteLandmarks),
                      "insufficient landmarks must be a hard failure");

    auto boundsContext = qualityContext;
    boundsContext.roiCorners[0].x = -1.0F;
    const auto boundsQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        boundsContext, qualityOptions);
    passed &= require(!boundsQuality.acceptable &&
                          hasIssue(boundsQuality, palmprint::quality::QualityIssueCode::RoiOutOfBounds),
                      "out-of-bounds ROI must be a hard failure");

    auto poseContext = qualityContext;
    auto poseHand = fixedHand;
    poseHand.points[0].x += 180.0F;
    poseContext.landmarks = poseHand;
    const auto poseQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        poseContext, qualityOptions);
    passed &= require(!poseQuality.acceptable &&
                          hasIssue(poseQuality, palmprint::quality::QualityIssueCode::InvalidPose),
                      "severe lateral pose must be rejected");

    auto curledContext = qualityContext;
    auto curledHand = fixedHand;
    curledHand.points[6] = cv::Point2f(245.0F, 215.0F);
    curledHand.points[7] = cv::Point2f(262.0F, 235.0F);
    curledHand.points[8] = cv::Point2f(250.0F, 255.0F);
    curledContext.landmarks = curledHand;
    const auto curledQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        curledContext, qualityOptions);
    passed &= require(
        !curledQuality.acceptable &&
            hasIssue(curledQuality,
                     palmprint::quality::QualityIssueCode::ClosedOrOccludedPalm),
        "curled or occluded fingers must fail the PQ1.1 open-palm gate");

    auto confidenceContext = qualityContext;
    auto qualityLowConfidenceHand = fixedHand;
    qualityLowConfidenceHand.presenceConfidence = 0.2F;
    qualityLowConfidenceHand.confidence.fill(0.2F);
    confidenceContext.landmarks = qualityLowConfidenceHand;
    const auto confidenceQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        confidenceContext, qualityOptions);
    passed &= require(!confidenceQuality.acceptable &&
                          hasIssue(confidenceQuality, palmprint::quality::QualityIssueCode::LowConfidence),
                      "low whole-hand confidence must be rejected");

    palmprint::quality::PalmQualityContext noHandContext;
    noHandContext.sourceImage = palmPattern;
    noHandContext.upstreamFailure = QStringLiteral("测试：未检测到手掌");
    const auto noHandQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        noHandContext, qualityOptions);
    passed &= require(noHandQuality.hardFailure &&
                          hasIssue(noHandQuality, palmprint::quality::QualityIssueCode::NoHand),
                      "missing hand must never be hidden by an overall score");

    auto nanContext = qualityContext;
    nanContext.normalizedRoi = cv::Mat(256, 256, CV_32FC1, cv::Scalar(1.0F));
    nanContext.normalizedRoi.at<float>(0, 0) = std::numeric_limits<float>::quiet_NaN();
    const auto nanQuality = palmprint::quality::PalmQualityEvaluator::evaluate(
        nanContext, qualityOptions);
    passed &= require(nanQuality.hardFailure &&
                          hasIssue(nanQuality, palmprint::quality::QualityIssueCode::NonFiniteValue),
                      "NaN input must be rejected as a hard failure");

    auto perturbedMcpHand = fixedHand;
    perturbedMcpHand.points[9] += cv::Point2f(8.0F, -5.0F);
    perturbedMcpHand.points[13] += cv::Point2f(-7.0F, 4.0F);
    const auto perturbedMcpRoi =
        palmprint::roi::PalmRoiExtractor::extract(palmPattern, perturbedMcpHand);
    passed &= require(perturbedMcpRoi.ok(),
                      "robust MCP geometry must tolerate small inner-landmark noise");
    if (fixedRoi.ok() && perturbedMcpRoi.ok()) {
        double averageCornerDrift = 0.0;
        for (std::size_t index = 0; index < fixedRoi.sourceCorners.size(); ++index) {
            const cv::Point2f difference =
                fixedRoi.sourceCorners[index] - perturbedMcpRoi.sourceCorners[index];
            averageCornerDrift += std::sqrt(difference.dot(difference));
        }
        averageCornerDrift /= fixedRoi.sourceCorners.size();
        passed &= require(averageCornerDrift < 8.0,
                          "robust MCP axis must limit ROI corner drift");
    }

    auto laterallySkewedHand = fixedHand;
    laterallySkewedHand.points[0].x += 180.0F;
    const auto laterallySkewedRoi =
        palmprint::roi::PalmRoiExtractor::extract(palmPattern, laterallySkewedHand);
    passed &= require(!laterallySkewedRoi.ok() &&
                          laterallySkewedRoi.failure ==
                              palmprint::roi::PalmRoiFailure::DegenerateGeometry,
                      "strong wrist lateral skew must fail the stable ROI pose gate");

    const cv::Mat affine = cv::getRotationMatrix2D(cv::Point2f(320.0F, 320.0F),
                                                    27.0,
                                                    1.15);
    cv::Mat transformedPattern;
    cv::warpAffine(palmPattern,
                   transformedPattern,
                   affine,
                   palmPattern.size(),
                   cv::INTER_LINEAR,
                   cv::BORDER_CONSTANT,
                   cv::Scalar(28, 28, 28));
    auto transformedHand = fixedHand;
    for (cv::Point2f& point : transformedHand.points) {
        point = transformPoint(affine, point);
    }
    const auto transformedRoi =
        palmprint::roi::PalmRoiExtractor::extract(transformedPattern, transformedHand);
    passed &= require(transformedRoi.ok(),
                      "rotated and scaled landmarks must produce a valid ROI");
    if (fixedRoi.ok() && transformedRoi.ok()) {
        cv::Mat difference;
        cv::absdiff(fixedRoi.image, transformedRoi.image, difference);
        const cv::Scalar meanDifference = cv::mean(difference);
        const double averageDifference =
            (meanDifference[0] + meanDifference[1] + meanDifference[2]) / 3.0;
        passed &= require(averageDifference < 8.0,
                          "ROI must be consistent under rotation and scale");
    }

    const auto pipelineOptions = palmprint::service::RoiFeaturePipeline::loadOptions(
        palmprint::core::AppPaths::defaultConfigPath());
    passed &= require(pipelineOptions.preprocess.outputSize == 256 &&
                          pipelineOptions.feature.lbpCellsPerAxis == 8 &&
                          pipelineOptions.feature.lbpBins == 59 &&
                          pipelineOptions.feature.gaborWavelengths.size() == 2 &&
                          pipelineOptions.feature.hogBins == 9 &&
                          std::abs(pipelineOptions.matching.lbpWeight - 0.40) < 1.0e-12,
                      "versioned traditional algorithm parameters must load from default.ini");
    const auto loadedTemporalOptions =
        palmprint::landmark::TemporalLandmarkFilter::loadOptions(
            palmprint::core::AppPaths::defaultConfigPath());
    passed &= require(loadedTemporalOptions.windowSize == 5 &&
                          loadedTemporalOptions.minimumStableFrames == 3 &&
                          loadedTemporalOptions.frameSamplingInterval == 5 &&
                          std::abs(loadedTemporalOptions.maximumOutlierMotion - 0.30F) < 1.0e-6F &&
                          std::abs(loadedTemporalOptions.maximumNormalizedJitter - 0.08F) < 1.0e-6F,
                      "versioned temporal landmark parameters must load from default.ini");
    palmprint::service::RoiFeaturePipeline featurePipeline(pipelineOptions);
    const auto fixedFeatures = featurePipeline.process(fixedRoi.image);
    passed &= require(fixedFeatures.ok(),
                      "valid ROI must pass preprocessing and traditional features");
    if (fixedFeatures.ok()) {
        passed &= require(fixedFeatures.processedImage.type() == CV_8UC1 &&
                              fixedFeatures.processedImage.size() == cv::Size(256, 256),
                          "preprocessing must produce one 256x256 8-bit gray image");
        passed &= require(fixedFeatures.features.lbp.values.size() == 3776,
                          "LBP dimension must be 8x8x59 = 3776");
        passed &= require(fixedFeatures.features.gabor.values.size() == 1024,
                          "Gabor dimension must be 2x4x8x8x2 = 1024");
        passed &= require(fixedFeatures.features.hog.values.size() == 8100,
                          "HOG dimension must be 15x15x4x9 = 8100");
        passed &= require(fixedFeatures.features.lbp.algorithmVersion == 1 &&
                              fixedFeatures.features.gabor.algorithmVersion == 1 &&
                              fixedFeatures.features.hog.algorithmVersion == 1,
                          "traditional feature algorithm versions must be fixed at v1");
        passed &= require(fixedFeatures.features.lbp.finite() &&
                              fixedFeatures.features.gabor.finite() &&
                              fixedFeatures.features.hog.finite(),
                          "all traditional feature values must be finite");

        const auto repeatedFeatures = featurePipeline.process(fixedRoi.image);
        passed &= require(repeatedFeatures.ok(),
                          "repeated feature extraction must succeed");
        if (repeatedFeatures.ok()) {
            passed &= require(fixedFeatures.features.lbp.values ==
                                  repeatedFeatures.features.lbp.values &&
                                  fixedFeatures.features.gabor.values ==
                                  repeatedFeatures.features.gabor.values &&
                                  fixedFeatures.features.hog.values ==
                                  repeatedFeatures.features.hog.values,
                              "traditional feature extraction must be deterministic");
        }
    }

    auto enhancedOptions = pipelineOptions.preprocess;
    enhancedOptions.enableGaborEnhancement = true;
    const auto enhanced = palmprint::preprocess::PalmPreprocessor::process(
        fixedRoi.image, enhancedOptions);
    passed &= require(enhanced.ok() && enhanced.image.size() == cv::Size(256, 256),
                      "optional Gabor preprocessing enhancement must produce a valid ROI");

    cv::Mat differentRoi(256, 256, CV_8UC3);
    for (int row = 0; row < differentRoi.rows; ++row) {
        for (int column = 0; column < differentRoi.cols; ++column) {
            const unsigned char value =
                ((row / 12 + column / 12) % 2 == 0) ? 20 : 235;
            differentRoi.at<cv::Vec3b>(row, column) =
                cv::Vec3b(value, static_cast<unsigned char>(255 - value), value);
        }
    }
    cv::line(differentRoi, cv::Point(0, 32), cv::Point(255, 220),
             cv::Scalar(250, 40, 180), 13, cv::LINE_AA);
    cv::circle(differentRoi, cv::Point(180, 70), 38,
               cv::Scalar(20, 220, 70), cv::FILLED, cv::LINE_AA);

    const auto sameMatch = featurePipeline.compare(fixedRoi.image, fixedRoi.image);
    const auto differentMatch = featurePipeline.compare(fixedRoi.image, differentRoi);
    passed &= require(sameMatch.ok() && differentMatch.ok(),
                      "same and different ROI matches must both succeed");
    if (sameMatch.ok() && differentMatch.ok()) {
        std::cout << "Traditional match baseline: same="
                  << sameMatch.scores.finalScore
                  << ", different=" << differentMatch.scores.finalScore
                  << ", LBP/Gabor/HOG different="
                  << differentMatch.scores.traditional.lbp.similarity << '/'
                  << differentMatch.scores.traditional.gabor.similarity << '/'
                  << differentMatch.scores.traditional.hog.similarity
                  << ", total-ms=" << sameMatch.elapsedMilliseconds << '\n';
        passed &= require(std::isfinite(sameMatch.scores.finalScore) &&
                              std::isfinite(differentMatch.scores.finalScore),
                          "matching scores must not contain NaN or Inf");
        passed &= require(sameMatch.scores.traditional.lbp.similarity >
                              differentMatch.scores.traditional.lbp.similarity &&
                              sameMatch.scores.traditional.gabor.similarity >
                              differentMatch.scores.traditional.gabor.similarity &&
                              sameMatch.scores.traditional.hog.similarity >
                              differentMatch.scores.traditional.hog.similarity,
                          "each feature must rank identical ROI above clearly different ROI");
        passed &= require(sameMatch.scores.finalScore >
                              differentMatch.scores.finalScore,
                          "fused score must rank identical ROI above clearly different ROI");
    }

    if (transformedRoi.ok() && differentMatch.ok()) {
        const auto transformedMatch =
            featurePipeline.compare(fixedRoi.image, transformedRoi.image);
        passed &= require(transformedMatch.ok(),
                          "rotation/scale normalized ROI match must succeed");
        if (transformedMatch.ok()) {
            passed &= require(transformedMatch.scores.finalScore >
                                  differentMatch.scores.finalScore,
                              "normalized rotated/scaled ROI must match better than a different ROI");
        }
    }

    palmprint::feature::DeepFeatureOptions missingDeepOptions;
    missingDeepOptions.modelPath = QDir(temporaryDirectory.path()).filePath(
        QStringLiteral("missing-embedding.onnx"));
    missingDeepOptions.outputDimension = 8;
    palmprint::feature::DeepEmbeddingExtractor missingDeep(missingDeepOptions);
    passed &= require(!missingDeep.initialize() &&
                          missingDeep.status().errorMessage.contains(QStringLiteral("不存在")),
                      "missing ONNX model must fail explicitly");

    palmprint::feature::DeepFeatureOptions corruptDeepOptions = missingDeepOptions;
    corruptDeepOptions.modelPath = palmprint::core::AppPaths::defaultConfigPath();
    palmprint::feature::DeepEmbeddingExtractor corruptDeep(corruptDeepOptions);
    passed &= require(!corruptDeep.initialize() &&
                          !corruptDeep.status().errorMessage.isEmpty(),
                      "corrupt/incompatible ONNX model must fail explicitly");

    auto hashMismatchOptions = corruptDeepOptions;
    hashMismatchOptions.expectedSha256 = QString(64, QLatin1Char('0'));
    palmprint::feature::DeepEmbeddingExtractor hashMismatch(
        hashMismatchOptions, std::make_shared<ScriptedDeepBackend>(
                                 ScriptedDeepBackend::Behavior::Good, 8));
    passed &= require(!hashMismatch.initialize() &&
                          hashMismatch.status().errorMessage.contains(QStringLiteral("SHA-256")),
                      "model SHA-256 mismatch must fail before backend inference");

    palmprint::feature::DeepFeatureOptions deepOptions = corruptDeepOptions;
    deepOptions.modelId = QStringLiteral("test-palm-encoder");
    deepOptions.modelVersion = QStringLiteral("1");
    deepOptions.outputDimension = 8;
    auto goodExtractor = std::make_shared<palmprint::feature::DeepEmbeddingExtractor>(
        deepOptions, std::make_shared<ScriptedDeepBackend>(
                         ScriptedDeepBackend::Behavior::Good, 8));
    passed &= require(goodExtractor->initialize(),
                      "injectable deterministic deep backend must initialize");
    const auto deepFirst = goodExtractor->extract(fixedRoi.image);
    const auto deepRepeat = goodExtractor->extract(fixedRoi.image);
    const auto deepDifferent = goodExtractor->extract(differentRoi);
    const auto normOf = [](const auto& values) {
        double squared = 0.0;
        for (float value : values) squared += static_cast<double>(value) * value;
        return std::sqrt(squared);
    };
    passed &= require(deepFirst.ok() && deepRepeat.ok() && deepDifferent.ok() &&
                          deepFirst.outputShape == std::vector<std::int64_t>({1, 8}) &&
                          deepFirst.embedding.values == deepRepeat.embedding.values &&
                          std::abs(normOf(deepFirst.embedding.values) - 1.0) < 1.0e-5,
                      "fixed deep input must have deterministic 8D finite L2-normalized output");
    const auto sameDeepScore = palmprint::matching::FeatureMatcher::compare(
        deepFirst.embedding, deepRepeat.embedding,
        palmprint::matching::DistanceMetric::Cosine);
    const auto differentDeepScore = palmprint::matching::FeatureMatcher::compare(
        deepFirst.embedding, deepDifferent.embedding,
        palmprint::matching::DistanceMetric::Cosine);
    passed &= require(sameDeepScore.valid && differentDeepScore.valid &&
                          sameDeepScore.similarity > differentDeepScore.similarity,
                      "deep cosine score must rank identical input above a different input");

    auto wrongShapeExtractor = std::make_shared<palmprint::feature::DeepEmbeddingExtractor>(
        deepOptions, std::make_shared<ScriptedDeepBackend>(
                         ScriptedDeepBackend::Behavior::WrongShape, 8));
    wrongShapeExtractor->initialize();
    passed &= require(!wrongShapeExtractor->extract(fixedRoi.image).ok(),
                      "wrong deep output shape must be rejected");
    for (const auto behavior : {ScriptedDeepBackend::Behavior::Nan,
                                ScriptedDeepBackend::Behavior::Inf}) {
        auto invalidExtractor = std::make_shared<palmprint::feature::DeepEmbeddingExtractor>(
            deepOptions, std::make_shared<ScriptedDeepBackend>(behavior, 8));
        invalidExtractor->initialize();
        passed &= require(!invalidExtractor->extract(fixedRoi.image).ok(),
                          "NaN/Inf deep output must be rejected");
    }
    auto invalidInputOptions = deepOptions;
    invalidInputOptions.inputChannels = 3;
    palmprint::feature::DeepEmbeddingExtractor invalidInputShape(
        invalidInputOptions, std::make_shared<ScriptedDeepBackend>(
                                 ScriptedDeepBackend::Behavior::Good, 8));
    passed &= require(!invalidInputShape.initialize(),
                      "unsupported deep input shape must fail configuration validation");

    auto fusedOptions = pipelineOptions;
    fusedOptions.mode = palmprint::feature::FeatureMode::Fused;
    fusedOptions.deep = deepOptions;
    fusedOptions.testOnlyBypassLifecycle = true;
    palmprint::service::RoiFeaturePipeline fusedPipeline(fusedOptions, goodExtractor);
    const auto sameFused = fusedPipeline.compare(fixedRoi.image, fixedRoi.image);
    const auto differentFused = fusedPipeline.compare(fixedRoi.image, differentRoi);
    passed &= require(sameFused.ok() && differentFused.ok() &&
                          sameFused.scores.finalScore > differentFused.scores.finalScore &&
                          sameFused.scores.normalizedTraditionalScore > 0.99 &&
                          sameFused.scores.normalizedDeepScore > 0.99,
                      "fused mode must normalize both scores and rank same above different");
    const auto mixedPolicy = palmprint::matching::FeatureMatcher::compareHybrid(
        fixedFeatures.features, &deepFirst.embedding,
        fixedFeatures.features, nullptr,
        palmprint::feature::FeatureMode::Fused, fusedOptions.matching);
    passed &= require(!mixedPolicy.ok() && mixedPolicy.errorMessage.contains(
                          QStringLiteral("没有兼容深度段")),
                      "fused mode must explicitly reject a mixed template without deep data");
    const auto deepOnlyScore = palmprint::matching::FeatureMatcher::compareHybrid(
        fixedFeatures.features, &deepFirst.embedding,
        fixedFeatures.features, &deepRepeat.embedding,
        palmprint::feature::FeatureMode::DeepOnly, fusedOptions.matching);
    passed &= require(deepOnlyScore.ok() && deepOnlyScore.finalScore > 0.99 &&
                          deepOnlyScore.normalizedTraditionalScore == 0.0,
                      "deep-only mode must use only the normalized deep score");

    const auto emptyPipelineResult = featurePipeline.process(cv::Mat{});
    passed &= require(!emptyPipelineResult.ok() &&
                          !emptyPipelineResult.errorMessage.isEmpty(),
                      "empty ROI must fail the shared feature pipeline explicitly");
    const auto unsupportedDepth = featurePipeline.process(
        cv::Mat(256, 256, CV_32FC1, cv::Scalar(0.5F)));
    passed &= require(!unsupportedDepth.ok() &&
                          !unsupportedDepth.errorMessage.isEmpty(),
                      "non-8-bit ROI must fail preprocessing explicitly");
    if (fixedFeatures.ok()) {
        auto incompatible = fixedFeatures.features.lbp;
        incompatible.values.pop_back();
        const auto incompatibleScore = palmprint::matching::FeatureMatcher::compare(
            fixedFeatures.features.lbp,
            incompatible,
            palmprint::matching::DistanceMetric::ChiSquare);
        passed &= require(!incompatibleScore.valid &&
                              !incompatibleScore.errorMessage.isEmpty(),
                          "incompatible feature dimensions must fail explicitly");
    }

    auto outOfBoundsHand = fixedHand;
    for (cv::Point2f& point : outOfBoundsHand.points) {
        point.x -= 300.0F;
    }
    const auto outOfBoundsRoi =
        palmprint::roi::PalmRoiExtractor::extract(palmPattern, outOfBoundsHand);
    passed &= require(outOfBoundsRoi.failure ==
                          palmprint::roi::PalmRoiFailure::OutOfBounds,
                      "out-of-bounds ROI must fail explicitly");

    auto degenerateHand = fixedHand;
    for (int index : {9, 13, 17}) {
        degenerateHand.points[static_cast<std::size_t>(index)] =
            degenerateHand.points[5];
    }
    const auto degenerateRoi =
        palmprint::roi::PalmRoiExtractor::extract(palmPattern, degenerateHand);
    passed &= require(degenerateRoi.failure ==
                          palmprint::roi::PalmRoiFailure::DegenerateGeometry,
                      "degenerate landmarks must fail explicitly");

    auto lowConfidenceHand = fixedHand;
    lowConfidenceHand.confidence[9] = 0.2F;
    const auto lowConfidenceRoi =
        palmprint::roi::PalmRoiExtractor::extract(palmPattern, lowConfidenceHand);
    passed &= require(lowConfidenceRoi.failure ==
                          palmprint::roi::PalmRoiFailure::LowConfidence,
                      "low-confidence structural landmarks must fail explicitly");

    palmprint::landmark::OpenCvDnnHandLandmarkBackend missingModelBackend({
        QStringLiteral("missing-palm-detector.tflite"),
        QStringLiteral("missing-hand-landmarks.tflite"),
        0.5F,
        0.5F
    });
    const auto missingModelResult = missingModelBackend.infer(palmPattern);
    passed &= require(missingModelResult.failure ==
                          palmprint::landmark::LandmarkFailure::ModelMissing,
                      "missing landmark models must fail explicitly");

    palmprint::landmark::OpenCvDnnHandLandmarkBackend realModelBackend({
        palmprint::core::AppPaths::palmDetectorModelPath(),
        palmprint::core::AppPaths::handLandmarkModelPath(),
        0.5F,
        0.5F
    });
    QString modelError;
    const bool modelsLoaded = realModelBackend.initialize(&modelError);
    if (!modelsLoaded) {
        std::cerr << "Model load error: " << modelError.toLocal8Bit().constData() << '\n';
    }
    passed &= require(modelsLoaded,
                      "official MediaPipe TFLite models must load through OpenCV DNN");
    if (modelsLoaded) {
        const cv::Mat blankFrame(512, 512, CV_8UC3, cv::Scalar::all(0));
        const auto blankResult = realModelBackend.infer(blankFrame);
        if (blankResult.failure != palmprint::landmark::LandmarkFailure::NoHand &&
            blankResult.failure != palmprint::landmark::LandmarkFailure::LowConfidence) {
            std::cerr << "Unexpected blank inference failure "
                      << static_cast<int>(blankResult.failure) << ": "
                      << blankResult.message.toLocal8Bit().constData() << '\n';
        }
        passed &= require(!blankResult.ok(),
                          "blank image must not produce a fabricated hand result");
        passed &= require(blankResult.failure == palmprint::landmark::LandmarkFailure::NoHand ||
                              blankResult.failure ==
                                  palmprint::landmark::LandmarkFailure::LowConfidence,
                          "blank image must report no hand or low confidence");

        const QString samplePath = QDir(palmprint::core::AppPaths::assetsRoot())
                                       .filePath(QStringLiteral(
                                           "samples/04_low_light_left_palm.jpg"));
        passed &= require(QFile::exists(samplePath), "side-lit sample missing");
        if (QFile::exists(samplePath)) {
            const auto sampleLoad = palmprint::core::ImageLoader::load(samplePath);
            passed &= require(sampleLoad.ok(),
                              "licensed side-lit sample image must load");
            if (sampleLoad.ok()) {
                const cv::Mat sampleBgr =
                    palmprint::core::ImageLoader::toBgrMat(sampleLoad.image);
                const auto sampleResult = realModelBackend.infer(sampleBgr);
                if (!sampleResult.ok()) {
                    std::cerr << "Sample inference error: "
                              << sampleResult.message.toLocal8Bit().constData() << '\n';
                }
                passed &= require(sampleResult.ok(),
                                  "MediaPipe sample must produce 21 landmarks");
                if (sampleResult.ok()) {
                    const auto sampleRoi = palmprint::roi::PalmRoiExtractor::extract(
                        sampleBgr, sampleResult.hand);
                    if (!sampleRoi.ok()) {
                        std::cerr << "Sample ROI error: "
                                  << sampleRoi.failureReason.toLocal8Bit().constData()
                                  << '\n';
                    }
                    passed &= require(sampleRoi.ok(),
                                      "Side-lit sample must produce a bounded palm ROI");
                    if (sampleRoi.ok()) {
                        passed &= require(sampleRoi.image.cols == 256 &&
                                              sampleRoi.image.rows == 256,
                                          "MediaPipe sample ROI must be normalized to 256x256");
                    }
                }
            }
        }

        const QString manualSampleDirectory =
            QDir(palmprint::core::AppPaths::assetsRoot())
                .filePath(QStringLiteral("samples"));
        struct FrontalPalmFixture {
            QString fileName;
            palmprint::landmark::HandSide expectedSide;
        };
        const std::array<FrontalPalmFixture, 2> frontalPalmSamples = {{
            {QStringLiteral("01_clear_left_palm.jpg"),
             palmprint::landmark::HandSide::Left},
            {QStringLiteral("02_clear_right_palm.png"),
             palmprint::landmark::HandSide::Right}
        }};
        for (const auto& fixture : frontalPalmSamples) {
            const QString& fileName = fixture.fileName;
            const QString path = QDir(manualSampleDirectory).filePath(fileName);
            if (!QFile::exists(path)) {
                passed &= require(false, "required palm sample is missing");
                continue;
            }
            const auto loaded = palmprint::core::ImageLoader::load(path);
            passed &= require(loaded.ok(),
                              "licensed frontal-palm regression image must load");
            if (!loaded.ok()) {
                continue;
            }
            const cv::Mat image = palmprint::core::ImageLoader::toBgrMat(loaded.image);
            const auto result = realModelBackend.infer(image);
            if (!result.ok()) {
                std::cerr << "Frontal-palm inference error for "
                          << fileName.toLocal8Bit().constData() << ": "
                          << result.message.toLocal8Bit().constData() << '\n';
            }
            passed &= require(result.ok(),
                              "landscape and portrait frontal palms must produce landmarks");
            if (result.ok()) {
                passed &= require(result.hand.presenceConfidence > 0.9F,
                                  "frontal-palm landmark presence must remain high");
                passed &= require(
                    result.hand.side == fixture.expectedSide,
                    "unmirrored frontal-palm fixtures must report anatomical handedness");
                cv::Mat horizontallyMirrored;
                cv::flip(image, horizontallyMirrored, 1);
                realModelBackend.setInputImageMirrored(true);
                const auto mirroredResult = realModelBackend.infer(horizontallyMirrored);
                realModelBackend.setInputImageMirrored(false);
                passed &= require(
                    mirroredResult.ok() && mirroredResult.hand.side == fixture.expectedSide,
                    "explicit mirrored-input mode must preserve anatomical handedness after a horizontal flip");
                const auto roi = palmprint::roi::PalmRoiExtractor::extract(image, result.hand);
                if (!roi.ok()) {
                    std::cerr << "Frontal-palm ROI error for "
                              << fileName.toLocal8Bit().constData() << ": "
                              << roi.failureReason.toLocal8Bit().constData() << '\n';
                }
                passed &= require(roi.ok(),
                                  "frontal-palm regression image must produce a bounded ROI");
                if (roi.ok()) {
                    palmprint::quality::PalmQualityContext realQualityContext;
                    realQualityContext.sourceImage = image;
                    realQualityContext.normalizedRoi = roi.image;
                    realQualityContext.landmarks = result.hand;
                    realQualityContext.roiCorners = roi.sourceCorners;
                    realQualityContext.roiGeometryAvailable = true;
                    const auto realQuality =
                        palmprint::quality::PalmQualityEvaluator::evaluate(
                            realQualityContext, qualityOptions);
                    if (!realQuality.acceptable) {
                        std::cerr << "Frontal-palm PQ1.1 rejection for "
                                  << fileName.toLocal8Bit().constData() << ": "
                                  << realQuality.diagnosticSummary().toLocal8Bit().constData()
                                  << '\n';
                    }
                    passed &= require(
                        realQuality.acceptable,
                        "clear frontal-palm fixtures must pass PQ1.1 quality gating");
                }
            }
        }

        struct NegativeQualityFixture {
            QString fileName;
            palmprint::quality::QualityIssueCode expectedIssue;
        };
        const std::array<NegativeQualityFixture, 2> negativeQualitySamples = {{
            {QStringLiteral("03_blurry_hand_negative.jpg"),
             palmprint::quality::QualityIssueCode::PalmSurfaceUnverified},
            {QStringLiteral("07_tilted_curled_right_hand.jpg"),
             palmprint::quality::QualityIssueCode::ClosedOrOccludedPalm}
        }};
        for (const auto& fixture : negativeQualitySamples) {
            const QString path = QDir(manualSampleDirectory).filePath(fixture.fileName);
            if (!QFile::exists(path)) {
                passed &= require(false, "required palm sample is missing");
                continue;
            }
            const auto loaded = palmprint::core::ImageLoader::load(path);
            passed &= require(loaded.ok(),
                              "negative quality regression image must load");
            if (!loaded.ok()) {
                continue;
            }
            const cv::Mat image = palmprint::core::ImageLoader::toBgrMat(loaded.image);
            const auto result = realModelBackend.infer(image);
            passed &= require(result.ok(),
                              "negative quality fixture must reach the quality gate");
            if (!result.ok()) {
                continue;
            }
            const auto roi = palmprint::roi::PalmRoiExtractor::extract(image, result.hand);
            passed &= require(roi.ok(),
                              "negative quality fixture must produce a diagnostic ROI");
            if (!roi.ok()) {
                continue;
            }
            palmprint::quality::PalmQualityContext realQualityContext;
            realQualityContext.sourceImage = image;
            realQualityContext.normalizedRoi = roi.image;
            realQualityContext.landmarks = result.hand;
            realQualityContext.roiCorners = roi.sourceCorners;
            realQualityContext.roiGeometryAvailable = true;
            const auto report = palmprint::quality::PalmQualityEvaluator::evaluate(
                realQualityContext, qualityOptions);
            passed &= require(!report.acceptable && report.hardFailure,
                              "non-palmar or curled fixture must fail PQ1.1");
            passed &= require(hasIssue(report, fixture.expectedIssue),
                              "negative fixture must report its actionable PQ1.1 reason");
        }
    }

    QString directoryError;
    const QString nestedFile =
        QDir(temporaryDirectory.path()).filePath(QStringLiteral("a/b/c/file.bin"));
    const bool directoryCreated =
        palmprint::core::AppPaths::ensureParentDirectory(nestedFile, &directoryError);
    if (!directoryCreated) {
        std::cerr << "Directory error: "
                  << directoryError.toLocal8Bit().constData() << '\n';
    }
    passed &= require(directoryCreated, "nested directory creation");
    passed &= require(QDir(QFileInfo(nestedFile).absolutePath()).exists(),
                      "nested parent directory must exist");

    if (passed) {
        std::cout << "PASS: codecs, Unicode loading, frame quality, PQ1.1 full quality "
                     "and hard failures, MediaPipe/OpenCV DNN failure handling, "
                     "256x256 ROI geometry/invariance, shared "
                     "preprocessing, LBP/Gabor/HOG and deep/fused dimensions/determinism/matching, "
                     "failure paths, directory creation, and SQLite schema verified.\n";
        return 0;
    }
    return 1;
}
