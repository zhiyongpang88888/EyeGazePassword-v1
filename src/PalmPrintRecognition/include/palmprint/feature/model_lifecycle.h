#pragma once

#include "palmprint/feature/deep_embedding.h"

#include <QJsonObject>
#include <QString>

namespace palmprint::feature {

enum class ModelLifecycleState {
    SafeDisabled,
    ManifestMissing,
    ManifestInvalid,
    NoActiveModel,
    AssetMissing,
    HashMismatch,
    ContractMismatch,
    BackendLoadFailed,
    Ready
};

QString modelLifecycleStateKey(ModelLifecycleState state);

struct ModelManifest {
    int schemaVersion = 0;
    QString release;
    bool hasActiveModel = false;
    QString modelId;
    QString modelVersion;
    QString sourceUrl;
    QString licenseSpdx;
    QString licenseUrl;
    QString trainingDataLicense;
    QString conversionProcess;
    QString sha256;
    QString assetRelativePath;
    QString inputContract;
    QString outputContract;
    DeepFeatureOptions deepOptions;
};

struct ModelLifecycleStatus {
    ModelLifecycleState state = ModelLifecycleState::SafeDisabled;
    QString manifestPath;
    QString message;
    ModelManifest manifest;

    [[nodiscard]] bool ready() const noexcept {
        return state == ModelLifecycleState::Ready;
    }
};

class ModelManifestLoader final {
public:
    static ModelLifecycleStatus loadAndValidate(const QString& manifestPath,
                                                const QString& assetsRoot,
                                                FeatureMode requestedMode);
};

}  // namespace palmprint::feature
