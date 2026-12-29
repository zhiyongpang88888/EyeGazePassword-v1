#include "palmprint/evaluation/calibration.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <cmath>

namespace palmprint::evaluation {
namespace {

bool finiteRange(double minimum, double maximum) {
    return std::isfinite(minimum) && std::isfinite(maximum) && maximum > minimum;
}

bool probability(double value) {
    return std::isfinite(value) && value >= 0.0 && value <= 1.0;
}

CalibrationStatus fallback(CalibrationStatus status, const QString& reason,
                           bool allowFallback, feature::FeatureMode mode) {
    status.message = reason;
    if (allowFallback && mode == feature::FeatureMode::TraditionalOnly) {
        status.safeFallbackUsed = true;
        status.bindingMatches = true;
        status.message += QStringLiteral(" 已显式切回内置 traditional-only 工程默认值。");
    }
    return status;
}

}  // namespace

CalibrationStatus CalibrationLoader::load(
    const QString& path, feature::FeatureMode requestedMode,
    const QString& modelId, const QString& modelVersion, const QString& modelSha256,
    bool allowSafeTraditionalFallback) {
    CalibrationStatus status;
    status.path = path;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fallback(status, QStringLiteral("校准配置不存在或不可读：%1").arg(path),
                        allowSafeTraditionalFallback, requestedMode);
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fallback(status, QStringLiteral("校准配置 JSON 损坏：%1")
                                    .arg(parseError.errorString()),
                        allowSafeTraditionalFallback, requestedMode);
    }
    const QJsonObject root = document.object();
    auto& config = status.config;
    config.schemaVersion = root.value(QStringLiteral("schema_version")).toInt();
    config.configVersion = root.value(QStringLiteral("config_version")).toString().trimmed();
    config.generatedAtUtc = root.value(QStringLiteral("generated_at_utc")).toString().trimmed();
    config.datasetId = root.value(QStringLiteral("dataset_id")).toString().trimmed();
    config.datasetSplitHash = root.value(QStringLiteral("dataset_split_sha256")).toString().trimmed();
    config.evidenceKind = root.value(QStringLiteral("evidence_kind")).toString().trimmed();
    config.calibrated = root.value(QStringLiteral("calibrated")).toBool(false);
    bool modeOk = false;
    config.mode = feature::featureModeFromKey(
        root.value(QStringLiteral("mode")).toString(), &modeOk);
    const QJsonObject binding = root.value(QStringLiteral("model_binding")).toObject();
    config.modelId = binding.value(QStringLiteral("model_id")).toString().trimmed();
    config.modelVersion = binding.value(QStringLiteral("model_version")).toString().trimmed();
    config.modelSha256 = binding.value(QStringLiteral("model_sha256")).toString().trimmed().toLower();
    const QJsonObject normalization = root.value(QStringLiteral("normalization")).toObject();
    config.matching.traditionalScoreMinimum = normalization.value(QStringLiteral("traditional_minimum")).toDouble();
    config.matching.traditionalScoreMaximum = normalization.value(QStringLiteral("traditional_maximum")).toDouble();
    config.matching.deepScoreMinimum = normalization.value(QStringLiteral("deep_minimum")).toDouble();
    config.matching.deepScoreMaximum = normalization.value(QStringLiteral("deep_maximum")).toDouble();
    const QJsonObject weights = root.value(QStringLiteral("weights")).toObject();
    config.matching.lbpWeight = weights.value(QStringLiteral("lbp")).toDouble();
    config.matching.gaborWeight = weights.value(QStringLiteral("gabor")).toDouble();
    config.matching.hogWeight = weights.value(QStringLiteral("hog")).toDouble();
    config.matching.traditionalWeight = weights.value(QStringLiteral("traditional")).toDouble();
    config.matching.deepWeight = weights.value(QStringLiteral("deep")).toDouble();
    const QJsonObject thresholds = root.value(QStringLiteral("thresholds")).toObject();
    config.verificationThreshold = thresholds.value(QStringLiteral("verification")).toDouble(-1.0);
    config.identificationThreshold = thresholds.value(QStringLiteral("identification")).toDouble(-1.0);
    config.unknownRejectionThreshold = thresholds.value(QStringLiteral("unknown_rejection")).toDouble(-1.0);
    const QRegularExpression hashPattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
    const bool commonValid = config.schemaVersion == 1 && !config.configVersion.isEmpty() &&
        !config.generatedAtUtc.isEmpty() && !config.datasetId.isEmpty() &&
        hashPattern.match(config.datasetSplitHash).hasMatch() && !config.evidenceKind.isEmpty() &&
        modeOk && finiteRange(config.matching.traditionalScoreMinimum,
                              config.matching.traditionalScoreMaximum) &&
        finiteRange(config.matching.deepScoreMinimum, config.matching.deepScoreMaximum) &&
        config.matching.lbpWeight >= 0.0 && config.matching.gaborWeight >= 0.0 &&
        config.matching.hogWeight >= 0.0 && config.matching.traditionalWeight >= 0.0 &&
        config.matching.deepWeight >= 0.0 &&
        config.matching.lbpWeight + config.matching.gaborWeight + config.matching.hogWeight > 0.0 &&
        config.matching.traditionalWeight + config.matching.deepWeight > 0.0 &&
        probability(config.verificationThreshold) && probability(config.identificationThreshold) &&
        probability(config.unknownRejectionThreshold);
    if (!commonValid) {
        return fallback(status, QStringLiteral("校准配置缺少必需字段或含非法范围/权重/阈值。"),
                        allowSafeTraditionalFallback, requestedMode);
    }
    if (config.mode != requestedMode) {
        return fallback(status, QStringLiteral("校准模式与请求特征模式不匹配。"),
                        allowSafeTraditionalFallback, requestedMode);
    }
    const bool modeWeightsValid =
        (requestedMode == feature::FeatureMode::TraditionalOnly &&
         config.matching.traditionalWeight > 0.0) ||
        (requestedMode == feature::FeatureMode::DeepOnly && config.matching.deepWeight > 0.0) ||
        (requestedMode == feature::FeatureMode::Fused &&
         config.matching.traditionalWeight > 0.0 && config.matching.deepWeight > 0.0);
    if (!modeWeightsValid) {
        return fallback(status, QStringLiteral("校准融合权重与请求特征模式不兼容。"),
                        allowSafeTraditionalFallback, requestedMode);
    }
    if (requestedMode != feature::FeatureMode::TraditionalOnly) {
        const bool bindingValid = !config.modelId.isEmpty() && !config.modelVersion.isEmpty() &&
            hashPattern.match(config.modelSha256).hasMatch() &&
            config.modelId == modelId && config.modelVersion == modelVersion &&
            config.modelSha256.compare(modelSha256, Qt::CaseInsensitive) == 0;
        if (!bindingValid) {
            return fallback(status, QStringLiteral("校准配置与模型 ID/版本/SHA-256 绑定不匹配。"),
                            false, requestedMode);
        }
    }
    status.valid = true;
    status.bindingMatches = true;
    status.message = config.calibrated
                         ? QStringLiteral("校准配置已验证并绑定。")
                         : QStringLiteral("配置结构与绑定有效，但仅为未标定工程默认值。 ");
    return status;
}

}  // namespace palmprint::evaluation
