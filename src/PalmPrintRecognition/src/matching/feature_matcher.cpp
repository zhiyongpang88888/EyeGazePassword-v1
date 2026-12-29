#include "palmprint/matching/feature_matcher.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>

namespace palmprint::matching {
namespace {

double clampScore(double value) {
    return std::clamp(value, 0.0, 1.0);
}

double normalizeScore(double value, double minimum, double maximum, bool* ok) {
    if (!std::isfinite(value) || !std::isfinite(minimum) || !std::isfinite(maximum) ||
        maximum <= minimum) {
        if (ok != nullptr) *ok = false;
        return 0.0;
    }
    if (ok != nullptr) *ok = true;
    return clampScore((value - minimum) / (maximum - minimum));
}

}  // namespace

FeatureScore FeatureMatcher::compare(const feature::FeatureVector& first,
                                     const feature::FeatureVector& second,
                                     DistanceMetric metric) {
    FeatureScore result;
    result.featureType = first.type;
    if (first.type != second.type || first.algorithmVersion != second.algorithmVersion ||
        first.values.empty() || first.values.size() != second.values.size() ||
        !first.finite() || !second.finite()) {
        result.errorMessage = QStringLiteral("特征类型、版本、维度或数值不兼容。");
        return result;
    }

    switch (metric) {
    case DistanceMetric::ChiSquare: {
        double distance = 0.0;
        for (std::size_t index = 0; index < first.values.size(); ++index) {
            const double a = first.values[index];
            const double b = second.values[index];
            const double difference = a - b;
            distance += difference * difference / (a + b + 1.0e-12);
        }
        result.metricName = QStringLiteral("Chi-square");
        result.rawDistance = 0.5 * distance;
        result.similarity = 1.0 / (1.0 + result.rawDistance);
        break;
    }
    case DistanceMetric::Euclidean: {
        double squaredDistance = 0.0;
        for (std::size_t index = 0; index < first.values.size(); ++index) {
            const double difference = static_cast<double>(first.values[index]) -
                                      static_cast<double>(second.values[index]);
            squaredDistance += difference * difference;
        }
        result.metricName = QStringLiteral("Euclidean");
        result.rawDistance = std::sqrt(squaredDistance);
        result.similarity = std::exp(-result.rawDistance);
        break;
    }
    case DistanceMetric::Cosine: {
        double dot = 0.0;
        double firstNorm = 0.0;
        double secondNorm = 0.0;
        for (std::size_t index = 0; index < first.values.size(); ++index) {
            const double a = first.values[index];
            const double b = second.values[index];
            dot += a * b;
            firstNorm += a * a;
            secondNorm += b * b;
        }
        double cosine = 0.0;
        if (firstNorm <= 1.0e-20 && secondNorm <= 1.0e-20) {
            cosine = 1.0;
        } else if (firstNorm > 1.0e-20 && secondNorm > 1.0e-20) {
            cosine = dot / std::sqrt(firstNorm * secondNorm);
        }
        cosine = std::clamp(cosine, -1.0, 1.0);
        result.metricName = QStringLiteral("Cosine");
        result.rawDistance = 1.0 - cosine;
        result.similarity = clampScore((cosine + 1.0) * 0.5);
        break;
    }
    }

    if (!std::isfinite(result.rawDistance) || !std::isfinite(result.similarity)) {
        result.errorMessage = QStringLiteral("距离计算产生非有限数值。");
        return result;
    }
    result.similarity = clampScore(result.similarity);
    result.valid = true;
    return result;
}

FusionScore FeatureMatcher::compare(const feature::TraditionalFeatureSet& first,
                                    const feature::TraditionalFeatureSet& second,
                                    const MatchingOptions& options) {
    const auto start = std::chrono::steady_clock::now();
    FusionScore result;
    if (!first.ok() || !second.ok()) {
        result.errorMessage = QStringLiteral("至少一组传统特征无效。");
        return result;
    }
    const double weightSum = options.lbpWeight + options.gaborWeight + options.hogWeight;
    if (options.lbpWeight < 0.0 || options.gaborWeight < 0.0 || options.hogWeight < 0.0 ||
        weightSum <= 1.0e-12) {
        result.errorMessage = QStringLiteral("融合权重必须非负且总和大于零。");
        return result;
    }

    result.lbp = compare(first.lbp, second.lbp, DistanceMetric::ChiSquare);
    result.gabor = compare(first.gabor, second.gabor, DistanceMetric::Euclidean);
    result.hog = compare(first.hog, second.hog, DistanceMetric::Cosine);
    if (!result.lbp.valid || !result.gabor.valid || !result.hog.valid) {
        result.errorMessage = QStringLiteral("至少一路特征距离计算失败。");
        return result;
    }

    result.unweightedScore =
        (result.lbp.similarity + result.gabor.similarity + result.hog.similarity) / 3.0;
    result.weightedScore =
        (options.lbpWeight * result.lbp.similarity +
         options.gaborWeight * result.gabor.similarity +
         options.hogWeight * result.hog.similarity) /
        weightSum;
    result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    return result;
}

HybridScore FeatureMatcher::compareHybrid(
    const feature::TraditionalFeatureSet& firstTraditional,
    const feature::FeatureVector* firstDeep,
    const feature::TraditionalFeatureSet& secondTraditional,
    const feature::FeatureVector* secondDeep,
    feature::FeatureMode mode,
    const MatchingOptions& options) {
    const auto start = std::chrono::steady_clock::now();
    HybridScore result;
    result.mode = mode;
    bool normalized = false;

    if (mode != feature::FeatureMode::DeepOnly) {
        result.traditional = compare(firstTraditional, secondTraditional, options);
        if (!result.traditional.ok()) {
            result.errorMessage = QStringLiteral("传统特征比较失败：%1")
                                      .arg(result.traditional.errorMessage);
            return result;
        }
        result.normalizedTraditionalScore = normalizeScore(
            result.traditional.weightedScore,
            options.traditionalScoreMinimum,
            options.traditionalScoreMaximum,
            &normalized);
        if (!normalized) {
            result.errorMessage = QStringLiteral("传统分数归一化区间无效。");
            return result;
        }
    }

    if (mode != feature::FeatureMode::TraditionalOnly) {
        if (firstDeep == nullptr || secondDeep == nullptr) {
            result.errorMessage = QStringLiteral(
                "当前模式需要深度特征，但至少一个模板没有兼容深度段。");
            return result;
        }
        result.deep = compare(*firstDeep, *secondDeep, DistanceMetric::Cosine);
        if (!result.deep.valid) {
            result.errorMessage = QStringLiteral("深度特征比较失败：%1")
                                      .arg(result.deep.errorMessage);
            return result;
        }
        result.normalizedDeepScore = normalizeScore(
            result.deep.similarity,
            options.deepScoreMinimum,
            options.deepScoreMaximum,
            &normalized);
        if (!normalized) {
            result.errorMessage = QStringLiteral("深度分数归一化区间无效。");
            return result;
        }
    }

    switch (mode) {
    case feature::FeatureMode::TraditionalOnly:
        result.finalScore = result.normalizedTraditionalScore;
        break;
    case feature::FeatureMode::DeepOnly:
        result.finalScore = result.normalizedDeepScore;
        break;
    case feature::FeatureMode::Fused: {
        const double weightSum = options.traditionalWeight + options.deepWeight;
        if (!std::isfinite(weightSum) || options.traditionalWeight < 0.0 ||
            options.deepWeight < 0.0 || weightSum <= 1.0e-12) {
            result.errorMessage = QStringLiteral("传统/深度融合权重必须非负且总和大于零。");
            return result;
        }
        result.finalScore =
            (options.traditionalWeight * result.normalizedTraditionalScore +
             options.deepWeight * result.normalizedDeepScore) / weightSum;
        break;
    }
    }
    if (!std::isfinite(result.finalScore)) {
        result.errorMessage = QStringLiteral("融合产生非有限分数。");
        return result;
    }
    result.finalScore = clampScore(result.finalScore);
    result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    return result;
}

}  // namespace palmprint::matching
