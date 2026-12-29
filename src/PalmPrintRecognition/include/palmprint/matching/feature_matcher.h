#pragma once

#include "palmprint/feature/deep_embedding.h"
#include "palmprint/feature/traditional_features.h"

#include <QString>

namespace palmprint::matching {

enum class DistanceMetric {
    ChiSquare,
    Euclidean,
    Cosine
};

struct MatchingOptions {
    double lbpWeight = 0.40;
    double gaborWeight = 0.30;
    double hogWeight = 0.30;
    double traditionalWeight = 0.55;
    double deepWeight = 0.45;
    double traditionalScoreMinimum = 0.0;
    double traditionalScoreMaximum = 1.0;
    double deepScoreMinimum = 0.0;
    double deepScoreMaximum = 1.0;
};

struct FeatureScore {
    QString featureType;
    QString metricName;
    double rawDistance = 0.0;
    double similarity = 0.0;
    bool valid = false;
    QString errorMessage;
};

struct FusionScore {
    FeatureScore lbp;
    FeatureScore gabor;
    FeatureScore hog;
    double unweightedScore = 0.0;
    double weightedScore = 0.0;
    double elapsedMilliseconds = 0.0;
    QString errorMessage;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && lbp.valid && gabor.valid && hog.valid;
    }
};

struct HybridScore {
    feature::FeatureMode mode = feature::FeatureMode::TraditionalOnly;
    FusionScore traditional;
    FeatureScore deep;
    double normalizedTraditionalScore = 0.0;
    double normalizedDeepScore = 0.0;
    double finalScore = 0.0;
    double elapsedMilliseconds = 0.0;
    QString errorMessage;

    [[nodiscard]] bool ok() const noexcept { return errorMessage.isEmpty(); }
};

class FeatureMatcher final {
public:
    static constexpr int AlgorithmVersion = 1;

    static FeatureScore compare(const feature::FeatureVector& first,
                                const feature::FeatureVector& second,
                                DistanceMetric metric);
    static FusionScore compare(const feature::TraditionalFeatureSet& first,
                               const feature::TraditionalFeatureSet& second,
                               const MatchingOptions& options = {});
    static HybridScore compareHybrid(
        const feature::TraditionalFeatureSet& firstTraditional,
        const feature::FeatureVector* firstDeep,
        const feature::TraditionalFeatureSet& secondTraditional,
        const feature::FeatureVector* secondDeep,
        feature::FeatureMode mode,
        const MatchingOptions& options = {});
};

}  // namespace palmprint::matching
