#pragma once

#include "palmprint/feature/deep_embedding.h"
#include "palmprint/feature/traditional_features.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace palmprint::storage {

struct FeatureDeserializationResult {
    feature::TraditionalFeatureSet features;
    std::optional<feature::FeatureVector> deep;
    feature::FeatureMode mode = feature::FeatureMode::TraditionalOnly;
    QString modelId;
    QString modelVersion;
    QString modelSha256;
    int pipelineAlgorithmVersion = 0;
    int formatVersion = 0;
    QString errorMessage;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && features.ok() &&
               (mode == feature::FeatureMode::TraditionalOnly || deep.has_value());
    }
};

class FeatureSerializer final {
public:
    static constexpr int FormatVersion = 2;
    static constexpr int LegacyFormatVersion = 1;

    static QByteArray serialize(const feature::TraditionalFeatureSet& features,
                                int pipelineAlgorithmVersion,
                                QString* errorMessage = nullptr);
    static QByteArray serializeV2(
        const feature::TraditionalFeatureSet& features,
        const std::optional<feature::FeatureVector>& deep,
        feature::FeatureMode mode,
        const QString& modelId,
        const QString& modelVersion,
        const QString& modelSha256,
        int pipelineAlgorithmVersion,
        QString* errorMessage = nullptr);
    static FeatureDeserializationResult deserialize(const QByteArray& data);
    static int totalDimension(const feature::TraditionalFeatureSet& features) noexcept;
    static int totalDimension(const FeatureDeserializationResult& features) noexcept;
};

}  // namespace palmprint::storage
