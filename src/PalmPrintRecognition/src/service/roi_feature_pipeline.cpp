#include "palmprint/service/roi_feature_pipeline.h"

#include "palmprint/core/app_paths.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

#include <chrono>
#include <utility>

namespace palmprint::service {
namespace {

std::vector<double> parseWavelengths(const QString& text,
                                     const std::vector<double>& fallback) {
    std::vector<double> result;
    for (const QString& part : text.split(',', Qt::SkipEmptyParts)) {
        bool ok = false;
        const double value = part.trimmed().toDouble(&ok);
        if (!ok || value <= 0.0) {
            return fallback;
        }
        result.push_back(value);
    }
    return result.empty() ? fallback : result;
}

}  // namespace

RoiFeaturePipeline::RoiFeaturePipeline(
    RoiFeaturePipelineOptions options)
    : RoiFeaturePipeline(std::move(options), {}) {}

RoiFeaturePipeline::RoiFeaturePipeline(
    RoiFeaturePipelineOptions options,
    std::shared_ptr<feature::DeepEmbeddingExtractor> deepExtractor)
    : options_(std::move(options)),
      deepExtractor_(nullptr) {
    modelLifecycleStatus_ = feature::ModelManifestLoader::loadAndValidate(
        options_.modelManifestPath, core::AppPaths::assetsRoot(), options_.mode);
    if (options_.testOnlyBypassLifecycle && deepExtractor) {
        modelLifecycleStatus_.state = feature::ModelLifecycleState::Ready;
        modelLifecycleStatus_.message = QStringLiteral(
            "仅测试：显式注入确定性后端，生产配置不能启用此旁路。");
    }
    if (modelLifecycleStatus_.ready() && !options_.testOnlyBypassLifecycle) {
        options_.deep = modelLifecycleStatus_.manifest.deepOptions;
    }
    calibrationStatus_ = evaluation::CalibrationLoader::load(
        options_.calibrationPath, options_.mode,
        options_.deep.modelId, options_.deep.modelVersion, options_.deep.expectedSha256,
        options_.allowSafeTraditionalFallback);
    if (options_.testOnlyBypassLifecycle && deepExtractor) {
        calibrationStatus_.valid = true;
        calibrationStatus_.bindingMatches = true;
        calibrationStatus_.message = QStringLiteral(
            "仅测试：确定性后端不代表真实模型校准。");
    }
    if (calibrationStatus_.valid && !options_.testOnlyBypassLifecycle) {
        options_.matching = calibrationStatus_.config.matching;
    }
    deepExtractor_ = deepExtractor ? std::move(deepExtractor)
                                   : std::make_shared<feature::DeepEmbeddingExtractor>(options_.deep);
    const bool deepInitialized = deepExtractor_->initialize();
    if (options_.mode != feature::FeatureMode::TraditionalOnly &&
        modelLifecycleStatus_.ready() && !deepInitialized) {
        modelLifecycleStatus_.state = feature::ModelLifecycleState::BackendLoadFailed;
        modelLifecycleStatus_.message = QStringLiteral("模型资产已验证，但后端加载失败：%1")
                                            .arg(deepExtractor_->status().errorMessage);
    }
}

RoiFeaturePipelineOptions RoiFeaturePipeline::loadOptions(const QString& iniPath,
                                                          QString* warningMessage) {
    RoiFeaturePipelineOptions options;
    if (!QFileInfo::exists(iniPath)) {
        if (warningMessage != nullptr) {
            *warningMessage = QStringLiteral("算法配置不存在，使用内置默认值：%1").arg(iniPath);
        }
        return options;
    }

    QSettings settings(iniPath, QSettings::IniFormat);
    options.preprocess.outputSize = settings.value(
        QStringLiteral("preprocess/output_size"), options.preprocess.outputSize).toInt();
    options.preprocess.claheClipLimit = settings.value(
        QStringLiteral("preprocess/clahe_clip_limit"),
        options.preprocess.claheClipLimit).toDouble();
    options.preprocess.claheTileGridSize = settings.value(
        QStringLiteral("preprocess/clahe_tile_grid_size"),
        options.preprocess.claheTileGridSize).toInt();
    options.preprocess.gaussianKernelSize = settings.value(
        QStringLiteral("preprocess/gaussian_kernel_size"),
        options.preprocess.gaussianKernelSize).toInt();
    options.preprocess.gaussianSigma = settings.value(
        QStringLiteral("preprocess/gaussian_sigma"),
        options.preprocess.gaussianSigma).toDouble();
    options.preprocess.enableGaborEnhancement = settings.value(
        QStringLiteral("preprocess/enable_gabor_enhancement"),
        options.preprocess.enableGaborEnhancement).toBool();
    options.preprocess.gaborKernelSize = settings.value(
        QStringLiteral("preprocess/gabor_kernel_size"),
        options.preprocess.gaborKernelSize).toInt();
    options.preprocess.gaborSigma = settings.value(
        QStringLiteral("preprocess/gabor_sigma"), options.preprocess.gaborSigma).toDouble();
    options.preprocess.gaborLambda = settings.value(
        QStringLiteral("preprocess/gabor_lambda"), options.preprocess.gaborLambda).toDouble();
    options.preprocess.gaborGamma = settings.value(
        QStringLiteral("preprocess/gabor_gamma"), options.preprocess.gaborGamma).toDouble();
    options.preprocess.gaborOrientations = settings.value(
        QStringLiteral("preprocess/gabor_orientations"),
        options.preprocess.gaborOrientations).toInt();
    options.preprocess.gaborBlend = settings.value(
        QStringLiteral("preprocess/gabor_blend"), options.preprocess.gaborBlend).toDouble();

    options.feature.lbpCellsPerAxis = settings.value(
        QStringLiteral("feature_lbp/cells_per_axis"),
        options.feature.lbpCellsPerAxis).toInt();
    options.feature.lbpBins = settings.value(
        QStringLiteral("feature_lbp/bins"), options.feature.lbpBins).toInt();
    options.feature.gaborCellsPerAxis = settings.value(
        QStringLiteral("feature_gabor/cells_per_axis"),
        options.feature.gaborCellsPerAxis).toInt();
    options.feature.gaborKernelSize = settings.value(
        QStringLiteral("feature_gabor/kernel_size"),
        options.feature.gaborKernelSize).toInt();
    options.feature.gaborSigma = settings.value(
        QStringLiteral("feature_gabor/sigma"), options.feature.gaborSigma).toDouble();
    options.feature.gaborWavelengths = parseWavelengths(
        settings.value(QStringLiteral("feature_gabor/wavelengths"),
                       QStringLiteral("8.0,16.0")).toString(),
        options.feature.gaborWavelengths);
    options.feature.gaborOrientations = settings.value(
        QStringLiteral("feature_gabor/orientations"),
        options.feature.gaborOrientations).toInt();
    options.feature.gaborGamma = settings.value(
        QStringLiteral("feature_gabor/gamma"), options.feature.gaborGamma).toDouble();
    options.feature.hogCellSize = settings.value(
        QStringLiteral("feature_hog/cell_size"), options.feature.hogCellSize).toInt();
    options.feature.hogBlockSize = settings.value(
        QStringLiteral("feature_hog/block_size"), options.feature.hogBlockSize).toInt();
    options.feature.hogBlockStride = settings.value(
        QStringLiteral("feature_hog/block_stride"),
        options.feature.hogBlockStride).toInt();
    options.feature.hogBins = settings.value(
        QStringLiteral("feature_hog/bins"), options.feature.hogBins).toInt();

    options.matching.lbpWeight = settings.value(
        QStringLiteral("matching/lbp_weight"), options.matching.lbpWeight).toDouble();
    options.matching.gaborWeight = settings.value(
        QStringLiteral("matching/gabor_weight"), options.matching.gaborWeight).toDouble();
    options.matching.hogWeight = settings.value(
        QStringLiteral("matching/hog_weight"), options.matching.hogWeight).toDouble();
    options.matching.traditionalWeight = settings.value(
        QStringLiteral("matching/traditional_weight"),
        options.matching.traditionalWeight).toDouble();
    options.matching.deepWeight = settings.value(
        QStringLiteral("matching/deep_weight"), options.matching.deepWeight).toDouble();
    options.matching.traditionalScoreMinimum = settings.value(
        QStringLiteral("matching/traditional_score_minimum"),
        options.matching.traditionalScoreMinimum).toDouble();
    options.matching.traditionalScoreMaximum = settings.value(
        QStringLiteral("matching/traditional_score_maximum"),
        options.matching.traditionalScoreMaximum).toDouble();
    options.matching.deepScoreMinimum = settings.value(
        QStringLiteral("matching/deep_score_minimum"),
        options.matching.deepScoreMinimum).toDouble();
    options.matching.deepScoreMaximum = settings.value(
        QStringLiteral("matching/deep_score_maximum"),
        options.matching.deepScoreMaximum).toDouble();

    bool modeOk = false;
    options.mode = feature::featureModeFromKey(
        settings.value(QStringLiteral("deep_feature/mode"),
                       feature::featureModeKey(options.mode)).toString(),
        &modeOk);
    if (!modeOk && warningMessage != nullptr) {
        *warningMessage = QStringLiteral(
            "未知深度特征模式，已显式使用 traditional-only。");
    }
    const QString relativeModelPath = settings.value(
        QStringLiteral("deep_feature/model_relative_path"),
        QStringLiteral("models/embedding/palm_embedding.onnx")).toString();
    options.deep.modelPath = QDir(core::AppPaths::assetsRoot()).filePath(relativeModelPath);
    options.deep.backendKey = settings.value(
        QStringLiteral("deep_feature/backend"), options.deep.backendKey).toString().trimmed();
    options.deep.modelId = settings.value(
        QStringLiteral("deep_feature/model_id"), options.deep.modelId).toString();
    options.deep.modelVersion = settings.value(
        QStringLiteral("deep_feature/model_version"), options.deep.modelVersion).toString();
    options.deep.expectedSha256 = settings.value(
        QStringLiteral("deep_feature/model_sha256"), options.deep.expectedSha256).toString();
    options.deep.inputWidth = settings.value(
        QStringLiteral("deep_feature/input_width"), options.deep.inputWidth).toInt();
    options.deep.inputHeight = settings.value(
        QStringLiteral("deep_feature/input_height"), options.deep.inputHeight).toInt();
    options.deep.inputChannels = settings.value(
        QStringLiteral("deep_feature/input_channels"), options.deep.inputChannels).toInt();
    options.deep.outputDimension = settings.value(
        QStringLiteral("deep_feature/output_dimension"), options.deep.outputDimension).toInt();
    options.deep.inputScale = settings.value(
        QStringLiteral("deep_feature/input_scale"), options.deep.inputScale).toDouble();
    const QDir repositoryRoot = QFileInfo(iniPath).dir().absolutePath() + QStringLiteral("/..");
    const QString manifestRelative = settings.value(
        QStringLiteral("model_lifecycle/manifest_relative_path"),
        QStringLiteral("models/embedding_model_manifest_v0.10.0.json")).toString();
    options.modelManifestPath = QDir(repositoryRoot).filePath(manifestRelative);
    const QString calibrationRelative = settings.value(
        QStringLiteral("calibration/config_relative_path"),
        QStringLiteral("config/calibration_v0.10.0.json")).toString();
    options.calibrationPath = QDir(repositoryRoot).filePath(calibrationRelative);
    options.allowSafeTraditionalFallback = settings.value(
        QStringLiteral("calibration/allow_safe_traditional_fallback"), true).toBool();
    if (settings.status() != QSettings::NoError && warningMessage != nullptr) {
        *warningMessage = QStringLiteral("读取算法配置时出现格式或访问错误：%1").arg(iniPath);
    }
    return options;
}

ProcessedRoiFeatures RoiFeaturePipeline::process(const cv::Mat& roi) const {
    const auto start = std::chrono::steady_clock::now();
    ProcessedRoiFeatures result;
    const preprocess::PreprocessResult preprocessed =
        preprocess::PalmPreprocessor::process(roi, options_.preprocess);
    if (!preprocessed.ok()) {
        result.errorMessage = preprocessed.errorMessage;
        return result;
    }
    result.processedImage = preprocessed.image;
    result.features = feature::TraditionalFeatureExtractor::extract(
        result.processedImage, options_.feature);
    if (!result.features.ok()) {
        result.errorMessage = result.features.errorMessage;
        return result;
    }
    if (options_.mode != feature::FeatureMode::TraditionalOnly) {
        if (!modelLifecycleStatus_.ready()) {
            result.errorMessage = QStringLiteral("深度模型生命周期未就绪（%1）：%2")
                                      .arg(feature::modelLifecycleStateKey(modelLifecycleStatus_.state),
                                           modelLifecycleStatus_.message);
            return result;
        }
        if (!calibrationStatus_.valid || !calibrationStatus_.bindingMatches) {
            result.errorMessage = QStringLiteral("模型-校准绑定无效，拒绝深度操作：%1")
                                      .arg(calibrationStatus_.message);
            return result;
        }
        if (options_.deep.backendKey != QStringLiteral("opencv_dnn_onnx_cpu")) {
            result.errorMessage = QStringLiteral("不支持的深度后端配置：%1")
                                      .arg(options_.deep.backendKey);
            return result;
        }
        if (options_.deep.modelId.trimmed().isEmpty() ||
            options_.deep.modelVersion.trimmed().isEmpty() ||
            options_.deep.modelId == QStringLiteral("unconfigured") ||
            options_.deep.modelVersion == QStringLiteral("unconfigured")) {
            result.errorMessage = QStringLiteral(
                "deep-only/fused 模式要求配置明确的模型 ID 与版本；当前仍为 unconfigured。");
            return result;
        }
        result.deep = deepExtractor_->extract(roi);
        if (!result.deep.ok()) {
            result.errorMessage = QStringLiteral("深度特征提取失败（未自动降级）：%1")
                                      .arg(result.deep.errorMessage);
            return result;
        }
    }
    result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    return result;
}

RoiMatchResult RoiFeaturePipeline::compare(const cv::Mat& firstRoi,
                                           const cv::Mat& secondRoi) const {
    const auto start = std::chrono::steady_clock::now();
    RoiMatchResult result;
    result.first = process(firstRoi);
    if (!result.first.ok()) {
        result.errorMessage = QStringLiteral("ROI A 处理失败：%1").arg(result.first.errorMessage);
        return result;
    }
    result.second = process(secondRoi);
    if (!result.second.ok()) {
        result.errorMessage = QStringLiteral("ROI B 处理失败：%1").arg(result.second.errorMessage);
        return result;
    }
    const feature::FeatureVector* firstDeep = result.first.deep.ok()
                                                  ? &result.first.deep.embedding : nullptr;
    const feature::FeatureVector* secondDeep = result.second.deep.ok()
                                                   ? &result.second.deep.embedding : nullptr;
    result.scores = matching::FeatureMatcher::compareHybrid(
        result.first.features, firstDeep,
        result.second.features, secondDeep,
        options_.mode, options_.matching);
    if (!result.scores.ok()) {
        result.errorMessage = result.scores.errorMessage;
        return result;
    }
    result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    return result;
}

const RoiFeaturePipelineOptions& RoiFeaturePipeline::options() const noexcept {
    return options_;
}

const feature::DeepEmbeddingStatus& RoiFeaturePipeline::deepStatus() const noexcept {
    return deepExtractor_->status();
}

const feature::ModelLifecycleStatus& RoiFeaturePipeline::modelLifecycleStatus() const noexcept {
    return modelLifecycleStatus_;
}

const evaluation::CalibrationStatus& RoiFeaturePipeline::calibrationStatus() const noexcept {
    return calibrationStatus_;
}

}  // namespace palmprint::service
