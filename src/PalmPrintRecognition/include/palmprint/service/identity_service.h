#pragma once

#include "palmprint/feature/traditional_features.h"
#include "palmprint/quality/registration_quality.h"
#include "palmprint/service/roi_feature_pipeline.h"
#include "palmprint/storage/database_manager.h"
#include "palmprint/storage/feature_serializer.h"

#include <QString>

#include <opencv2/core/mat.hpp>

#include <optional>
#include <vector>

namespace palmprint::service {

enum class PalmSide { Left, Right };

QString palmSideKey(PalmSide side);
QString palmSideDisplayName(PalmSide side);

struct IdentityServiceOptions {
    double minimumRegistrationQuality = 0.35;
    double minimumIdentificationQuality = 0.35;
    double duplicateTemplateThreshold = 0.985;
    double verificationThreshold = 0.72;
    double identificationThreshold = 0.72;
    int identificationTopK = 3;
};

struct RegistrationResult {
    bool success = false;
    qint64 templateId = 0;
    double qualityScore = 0.0;
    quality::RegistrationQualityReport quality;
    double highestExistingScore = 0.0;
    double traditionalScore = 0.0;
    double deepScore = 0.0;
    int existingTemplateCount = 0;
    QString errorMessage;
};

struct VerificationResult {
    bool completed = false;
    bool accepted = false;
    double userScore = 0.0;
    double traditionalScore = 0.0;
    double deepScore = 0.0;
    double threshold = 0.0;
    int templateCount = 0;
    qint64 bestTemplateId = 0;
    double elapsedMilliseconds = 0.0;
    double qualityScore = 0.0;
    quality::PalmQualityReport quality;
    QString errorMessage;
};

struct IdentificationCandidate {
    qint64 userId = 0;
    QString userName;
    double userScore = 0.0;
    double traditionalScore = 0.0;
    double deepScore = 0.0;
    int templateCount = 0;
    qint64 bestTemplateId = 0;
};

struct IdentificationResult {
    bool completed = false;
    bool identified = false;
    bool unknown = false;
    double threshold = 0.0;
    int candidateUserCount = 0;
    int templateCount = 0;
    double elapsedMilliseconds = 0.0;
    double qualityScore = 0.0;
    quality::PalmQualityReport quality;
    std::vector<IdentificationCandidate> topCandidates;
    QString errorMessage;
};

class IdentityService final {
public:
    static IdentityServiceOptions loadOptions(const QString& iniPath,
                                              QString* warningMessage = nullptr);

    IdentityService(storage::DatabaseManager& database,
                    RoiFeaturePipeline pipeline,
                    IdentityServiceOptions options = {});

    RegistrationResult registerTemplate(qint64 userId, PalmSide side,
                                        const cv::Mat& normalizedRoi,
                                        const QString& captureSession = {},
                                        const quality::PalmQualityContext* qualityContext = nullptr);
    VerificationResult verify(qint64 claimedUserId, PalmSide side,
                              const cv::Mat& normalizedRoi,
                              const quality::PalmQualityContext* qualityContext = nullptr);
    IdentificationResult identify(PalmSide side, const cv::Mat& normalizedRoi,
                                  const quality::PalmQualityContext* qualityContext = nullptr);
    [[nodiscard]] std::optional<feature::TraditionalFeatureSet> loadTemplateFeatures(
        qint64 templateId, QString* errorMessage = nullptr) const;

    [[nodiscard]] const IdentityServiceOptions& options() const noexcept;
    [[nodiscard]] feature::FeatureMode featureMode() const noexcept;

private:
    bool validateStoredTemplate(const storage::PalmTemplateRecord& record,
                                const ProcessedRoiFeatures& expected,
                                storage::FeatureDeserializationResult* decoded,
                                QString* errorMessage) const;
    void writeVerificationLog(qint64 claimedUserId, PalmSide side,
                              const VerificationResult& result) const;
    void writeIdentificationLog(PalmSide side,
                                const IdentificationResult& result) const;
    [[nodiscard]] quality::PalmQualityReport evaluateQuality(
        const cv::Mat& normalizedRoi,
        const quality::PalmQualityContext* qualityContext) const;

    storage::DatabaseManager& database_;
    RoiFeaturePipeline pipeline_;
    IdentityServiceOptions options_;
    quality::PalmQualityOptions qualityOptions_;
};

}  // namespace palmprint::service
