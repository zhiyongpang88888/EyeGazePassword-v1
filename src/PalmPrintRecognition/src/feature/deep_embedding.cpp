#include "palmprint/feature/deep_embedding.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <numeric>

namespace palmprint::feature {
namespace {

QString normalizedHash(QString value) {
    return value.trimmed().toLower();
}

bool validOptions(const DeepFeatureOptions& options, QString* errorMessage) {
    if (options.inputWidth <= 0 || options.inputHeight <= 0 ||
        options.inputChannels != 1 || options.outputDimension <= 0 ||
        !std::isfinite(options.inputScale) || options.inputScale <= 0.0) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "深度模型输入/输出配置无效；当前后端仅支持 1 通道灰度 NCHW 输入。");
        }
        return false;
    }
    return true;
}

}  // namespace

QString featureModeKey(FeatureMode mode) {
    switch (mode) {
    case FeatureMode::TraditionalOnly: return QStringLiteral("traditional-only");
    case FeatureMode::DeepOnly: return QStringLiteral("deep-only");
    case FeatureMode::Fused: return QStringLiteral("fused");
    }
    return QStringLiteral("invalid");
}

QString featureModeDisplayName(FeatureMode mode) {
    switch (mode) {
    case FeatureMode::TraditionalOnly: return QStringLiteral("仅传统特征");
    case FeatureMode::DeepOnly: return QStringLiteral("仅深度特征");
    case FeatureMode::Fused: return QStringLiteral("传统 + 深度融合");
    }
    return QStringLiteral("无效模式");
}

FeatureMode featureModeFromKey(const QString& key, bool* ok) {
    const QString normalized = key.trimmed().toLower();
    if (ok != nullptr) *ok = true;
    if (normalized == QStringLiteral("traditional-only")) return FeatureMode::TraditionalOnly;
    if (normalized == QStringLiteral("deep-only")) return FeatureMode::DeepOnly;
    if (normalized == QStringLiteral("fused")) return FeatureMode::Fused;
    if (ok != nullptr) *ok = false;
    return FeatureMode::TraditionalOnly;
}

bool OpenCvDnnOnnxEmbeddingBackend::initialize(const QString& modelPath,
                                               QString* errorMessage) {
    try {
        net_ = cv::dnn::readNetFromONNX(modelPath.toStdString());
        if (net_.empty()) {
            if (errorMessage != nullptr) *errorMessage = QStringLiteral("OpenCV DNN 返回空 ONNX 网络。");
            return false;
        }
        net_.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
        net_.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
        return true;
    } catch (const cv::Exception& exception) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("ONNX 模型加载失败：%1")
                                .arg(QString::fromUtf8(exception.what()));
        }
        return false;
    }
}

DeepBackendOutput OpenCvDnnOnnxEmbeddingBackend::infer(
    const std::vector<float>& nchwInput,
    const std::vector<std::int64_t>& inputShape) {
    DeepBackendOutput result;
    if (net_.empty()) {
        result.errorMessage = QStringLiteral("ONNX 后端尚未成功初始化。");
        return result;
    }
    if (inputShape.size() != 4 || inputShape[0] != 1 || inputShape[1] != 1 ||
        inputShape[2] <= 0 || inputShape[3] <= 0) {
        result.errorMessage = QStringLiteral("ONNX 输入形状必须为 [1,1,H,W]。");
        return result;
    }
    const std::size_t expected = static_cast<std::size_t>(inputShape[0] * inputShape[1] *
                                                          inputShape[2] * inputShape[3]);
    if (nchwInput.size() != expected) {
        result.errorMessage = QStringLiteral("ONNX 输入张量元素数与形状不一致。");
        return result;
    }
    try {
        const auto start = std::chrono::steady_clock::now();
        const int sizes[] = {1, 1, static_cast<int>(inputShape[2]),
                             static_cast<int>(inputShape[3])};
        cv::Mat blob(4, sizes, CV_32F, const_cast<float*>(nchwInput.data()));
        net_.setInput(blob);
        cv::Mat output = net_.forward();
        result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (output.empty() || output.depth() != CV_32F || !output.isContinuous()) {
            result.errorMessage = QStringLiteral("ONNX 输出为空、不是 float32 或不是连续内存。");
            return result;
        }
        result.shape.reserve(static_cast<std::size_t>(output.dims));
        for (int index = 0; index < output.dims; ++index) result.shape.push_back(output.size[index]);
        result.values.assign(output.ptr<float>(), output.ptr<float>() + output.total());
        return result;
    } catch (const cv::Exception& exception) {
        result.errorMessage = QStringLiteral("ONNX 推理失败：%1")
                                  .arg(QString::fromUtf8(exception.what()));
        return result;
    }
}

QString OpenCvDnnOnnxEmbeddingBackend::backendName() const {
    return QStringLiteral("OpenCV 5 DNN ONNX / CPU");
}

DeepEmbeddingExtractor::DeepEmbeddingExtractor(
    DeepFeatureOptions options,
    std::shared_ptr<IDeepEmbeddingBackend> backend)
    : options_(std::move(options)),
      backend_(backend ? std::move(backend)
                       : std::make_shared<OpenCvDnnOnnxEmbeddingBackend>()) {
    status_.backendName = backend_->backendName();
    status_.modelId = options_.modelId;
    status_.modelVersion = options_.modelVersion;
    status_.modelPath = options_.modelPath;
}

bool DeepEmbeddingExtractor::initialize() {
    status_.ready = false;
    status_.errorMessage.clear();
    QString error;
    if (!validOptions(options_, &error)) {
        status_.errorMessage = error;
        return false;
    }
    const QFileInfo modelInfo(options_.modelPath);
    if (!modelInfo.exists() || !modelInfo.isFile()) {
        status_.errorMessage = QStringLiteral("深度 ONNX 模型不存在：%1").arg(options_.modelPath);
        return false;
    }
    status_.actualSha256 = sha256File(options_.modelPath, &error);
    if (status_.actualSha256.isEmpty()) {
        status_.errorMessage = error;
        return false;
    }
    if (!options_.expectedSha256.trimmed().isEmpty() &&
        normalizedHash(options_.expectedSha256) != normalizedHash(status_.actualSha256)) {
        status_.errorMessage = QStringLiteral("深度模型 SHA-256 不匹配：期望 %1，实际 %2。")
                                   .arg(options_.expectedSha256, status_.actualSha256);
        return false;
    }
    if (!backend_->initialize(options_.modelPath, &error)) {
        status_.errorMessage = error;
        return false;
    }
    status_.ready = true;
    return true;
}

DeepEmbeddingResult DeepEmbeddingExtractor::extract(const cv::Mat& roi) const {
    const auto totalStart = std::chrono::steady_clock::now();
    DeepEmbeddingResult result;
    result.modelId = options_.modelId;
    result.modelVersion = options_.modelVersion;
    result.modelSha256 = status_.actualSha256;
    result.embedding.type = QStringLiteral("deep");
    result.embedding.algorithmVersion = AlgorithmVersion;
    if (!status_.ready) {
        result.errorMessage = QStringLiteral("深度模型未就绪：%1").arg(status_.errorMessage);
        return result;
    }
    if (roi.empty() || roi.depth() != CV_8U ||
        (roi.channels() != 1 && roi.channels() != 3 && roi.channels() != 4)) {
        result.errorMessage = QStringLiteral("深度特征输入必须是非空 8 位灰度/BGR/BGRA ROI。");
        return result;
    }
    const auto preprocessStart = std::chrono::steady_clock::now();
    cv::Mat gray;
    if (roi.channels() == 1) gray = roi;
    else if (roi.channels() == 3) cv::cvtColor(roi, gray, cv::COLOR_BGR2GRAY);
    else cv::cvtColor(roi, gray, cv::COLOR_BGRA2GRAY);
    cv::Mat resized;
    cv::resize(gray, resized, cv::Size(options_.inputWidth, options_.inputHeight),
               0.0, 0.0, cv::INTER_AREA);
    cv::Mat floatImage;
    resized.convertTo(floatImage, CV_32F, options_.inputScale);
    if (!floatImage.isContinuous()) floatImage = floatImage.clone();
    std::vector<float> input(floatImage.ptr<float>(),
                             floatImage.ptr<float>() + floatImage.total());
    result.preprocessMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - preprocessStart).count();
    const std::vector<std::int64_t> inputShape{
        1, options_.inputChannels, options_.inputHeight, options_.inputWidth};
    DeepBackendOutput backendOutput = backend_->infer(input, inputShape);
    result.inferenceMilliseconds = backendOutput.elapsedMilliseconds;
    result.outputShape = backendOutput.shape;
    if (!backendOutput.ok()) {
        result.errorMessage = backendOutput.errorMessage.isEmpty()
                                  ? QStringLiteral("深度后端未返回有效输出。")
                                  : backendOutput.errorMessage;
        return result;
    }
    if (backendOutput.shape != std::vector<std::int64_t>{1, options_.outputDimension} ||
        backendOutput.values.size() != static_cast<std::size_t>(options_.outputDimension)) {
        result.errorMessage = QStringLiteral("深度模型输出形状不兼容；要求 [1,%1]。")
                                  .arg(options_.outputDimension);
        return result;
    }
    double squaredNorm = 0.0;
    for (float value : backendOutput.values) {
        if (!std::isfinite(value)) {
            result.errorMessage = QStringLiteral("深度模型输出包含 NaN/Inf。");
            return result;
        }
        squaredNorm += static_cast<double>(value) * value;
    }
    if (!std::isfinite(squaredNorm) || squaredNorm <= 1.0e-20) {
        result.errorMessage = QStringLiteral("深度模型输出范数为零或非有限，无法 L2 归一化。");
        return result;
    }
    const float inverseNorm = static_cast<float>(1.0 / std::sqrt(squaredNorm));
    result.embedding.values = std::move(backendOutput.values);
    for (float& value : result.embedding.values) value *= inverseNorm;
    result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - totalStart).count();
    result.embedding.elapsedMilliseconds = result.elapsedMilliseconds;
    return result;
}

const DeepEmbeddingStatus& DeepEmbeddingExtractor::status() const noexcept { return status_; }
const DeepFeatureOptions& DeepEmbeddingExtractor::options() const noexcept { return options_; }

QString DeepEmbeddingExtractor::sha256File(const QString& path, QString* errorMessage) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("无法读取深度模型以计算 SHA-256：%1").arg(path);
        }
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("计算深度模型 SHA-256 失败。");
        return {};
    }
    return QString::fromLatin1(hash.result().toHex());
}

}  // namespace palmprint::feature
