#include "palmprint/feature/model_lifecycle.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

namespace palmprint::feature {
namespace {

bool requiredText(const QJsonObject& object, const char* key, QString* value) {
    const QJsonValue item = object.value(QLatin1String(key));
    if (!item.isString() || item.toString().trimmed().isEmpty()) return false;
    *value = item.toString().trimmed();
    return true;
}

ModelLifecycleStatus fail(ModelLifecycleStatus status, ModelLifecycleState state,
                          const QString& message) {
    status.state = state;
    status.message = message;
    return status;
}

}  // namespace

QString modelLifecycleStateKey(ModelLifecycleState state) {
    switch (state) {
    case ModelLifecycleState::SafeDisabled: return QStringLiteral("safe-disabled");
    case ModelLifecycleState::ManifestMissing: return QStringLiteral("manifest-missing");
    case ModelLifecycleState::ManifestInvalid: return QStringLiteral("manifest-invalid");
    case ModelLifecycleState::NoActiveModel: return QStringLiteral("no-active-model");
    case ModelLifecycleState::AssetMissing: return QStringLiteral("asset-missing");
    case ModelLifecycleState::HashMismatch: return QStringLiteral("hash-mismatch");
    case ModelLifecycleState::ContractMismatch: return QStringLiteral("contract-mismatch");
    case ModelLifecycleState::BackendLoadFailed: return QStringLiteral("backend-load-failed");
    case ModelLifecycleState::Ready: return QStringLiteral("ready");
    }
    return QStringLiteral("invalid");
}

ModelLifecycleStatus ModelManifestLoader::loadAndValidate(
    const QString& manifestPath, const QString& assetsRoot, FeatureMode requestedMode) {
    ModelLifecycleStatus status;
    status.manifestPath = manifestPath;
    if (requestedMode == FeatureMode::TraditionalOnly) {
        status.state = ModelLifecycleState::SafeDisabled;
        status.message = QStringLiteral("traditional-only 安全模式：深度模型未启用。");
    }
    QFile file(manifestPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return requestedMode == FeatureMode::TraditionalOnly
                   ? status
                   : fail(status, ModelLifecycleState::ManifestMissing,
                          QStringLiteral("模型清单不存在或不可读：%1").arg(manifestPath));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("模型清单 JSON 损坏：%1").arg(parseError.errorString()));
    }
    const QJsonObject root = document.object();
    status.manifest.schemaVersion = root.value(QStringLiteral("schema_version")).toInt();
    status.manifest.release = root.value(QStringLiteral("release")).toString();
    if (status.manifest.schemaVersion != 1 || status.manifest.release.trimmed().isEmpty() ||
        !root.contains(QStringLiteral("active_model"))) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("模型清单缺少受支持的 schema/release/active_model 字段。"));
    }
    if (root.value(QStringLiteral("active_model")).isNull()) {
        status.state = requestedMode == FeatureMode::TraditionalOnly
                           ? ModelLifecycleState::SafeDisabled
                           : ModelLifecycleState::NoActiveModel;
        status.message = requestedMode == FeatureMode::TraditionalOnly
                             ? QStringLiteral("清单没有激活模型；traditional-only 保持安全默认。")
                             : QStringLiteral("deep-only/fused 已请求，但清单没有合法激活模型。");
        return status;
    }
    if (!root.value(QStringLiteral("active_model")).isObject()) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("active_model 必须是对象或 null。"));
    }
    const QJsonObject model = root.value(QStringLiteral("active_model")).toObject();
    status.manifest.hasActiveModel = true;
    if (!requiredText(model, "model_id", &status.manifest.modelId) ||
        !requiredText(model, "model_version", &status.manifest.modelVersion) ||
        !requiredText(model, "source_url", &status.manifest.sourceUrl) ||
        !requiredText(model, "license_spdx", &status.manifest.licenseSpdx) ||
        !requiredText(model, "license_url", &status.manifest.licenseUrl) ||
        !requiredText(model, "training_data_license", &status.manifest.trainingDataLicense) ||
        !requiredText(model, "conversion_process", &status.manifest.conversionProcess) ||
        !requiredText(model, "sha256", &status.manifest.sha256) ||
        !requiredText(model, "asset_relative_path", &status.manifest.assetRelativePath) ||
        !requiredText(model, "input_contract", &status.manifest.inputContract) ||
        !requiredText(model, "output_contract", &status.manifest.outputContract)) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("激活模型缺少来源、许可、训练数据许可、转换、hash 或契约字段。"));
    }
    const QUrl sourceUrl(status.manifest.sourceUrl);
    const QUrl licenseUrl(status.manifest.licenseUrl);
    if (!sourceUrl.isValid() || sourceUrl.scheme() != QStringLiteral("https") ||
        !licenseUrl.isValid() || licenseUrl.scheme() != QStringLiteral("https")) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("模型来源和许可证地址必须是有效 HTTPS URL。"));
    }
    const QRegularExpression hashPattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
    if (!hashPattern.match(status.manifest.sha256).hasMatch()) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("激活模型 SHA-256 必须是 64 位十六进制。"));
    }
    const QString relativeAssetPath = QDir::fromNativeSeparators(
        QDir::cleanPath(status.manifest.assetRelativePath));
    if (QDir::isAbsolutePath(relativeAssetPath) || relativeAssetPath == QStringLiteral("..") ||
        relativeAssetPath.startsWith(QStringLiteral("../"))) {
        return fail(status, ModelLifecycleState::ManifestInvalid,
                    QStringLiteral("模型资产路径必须留在 PalmPrintAssets 内且使用相对路径。"));
    }
    status.manifest.assetRelativePath = relativeAssetPath;
    const QJsonObject io = model.value(QStringLiteral("io")).toObject();
    status.manifest.deepOptions.backendKey = model.value(QStringLiteral("backend")).toString();
    status.manifest.deepOptions.modelId = status.manifest.modelId;
    status.manifest.deepOptions.modelVersion = status.manifest.modelVersion;
    status.manifest.deepOptions.expectedSha256 = status.manifest.sha256.toLower();
    status.manifest.deepOptions.modelPath = QDir(assetsRoot).filePath(status.manifest.assetRelativePath);
    status.manifest.deepOptions.inputWidth = io.value(QStringLiteral("input_width")).toInt();
    status.manifest.deepOptions.inputHeight = io.value(QStringLiteral("input_height")).toInt();
    status.manifest.deepOptions.inputChannels = io.value(QStringLiteral("input_channels")).toInt();
    status.manifest.deepOptions.inputScale = io.value(QStringLiteral("input_scale")).toDouble();
    status.manifest.deepOptions.outputDimension = io.value(QStringLiteral("output_dimension")).toInt();
    if (status.manifest.deepOptions.backendKey != QStringLiteral("opencv_dnn_onnx_cpu") ||
        status.manifest.deepOptions.inputWidth <= 0 ||
        status.manifest.deepOptions.inputHeight <= 0 ||
        status.manifest.deepOptions.inputChannels != 1 ||
        status.manifest.deepOptions.inputScale <= 0.0 ||
        status.manifest.deepOptions.outputDimension <= 0) {
        return fail(status, ModelLifecycleState::ContractMismatch,
                    QStringLiteral("激活模型后端或 I/O 契约与本程序不兼容。"));
    }
    const QFileInfo asset(status.manifest.deepOptions.modelPath);
    if (!asset.exists() || !asset.isFile()) {
        return fail(status, ModelLifecycleState::AssetMissing,
                    QStringLiteral("清单已激活模型，但 Git 外权重不存在。"));
    }
    QString hashError;
    const QString actual = DeepEmbeddingExtractor::sha256File(
        status.manifest.deepOptions.modelPath, &hashError);
    if (actual.isEmpty() || actual.compare(status.manifest.sha256, Qt::CaseInsensitive) != 0) {
        return fail(status, ModelLifecycleState::HashMismatch,
                    actual.isEmpty() ? hashError
                                     : QStringLiteral("模型 SHA-256 与清单绑定不一致。"));
    }
    status.state = requestedMode == FeatureMode::TraditionalOnly
                       ? ModelLifecycleState::SafeDisabled
                       : ModelLifecycleState::Ready;
    status.message = requestedMode == FeatureMode::TraditionalOnly
                         ? QStringLiteral("模型清单已验证，但当前显式使用 traditional-only。")
                         : QStringLiteral("模型清单、许可字段、契约和 SHA-256 已验证。");
    return status;
}

}  // namespace palmprint::feature
