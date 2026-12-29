#include "palmprint/service/identity_service.h"

#include "palmprint/core/app_paths.h"
#include "palmprint/matching/feature_matcher.h"
#include "palmprint/storage/feature_serializer.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSettings>

#include <chrono>
#include <cmath>
#include <map>
#include <algorithm>
#include <utility>

namespace palmprint::service {

Q_LOGGING_CATEGORY(identityServiceLog, "palmprint.identity")

QString palmSideKey(PalmSide side) {
    return side == PalmSide::Left ? QStringLiteral("left") : QStringLiteral("right");
}

QString palmSideDisplayName(PalmSide side) {
    return side == PalmSide::Left ? QStringLiteral("左手") : QStringLiteral("右手");
}

IdentityServiceOptions IdentityService::loadOptions(const QString& iniPath,
                                                    QString* warningMessage) {
    IdentityServiceOptions options;
    if (!QFileInfo::exists(iniPath)) {
        if (warningMessage != nullptr) {
            *warningMessage = QStringLiteral("身份服务配置不存在，使用工程默认值：%1").arg(iniPath);
        }
        return options;
    }
    QSettings settings(iniPath, QSettings::IniFormat);
    options.minimumRegistrationQuality = settings.value(
        QStringLiteral("identity/minimum_registration_quality"),
        options.minimumRegistrationQuality).toDouble();
    options.minimumIdentificationQuality = settings.value(
        QStringLiteral("identity/minimum_identification_quality"),
        options.minimumIdentificationQuality).toDouble();
    options.duplicateTemplateThreshold = settings.value(
        QStringLiteral("identity/duplicate_template_threshold"),
        options.duplicateTemplateThreshold).toDouble();
    options.verificationThreshold = settings.value(
        QStringLiteral("identity/verification_threshold"),
        options.verificationThreshold).toDouble();
    options.identificationThreshold = settings.value(
        QStringLiteral("identity/identification_threshold"),
        options.identificationThreshold).toDouble();
    options.identificationTopK = settings.value(
        QStringLiteral("identity/identification_top_k"),
        options.identificationTopK).toInt();
    const auto inUnitRange = [](double value) {
        return std::isfinite(value) && value >= 0.0 && value <= 1.0;
    };
    if (!inUnitRange(options.minimumRegistrationQuality) ||
        !inUnitRange(options.minimumIdentificationQuality) ||
        !inUnitRange(options.duplicateTemplateThreshold) ||
        !inUnitRange(options.verificationThreshold) ||
        !inUnitRange(options.identificationThreshold) ||
        options.identificationTopK < 1 || options.identificationTopK > 3) {
        if (warningMessage != nullptr) {
            *warningMessage = QStringLiteral("身份阈值配置越界，使用内置工程默认值。");
        }
        return {};
    }
    return options;
}

IdentityService::IdentityService(storage::DatabaseManager& database,
                                 RoiFeaturePipeline pipeline,
                                 IdentityServiceOptions options)
    : database_(database),
      pipeline_(std::move(pipeline)),
      options_(options),
      qualityOptions_(quality::PalmQualityEvaluator::loadOptions(
          core::AppPaths::defaultConfigPath())) {}

RegistrationResult IdentityService::registerTemplate(qint64 userId, PalmSide side,
                                                      const cv::Mat& normalizedRoi,
                                                      const QString& captureSession,
                                                      const quality::PalmQualityContext* qualityContext) {
    RegistrationResult result;
    QString error;
    if (!database_.userById(userId, &error)) {
        result.errorMessage = error.isEmpty() ? QStringLiteral("注册用户不存在。") : error;
        return result;
    }
    result.quality = evaluateQuality(normalizedRoi, qualityContext);
    result.qualityScore = result.quality.overallScore;
    if (!result.quality.acceptable ||
        result.quality.overallScore < options_.minimumRegistrationQuality) {
        const QString detail = result.quality.failureReason.isEmpty()
                                   ? QStringLiteral("综合分低于工程门槛。")
                                   : result.quality.failureReason;
        result.errorMessage = QStringLiteral(
            "注册质量未达到 %1 工程门槛：质量 %2，要求 ≥ %3。%4\n%5")
            .arg(result.quality.diagnosticVersion)
            .arg(result.quality.overallScore, 0, 'f', 3)
            .arg(options_.minimumRegistrationQuality, 0, 'f', 3)
            .arg(detail)
            .arg(result.quality.diagnosticSummary());
        qCWarning(identityServiceLog).noquote() << "registration quality rejected"
                                                << result.quality.diagnosticSummary();
        return result;
    }
    const ProcessedRoiFeatures processed = pipeline_.process(normalizedRoi);
    if (!processed.ok()) {
        result.errorMessage = QStringLiteral("共享 ROI 特征管线失败：%1").arg(processed.errorMessage);
        return result;
    }

    const auto existing = database_.listTemplates(userId, palmSideKey(side), true, &error);
    if (!error.isEmpty()) { result.errorMessage = error; return result; }
    result.existingTemplateCount = static_cast<int>(existing.size());
    for (const auto& record : existing) {
        storage::FeatureDeserializationResult decoded;
        if (!validateStoredTemplate(record, processed, &decoded, &error)) {
            result.errorMessage = QStringLiteral("已有模板 #%1 不兼容：%2").arg(record.id).arg(error);
            return result;
        }
        const feature::FeatureVector* queryDeep = processed.deep.ok()
                                                      ? &processed.deep.embedding : nullptr;
        const feature::FeatureVector* storedDeep = decoded.deep.has_value()
                                                       ? &*decoded.deep : nullptr;
        const auto score = matching::FeatureMatcher::compareHybrid(
            processed.features, queryDeep, decoded.features, storedDeep,
            pipeline_.options().mode, pipeline_.options().matching);
        if (!score.ok()) {
            result.errorMessage = QStringLiteral("重复模板比较失败：%1").arg(score.errorMessage);
            return result;
        }
        result.highestExistingScore = std::max(result.highestExistingScore, score.finalScore);
        result.traditionalScore = score.normalizedTraditionalScore;
        result.deepScore = score.normalizedDeepScore;
    }
    if (!existing.empty() && result.highestExistingScore >= options_.duplicateTemplateThreshold) {
        result.errorMessage = QStringLiteral(
            "拒绝高度重复模板：最高相似度 %1 ≥ 工程重复门槛 %2。")
            .arg(result.highestExistingScore, 0, 'f', 6)
            .arg(options_.duplicateTemplateThreshold, 0, 'f', 6);
        return result;
    }

    const std::optional<feature::FeatureVector> deep = processed.deep.ok()
        ? std::optional<feature::FeatureVector>(processed.deep.embedding) : std::nullopt;
    const QByteArray serialized = storage::FeatureSerializer::serializeV2(
        processed.features, deep, pipeline_.options().mode,
        processed.deep.modelId, processed.deep.modelVersion, processed.deep.modelSha256,
        RoiFeaturePipeline::AlgorithmVersion, &error);
    if (serialized.isEmpty()) { result.errorMessage = error; return result; }
    const QJsonObject qualityObject = result.quality.toJson();
    storage::PalmTemplateRecord record;
    record.userId = userId;
    record.handSide = palmSideKey(side);
    record.templateType = feature::featureModeKey(pipeline_.options().mode);
    record.featureData = serialized;
    record.algorithmVersion = RoiFeaturePipeline::AlgorithmVersion;
    record.featureDimension = storage::FeatureSerializer::totalDimension(processed.features) +
                              (deep.has_value() ? static_cast<int>(deep->values.size()) : 0);
    record.featureFormatVersion = storage::FeatureSerializer::FormatVersion;
    record.qualityScore = result.quality.overallScore;
    record.captureSession = captureSession;
    record.qualityJson = QString::fromUtf8(QJsonDocument(qualityObject).toJson(QJsonDocument::Compact));
    if (!database_.insertTemplate(record, &result.templateId, &error)) {
        result.errorMessage = error;
        return result;
    }
    result.success = true;
    return result;
}

VerificationResult IdentityService::verify(qint64 claimedUserId, PalmSide side,
                                           const cv::Mat& normalizedRoi,
                                           const quality::PalmQualityContext* qualityContext) {
    const auto start = std::chrono::steady_clock::now();
    VerificationResult result;
    result.threshold = options_.verificationThreshold;
    QString error;
    if (!database_.userById(claimedUserId, &error)) {
        result.errorMessage = error.isEmpty() ? QStringLiteral("声明用户不存在。") : error;
        result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        writeVerificationLog(claimedUserId, side, result);
        return result;
    }
    result.quality = evaluateQuality(normalizedRoi, qualityContext);
    result.qualityScore = result.quality.overallScore;
    if (!result.quality.acceptable ||
        result.quality.overallScore < options_.minimumIdentificationQuality) {
        result.errorMessage = QStringLiteral(
            "1:1 查询质量未达到 %1 工程门槛：质量 %2，要求 ≥ %3。%4\n%5")
            .arg(result.quality.diagnosticVersion)
            .arg(result.quality.overallScore, 0, 'f', 3)
            .arg(options_.minimumIdentificationQuality, 0, 'f', 3)
            .arg(result.quality.failureReason)
            .arg(result.quality.diagnosticSummary());
        result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        writeVerificationLog(claimedUserId, side, result);
        return result;
    }
    const ProcessedRoiFeatures query = pipeline_.process(normalizedRoi);
    if (!query.ok()) {
        result.errorMessage = QStringLiteral("查询 ROI 特征管线失败：%1").arg(query.errorMessage);
        result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        writeVerificationLog(claimedUserId, side, result);
        return result;
    }
    const auto templates = database_.listTemplates(
        claimedUserId, palmSideKey(side), true, &error);
    result.templateCount = static_cast<int>(templates.size());
    if (!error.isEmpty()) {
        result.errorMessage = error;
    } else if (templates.empty()) {
        result.errorMessage = QStringLiteral("声明用户的%1尚无有效模板。")
                                  .arg(palmSideDisplayName(side));
    } else {
        for (const auto& record : templates) {
            storage::FeatureDeserializationResult decoded;
            if (!validateStoredTemplate(record, query, &decoded, &error)) {
                result.errorMessage = QStringLiteral("模板 #%1 不兼容：%2").arg(record.id).arg(error);
                break;
            }
            const feature::FeatureVector* queryDeep = query.deep.ok()
                                                          ? &query.deep.embedding : nullptr;
            const feature::FeatureVector* storedDeep = decoded.deep.has_value()
                                                           ? &*decoded.deep : nullptr;
            const auto score = matching::FeatureMatcher::compareHybrid(
                query.features, queryDeep, decoded.features, storedDeep,
                pipeline_.options().mode, pipeline_.options().matching);
            if (!score.ok()) {
                result.errorMessage = score.errorMessage;
                break;
            }
            if (result.bestTemplateId == 0 || score.finalScore > result.userScore) {
                result.userScore = score.finalScore;
                result.traditionalScore = score.normalizedTraditionalScore;
                result.deepScore = score.normalizedDeepScore;
                result.bestTemplateId = record.id;
            }
        }
        if (result.errorMessage.isEmpty()) {
            result.completed = true;
            result.accepted = result.userScore >= result.threshold;
            if (!result.accepted) {
                result.errorMessage = QStringLiteral(
                    "用户级最高分低于工程默认阈值；该阈值尚未经过安全标定。");
            }
        }
    }
    result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    writeVerificationLog(claimedUserId, side, result);
    return result;
}

IdentificationResult IdentityService::identify(PalmSide side,
                                                const cv::Mat& normalizedRoi,
                                                const quality::PalmQualityContext* qualityContext) {
    const auto start = std::chrono::steady_clock::now();
    IdentificationResult result;
    result.threshold = options_.identificationThreshold;
    const auto finish = [&]() {
        result.elapsedMilliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        writeIdentificationLog(side, result);
        return result;
    };

    result.quality = evaluateQuality(normalizedRoi, qualityContext);
    result.qualityScore = result.quality.overallScore;
    if (!result.quality.acceptable ||
        result.quality.overallScore < options_.minimumIdentificationQuality) {
        result.errorMessage = QStringLiteral(
            "识别查询质量未达到 %1 工程门槛：质量 %2，要求 ≥ %3。%4\n%5")
            .arg(result.quality.diagnosticVersion)
            .arg(result.quality.overallScore, 0, 'f', 3)
            .arg(options_.minimumIdentificationQuality, 0, 'f', 3)
            .arg(result.quality.failureReason)
            .arg(result.quality.diagnosticSummary());
        return finish();
    }

    const ProcessedRoiFeatures query = pipeline_.process(normalizedRoi);
    if (!query.ok()) {
        result.errorMessage = QStringLiteral("识别查询 ROI 特征管线失败：%1")
                                  .arg(query.errorMessage);
        return finish();
    }

    QString error;
    const auto templates = database_.listTemplatesByHandSide(
        palmSideKey(side), true, &error);
    result.templateCount = static_cast<int>(templates.size());
    if (!error.isEmpty()) {
        result.errorMessage = error;
        return finish();
    }
    if (templates.empty()) {
        result.errorMessage = QStringLiteral("数据库中没有%1有效模板，无法执行 1:N 识别。")
                                  .arg(palmSideDisplayName(side));
        return finish();
    }

    const auto users = database_.listUsers({}, &error);
    if (!error.isEmpty()) {
        result.errorMessage = error;
        return finish();
    }
    std::map<qint64, QString> userNames;
    for (const auto& user : users) userNames.emplace(user.id, user.name);

    std::map<qint64, IdentificationCandidate> aggregated;
    for (const auto& record : templates) {
        const auto user = userNames.find(record.userId);
        if (user == userNames.end()) {
            result.errorMessage = QStringLiteral("模板 #%1 引用的用户不存在。").arg(record.id);
            return finish();
        }
        storage::FeatureDeserializationResult decoded;
        if (!validateStoredTemplate(record, query, &decoded, &error)) {
            result.errorMessage = QStringLiteral("模板 #%1 不兼容：%2")
                                      .arg(record.id).arg(error);
            return finish();
        }
        const feature::FeatureVector* queryDeep = query.deep.ok()
                                                      ? &query.deep.embedding : nullptr;
        const feature::FeatureVector* storedDeep = decoded.deep.has_value()
                                                       ? &*decoded.deep : nullptr;
        const auto score = matching::FeatureMatcher::compareHybrid(
            query.features, queryDeep, decoded.features, storedDeep,
            pipeline_.options().mode, pipeline_.options().matching);
        if (!score.ok()) {
            result.errorMessage = QStringLiteral("模板 #%1 匹配失败：%2")
                                      .arg(record.id).arg(score.errorMessage);
            return finish();
        }
        auto [candidateIt, inserted] = aggregated.try_emplace(record.userId);
        auto& candidate = candidateIt->second;
        if (inserted) {
            candidate.userId = record.userId;
            candidate.userName = user->second;
        }
        ++candidate.templateCount;
        if (candidate.bestTemplateId == 0 || score.finalScore > candidate.userScore) {
            candidate.userScore = score.finalScore;
            candidate.traditionalScore = score.normalizedTraditionalScore;
            candidate.deepScore = score.normalizedDeepScore;
            candidate.bestTemplateId = record.id;
        }
    }

    result.candidateUserCount = static_cast<int>(aggregated.size());
    std::vector<IdentificationCandidate> ranked;
    ranked.reserve(aggregated.size());
    for (auto& entry : aggregated) ranked.push_back(std::move(entry.second));
    std::sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right) {
        if (left.userScore != right.userScore) return left.userScore > right.userScore;
        return left.userId < right.userId;
    });
    const auto topCount = std::min(ranked.size(),
                                   static_cast<std::size_t>(options_.identificationTopK));
    result.topCandidates.assign(ranked.begin(), ranked.begin() + topCount);
    result.completed = true;
    result.identified = !result.topCandidates.empty() &&
                        result.topCandidates.front().userScore >= result.threshold;
    result.unknown = !result.identified;
    if (result.unknown) {
        result.errorMessage = QStringLiteral(
            "最佳用户分低于 1:N 工程默认阈值，返回未知用户；不强制匹配候选身份。"
        );
    }
    return finish();
}

std::optional<feature::TraditionalFeatureSet> IdentityService::loadTemplateFeatures(
    qint64 templateId, QString* errorMessage) const {
    const auto record = database_.templateById(templateId, errorMessage);
    if (!record) return std::nullopt;
    const auto decoded = storage::FeatureSerializer::deserialize(record->featureData);
    if (!decoded.ok()) {
        if (errorMessage != nullptr) *errorMessage = decoded.errorMessage;
        return std::nullopt;
    }
    const int dimension = storage::FeatureSerializer::totalDimension(decoded);
    if (record->featureFormatVersion != decoded.formatVersion ||
        record->algorithmVersion != decoded.pipelineAlgorithmVersion ||
        record->featureDimension != dimension) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("模板元数据中的格式、算法版本或维度不兼容。");
        }
        return std::nullopt;
    }
    return decoded.features;
}

const IdentityServiceOptions& IdentityService::options() const noexcept { return options_; }

feature::FeatureMode IdentityService::featureMode() const noexcept {
    return pipeline_.options().mode;
}

quality::PalmQualityReport IdentityService::evaluateQuality(
    const cv::Mat& normalizedRoi,
    const quality::PalmQualityContext* qualityContext) const {
    if (qualityContext == nullptr) {
        return quality::PalmQualityEvaluator::evaluateRoi(normalizedRoi, qualityOptions_);
    }
    quality::PalmQualityContext context = *qualityContext;
    context.normalizedRoi = normalizedRoi;
    return quality::PalmQualityEvaluator::evaluate(context, qualityOptions_);
}

bool IdentityService::validateStoredTemplate(
    const storage::PalmTemplateRecord& record,
    const ProcessedRoiFeatures& expected,
    storage::FeatureDeserializationResult* decoded,
    QString* errorMessage) const {
    const auto restored = storage::FeatureSerializer::deserialize(record.featureData);
    if (!restored.ok()) { if (errorMessage != nullptr) *errorMessage = restored.errorMessage; return false; }
    const int dimension = storage::FeatureSerializer::totalDimension(restored);
    const bool pipelineCompatible =
        (restored.formatVersion == storage::FeatureSerializer::LegacyFormatVersion &&
         restored.pipelineAlgorithmVersion == RoiFeaturePipeline::LegacyAlgorithmVersion) ||
        (restored.formatVersion == storage::FeatureSerializer::FormatVersion &&
         restored.pipelineAlgorithmVersion == RoiFeaturePipeline::AlgorithmVersion);
    if (record.featureFormatVersion != restored.formatVersion ||
        record.algorithmVersion != restored.pipelineAlgorithmVersion ||
        !pipelineCompatible ||
        record.featureDimension != dimension ||
        expected.features.lbp.algorithmVersion != restored.features.lbp.algorithmVersion ||
        expected.features.gabor.algorithmVersion != restored.features.gabor.algorithmVersion ||
        expected.features.hog.algorithmVersion != restored.features.hog.algorithmVersion ||
        expected.features.lbp.values.size() != restored.features.lbp.values.size() ||
        expected.features.gabor.values.size() != restored.features.gabor.values.size() ||
        expected.features.hog.values.size() != restored.features.hog.values.size()) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("模板算法版本或特征维度与当前共享管线不一致。");
        }
        return false;
    }
    if (pipeline_.options().mode != feature::FeatureMode::TraditionalOnly) {
        if (!restored.deep.has_value()) {
            if (errorMessage != nullptr) {
                *errorMessage = QStringLiteral(
                    "当前 deep-only/fused 模式禁止把旧 PPF1 或无深度段模板静默混入排名；"
                    "请切换 traditional-only 或重新采集兼容模板。");
            }
            return false;
        }
        if (!expected.deep.ok() ||
            restored.deep->algorithmVersion != expected.deep.embedding.algorithmVersion ||
            restored.deep->values.size() != expected.deep.embedding.values.size() ||
            restored.modelId != expected.deep.modelId ||
            restored.modelVersion != expected.deep.modelVersion ||
            restored.modelSha256.compare(expected.deep.modelSha256, Qt::CaseInsensitive) != 0) {
            if (errorMessage != nullptr) {
                *errorMessage = QStringLiteral(
                    "模板深度维度、算法版本或模型 ID/版本/SHA-256 与当前模型不一致。");
            }
            return false;
        }
    }
    if (decoded != nullptr) *decoded = restored;
    return true;
}

void IdentityService::writeVerificationLog(qint64 claimedUserId, PalmSide side,
                                           const VerificationResult& result) const {
    storage::RecognitionLogRecord log;
    log.claimedUserId = claimedUserId > 0 ? std::optional<qint64>(claimedUserId) : std::nullopt;
    if (result.accepted) log.matchedUserId = claimedUserId;
    log.handSide = palmSideKey(side);
    log.score = result.userScore;
    log.threshold = result.threshold;
    log.accepted = result.accepted;
    log.elapsedMilliseconds = result.elapsedMilliseconds;
    log.algorithmVersion = RoiFeaturePipeline::AlgorithmVersion;
    log.templateCount = result.templateCount;
    log.failureReason = result.accepted ? QString{} : result.errorMessage;
    QString ignoredError;
    database_.insertRecognitionLog(log, nullptr, &ignoredError);
}

void IdentityService::writeIdentificationLog(
    PalmSide side, const IdentificationResult& result) const {
    storage::RecognitionLogRecord log;
    log.mode = QStringLiteral("identification");
    if (result.identified && !result.topCandidates.empty()) {
        log.matchedUserId = result.topCandidates.front().userId;
    }
    log.handSide = palmSideKey(side);
    if (!result.topCandidates.empty()) log.score = result.topCandidates.front().userScore;
    log.threshold = result.threshold;
    log.accepted = result.identified;
    log.elapsedMilliseconds = result.elapsedMilliseconds;
    log.algorithmVersion = RoiFeaturePipeline::AlgorithmVersion;
    log.templateCount = result.templateCount;
    log.candidateUserCount = result.candidateUserCount;
    QJsonArray topK;
    int rank = 1;
    for (const auto& candidate : result.topCandidates) {
        topK.append(QJsonObject{
            {QStringLiteral("rank"), rank++},
            {QStringLiteral("user_id"), candidate.userId},
            {QStringLiteral("score"), candidate.userScore},
            {QStringLiteral("best_template_id"), candidate.bestTemplateId},
            {QStringLiteral("template_count"), candidate.templateCount}
        });
    }
    log.topKJson = QString::fromUtf8(QJsonDocument(topK).toJson(QJsonDocument::Compact));
    log.failureReason = result.identified ? QString{} : result.errorMessage;
    QString ignoredError;
    database_.insertRecognitionLog(log, nullptr, &ignoredError);
}

}  // namespace palmprint::service
