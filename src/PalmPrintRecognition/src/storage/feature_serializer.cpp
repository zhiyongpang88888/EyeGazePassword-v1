#include "palmprint/storage/feature_serializer.h"

#include <QBuffer>
#include <QDataStream>

#include <cmath>
#include <limits>
#include <utility>

namespace palmprint::storage {
namespace {

constexpr quint32 MagicV1 = 0x50504631U;
constexpr quint32 MagicV2 = 0x50504632U;
constexpr quint32 MaximumDimension = 1000000U;

void writeVector(QDataStream& stream, const feature::FeatureVector& vector) {
    stream << vector.type << static_cast<qint32>(vector.algorithmVersion)
           << static_cast<quint32>(vector.values.size());
    for (float value : vector.values) stream << value;
}

bool readVector(QDataStream& stream, feature::FeatureVector& vector, QString& error) {
    qint32 algorithmVersion = 0;
    quint32 dimension = 0;
    stream >> vector.type >> algorithmVersion >> dimension;
    if (stream.status() != QDataStream::Ok || algorithmVersion <= 0 ||
        dimension == 0 || dimension > MaximumDimension) {
        error = QStringLiteral("模板特征头损坏或维度越界。");
        return false;
    }
    vector.algorithmVersion = algorithmVersion;
    vector.values.resize(dimension);
    for (float& value : vector.values) {
        stream >> value;
        if (stream.status() != QDataStream::Ok || !std::isfinite(value)) {
            error = QStringLiteral("模板特征数据截断或包含 NaN/Inf。");
            return false;
        }
    }
    return true;
}

bool validTraditional(const feature::TraditionalFeatureSet& features) {
    return features.ok() && features.lbp.finite() && features.gabor.finite() &&
           features.hog.finite();
}

}  // namespace

QByteArray FeatureSerializer::serialize(const feature::TraditionalFeatureSet& features,
                                        int pipelineAlgorithmVersion,
                                        QString* errorMessage) {
    if (!validTraditional(features) || pipelineAlgorithmVersion <= 0) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("无法序列化无效、空或包含非有限数值的特征。");
        }
        return {};
    }
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    stream << MagicV1 << static_cast<quint16>(LegacyFormatVersion)
           << static_cast<qint32>(pipelineAlgorithmVersion);
    writeVector(stream, features.lbp);
    writeVector(stream, features.gabor);
    writeVector(stream, features.hog);
    if (stream.status() != QDataStream::Ok) {
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("特征序列化写入失败。");
        return {};
    }
    return data;
}

QByteArray FeatureSerializer::serializeV2(
    const feature::TraditionalFeatureSet& features,
    const std::optional<feature::FeatureVector>& deep,
    feature::FeatureMode mode,
    const QString& modelId,
    const QString& modelVersion,
    const QString& modelSha256,
    int pipelineAlgorithmVersion,
    QString* errorMessage) {
    const bool needsDeep = mode != feature::FeatureMode::TraditionalOnly;
    const bool validDeep = deep.has_value() && deep->type == QStringLiteral("deep") &&
                           !deep->values.empty() && deep->finite();
    if (!validTraditional(features) || pipelineAlgorithmVersion <= 0 ||
        (needsDeep && !validDeep) || (deep.has_value() && !validDeep)) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("无法序列化无效 PPF2 特征或当前模式缺少深度段。");
        }
        return {};
    }
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    stream << MagicV2 << static_cast<quint16>(FormatVersion)
           << static_cast<qint32>(pipelineAlgorithmVersion)
           << static_cast<qint32>(mode)
           << modelId << modelVersion << modelSha256
           << static_cast<quint8>(deep.has_value() ? 1 : 0);
    writeVector(stream, features.lbp);
    writeVector(stream, features.gabor);
    writeVector(stream, features.hog);
    if (deep.has_value()) writeVector(stream, *deep);
    if (stream.status() != QDataStream::Ok) {
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("PPF2 特征序列化写入失败。");
        return {};
    }
    return data;
}

FeatureDeserializationResult FeatureSerializer::deserialize(const QByteArray& data) {
    FeatureDeserializationResult result;
    QBuffer buffer;
    buffer.setData(data);
    if (!buffer.open(QIODevice::ReadOnly)) {
        result.errorMessage = QStringLiteral("无法读取模板特征 BLOB。");
        return result;
    }
    QDataStream stream(&buffer);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 magic = 0;
    quint16 formatVersion = 0;
    qint32 pipelineVersion = 0;
    stream >> magic >> formatVersion >> pipelineVersion;
    const bool isV1 = magic == MagicV1;
    const bool isV2 = magic == MagicV2;
    if ((!isV1 && !isV2) || pipelineVersion <= 0 ||
        (isV1 && formatVersion != LegacyFormatVersion) ||
        (isV2 && formatVersion != FormatVersion)) {
        result.errorMessage = QStringLiteral("模板特征格式或算法管线版本头不兼容。");
        return result;
    }
    result.pipelineAlgorithmVersion = pipelineVersion;
    result.formatVersion = formatVersion;
    quint8 hasDeep = 0;
    if (isV2) {
        qint32 rawMode = 0;
        stream >> rawMode >> result.modelId >> result.modelVersion >> result.modelSha256 >> hasDeep;
        if (stream.status() != QDataStream::Ok || rawMode < 0 || rawMode > 2 || hasDeep > 1) {
            result.errorMessage = QStringLiteral("PPF2 模式或模型元数据损坏。");
            return result;
        }
        result.mode = static_cast<feature::FeatureMode>(rawMode);
    }
    if (!readVector(stream, result.features.lbp, result.errorMessage) ||
        !readVector(stream, result.features.gabor, result.errorMessage) ||
        !readVector(stream, result.features.hog, result.errorMessage)) return result;
    if (result.features.lbp.type != QStringLiteral("lbp") ||
        result.features.gabor.type != QStringLiteral("gabor") ||
        result.features.hog.type != QStringLiteral("hog")) {
        result.errorMessage = QStringLiteral("模板特征类型顺序不兼容。");
        return result;
    }
    if (isV2 && hasDeep != 0) {
        feature::FeatureVector deep;
        if (!readVector(stream, deep, result.errorMessage)) return result;
        if (deep.type != QStringLiteral("deep")) {
            result.errorMessage = QStringLiteral("PPF2 深度特征类型不兼容。");
            return result;
        }
        result.deep = std::move(deep);
    }
    if (isV2 && result.mode != feature::FeatureMode::TraditionalOnly &&
        !result.deep.has_value()) {
        result.errorMessage = QStringLiteral("PPF2 当前模式声明需要深度段，但数据缺失。");
        return result;
    }
    if (!buffer.atEnd()) {
        result.errorMessage = QStringLiteral("模板特征 BLOB 含有未识别的尾部数据。");
        return result;
    }
    return result;
}

int FeatureSerializer::totalDimension(const feature::TraditionalFeatureSet& features) noexcept {
    const std::size_t total = features.lbp.values.size() + features.gabor.values.size() +
                              features.hog.values.size();
    return total > static_cast<std::size_t>(std::numeric_limits<int>::max())
               ? -1 : static_cast<int>(total);
}

int FeatureSerializer::totalDimension(const FeatureDeserializationResult& features) noexcept {
    const int traditional = totalDimension(features.features);
    if (traditional < 0) return -1;
    const std::size_t deep = features.deep.has_value() ? features.deep->values.size() : 0U;
    const std::size_t total = static_cast<std::size_t>(traditional) + deep;
    return total > static_cast<std::size_t>(std::numeric_limits<int>::max())
               ? -1 : static_cast<int>(total);
}

}  // namespace palmprint::storage
