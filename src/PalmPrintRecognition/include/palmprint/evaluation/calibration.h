#pragma once

#include "palmprint/feature/deep_embedding.h"
#include "palmprint/matching/feature_matcher.h"

#include <QString>

namespace palmprint::evaluation {

struct CalibrationConfig {
    int schemaVersion = 0;
    QString configVersion;
    QString generatedAtUtc;
    QString datasetId;
    QString datasetSplitHash;
    QString evidenceKind;
    bool calibrated = false;
    feature::FeatureMode mode = feature::FeatureMode::TraditionalOnly;
    QString modelId;
    QString modelVersion;
    QString modelSha256;
    matching::MatchingOptions matching;
    double verificationThreshold = 0.72;
    double identificationThreshold = 0.72;
    double unknownRejectionThreshold = 0.72;
};

struct CalibrationStatus {
    bool valid = false;
    bool bindingMatches = false;
    bool safeFallbackUsed = false;
    QString path;
    QString message;
    CalibrationConfig config;
};

class CalibrationLoader final {
public:
    static CalibrationStatus load(const QString& path,
                                  feature::FeatureMode requestedMode,
                                  const QString& modelId,
                                  const QString& modelVersion,
                                  const QString& modelSha256,
                                  bool allowSafeTraditionalFallback);
};

}  // namespace palmprint::evaluation
