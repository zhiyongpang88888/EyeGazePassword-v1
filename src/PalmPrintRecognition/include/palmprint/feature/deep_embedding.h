#pragma once

#include "palmprint/feature/traditional_features.h"

#include <QString>

#include <opencv2/core/mat.hpp>
#include <opencv2/dnn/dnn.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace palmprint::feature {

enum class FeatureMode {
    TraditionalOnly = 0,
    DeepOnly = 1,
    Fused = 2
};

QString featureModeKey(FeatureMode mode);
QString featureModeDisplayName(FeatureMode mode);
FeatureMode featureModeFromKey(const QString& key, bool* ok = nullptr);

struct DeepFeatureOptions {
    QString backendKey = QStringLiteral("opencv_dnn_onnx_cpu");
    QString modelPath;
    QString modelId = QStringLiteral("unconfigured");
    QString modelVersion = QStringLiteral("unconfigured");
    QString expectedSha256;
    int inputWidth = 128;
    int inputHeight = 128;
    int inputChannels = 1;
    int outputDimension = 2048;
    double inputScale = 1.0 / 255.0;
};

struct DeepBackendOutput {
    std::vector<float> values;
    std::vector<std::int64_t> shape;
    double elapsedMilliseconds = 0.0;
    QString errorMessage;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && !values.empty() && !shape.empty();
    }
};

class IDeepEmbeddingBackend {
public:
    virtual ~IDeepEmbeddingBackend() = default;
    virtual bool initialize(const QString& modelPath, QString* errorMessage) = 0;
    [[nodiscard]] virtual DeepBackendOutput infer(
        const std::vector<float>& nchwInput,
        const std::vector<std::int64_t>& inputShape) = 0;
    [[nodiscard]] virtual QString backendName() const = 0;
};

class OpenCvDnnOnnxEmbeddingBackend final : public IDeepEmbeddingBackend {
public:
    bool initialize(const QString& modelPath, QString* errorMessage) override;
    [[nodiscard]] DeepBackendOutput infer(
        const std::vector<float>& nchwInput,
        const std::vector<std::int64_t>& inputShape) override;
    [[nodiscard]] QString backendName() const override;

private:
    cv::dnn::Net net_;
};

struct DeepEmbeddingStatus {
    bool ready = false;
    QString backendName;
    QString modelId;
    QString modelVersion;
    QString modelPath;
    QString actualSha256;
    QString errorMessage;
};

struct DeepEmbeddingResult {
    FeatureVector embedding;
    std::vector<std::int64_t> outputShape;
    QString modelId;
    QString modelVersion;
    QString modelSha256;
    QString errorMessage;
    double preprocessMilliseconds = 0.0;
    double inferenceMilliseconds = 0.0;
    double elapsedMilliseconds = 0.0;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && embedding.type == QStringLiteral("deep") &&
               !embedding.values.empty() && embedding.finite();
    }
};

class DeepEmbeddingExtractor final {
public:
    static constexpr int AlgorithmVersion = 1;

    explicit DeepEmbeddingExtractor(
        DeepFeatureOptions options,
        std::shared_ptr<IDeepEmbeddingBackend> backend = {});

    bool initialize();
    [[nodiscard]] DeepEmbeddingResult extract(const cv::Mat& roi) const;
    [[nodiscard]] const DeepEmbeddingStatus& status() const noexcept;
    [[nodiscard]] const DeepFeatureOptions& options() const noexcept;

    static QString sha256File(const QString& path, QString* errorMessage = nullptr);

private:
    DeepFeatureOptions options_;
    std::shared_ptr<IDeepEmbeddingBackend> backend_;
    DeepEmbeddingStatus status_;
};

}  // namespace palmprint::feature
