#pragma once

#include "palmprint/feature/traditional_features.h"
#include "palmprint/feature/deep_embedding.h"
#include "palmprint/feature/model_lifecycle.h"
#include "palmprint/evaluation/calibration.h"
#include "palmprint/matching/feature_matcher.h"
#include "palmprint/preprocess/palm_preprocessor.h"

#include <QString>

#include <opencv2/core/mat.hpp>

#include <memory>

namespace palmprint::service {

struct RoiFeaturePipelineOptions {
    preprocess::PreprocessOptions preprocess;
    feature::TraditionalFeatureOptions feature;
    matching::MatchingOptions matching;
    feature::FeatureMode mode = feature::FeatureMode::TraditionalOnly;
    feature::DeepFeatureOptions deep;
    QString modelManifestPath;
    QString calibrationPath;
    bool allowSafeTraditionalFallback = true;
    // Test seam for deterministic injected backends; never loaded from production INI.
    bool testOnlyBypassLifecycle = false;
};

struct ProcessedRoiFeatures {
    cv::Mat processedImage;
    feature::TraditionalFeatureSet features;
    feature::DeepEmbeddingResult deep;
    QString errorMessage;
    double elapsedMilliseconds = 0.0;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && !processedImage.empty() && features.ok();
    }
};

struct RoiMatchResult {
    ProcessedRoiFeatures first;
    ProcessedRoiFeatures second;
    matching::HybridScore scores;
    QString errorMessage;
    double elapsedMilliseconds = 0.0;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && first.ok() && second.ok() && scores.ok();
    }
};

class RoiFeaturePipeline final {
public:
    static constexpr int AlgorithmVersion = 2;
    static constexpr int LegacyAlgorithmVersion = 1;

    explicit RoiFeaturePipeline(RoiFeaturePipelineOptions options = {});
    RoiFeaturePipeline(
        RoiFeaturePipelineOptions options,
        std::shared_ptr<feature::DeepEmbeddingExtractor> deepExtractor);

    static RoiFeaturePipelineOptions loadOptions(const QString& iniPath,
                                                 QString* warningMessage = nullptr);

    [[nodiscard]] ProcessedRoiFeatures process(const cv::Mat& roi) const;
    [[nodiscard]] RoiMatchResult compare(const cv::Mat& firstRoi,
                                         const cv::Mat& secondRoi) const;
    [[nodiscard]] const RoiFeaturePipelineOptions& options() const noexcept;
    [[nodiscard]] const feature::DeepEmbeddingStatus& deepStatus() const noexcept;
    [[nodiscard]] const feature::ModelLifecycleStatus& modelLifecycleStatus() const noexcept;
    [[nodiscard]] const evaluation::CalibrationStatus& calibrationStatus() const noexcept;

private:
    RoiFeaturePipelineOptions options_;
    std::shared_ptr<feature::DeepEmbeddingExtractor> deepExtractor_;
    feature::ModelLifecycleStatus modelLifecycleStatus_;
    evaluation::CalibrationStatus calibrationStatus_;
};

}  // namespace palmprint::service
