#include "palmprint/evaluation/calibration.h"
#include "palmprint/evaluation/metrics.h"
#include "palmprint/feature/deep_embedding.h"
#include "palmprint/feature/model_lifecycle.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>

namespace {

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray calibrationJson(const QString& mode, const QString& hash,
                           double verificationThreshold = 0.72) {
    QJsonObject root{
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("config_version"), QStringLiteral("fixture-1")},
        {QStringLiteral("generated_at_utc"), QStringLiteral("2026-11-25T00:00:00Z")},
        {QStringLiteral("dataset_id"), QStringLiteral("synthetic-fixture")},
        {QStringLiteral("dataset_split_sha256"), QString(64, QLatin1Char('1'))},
        {QStringLiteral("evidence_kind"), QStringLiteral("synthetic_fixture")},
        {QStringLiteral("calibrated"), false},
        {QStringLiteral("mode"), mode},
        {QStringLiteral("model_binding"), QJsonObject{
             {QStringLiteral("model_id"), QStringLiteral("fixture-model")},
             {QStringLiteral("model_version"), QStringLiteral("1")},
             {QStringLiteral("model_sha256"), hash}}},
        {QStringLiteral("normalization"), QJsonObject{
             {QStringLiteral("traditional_minimum"), 0.0},
             {QStringLiteral("traditional_maximum"), 1.0},
             {QStringLiteral("deep_minimum"), 0.0},
             {QStringLiteral("deep_maximum"), 1.0}}},
        {QStringLiteral("weights"), QJsonObject{
             {QStringLiteral("lbp"), 0.4}, {QStringLiteral("gabor"), 0.3},
             {QStringLiteral("hog"), 0.3}, {QStringLiteral("traditional"), 0.55},
             {QStringLiteral("deep"), 0.45}}},
        {QStringLiteral("thresholds"), QJsonObject{
             {QStringLiteral("verification"), verificationThreshold},
             {QStringLiteral("identification"), 0.72},
             {QStringLiteral("unknown_rejection"), 0.72}}}
    };
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

}  // namespace

int main() {
    bool passed = true;
    QTemporaryDir temporary(QDir::current().filePath(QStringLiteral("palmprint-v090-tests-XXXXXX")));
    passed &= require(temporary.isValid(), "temporary directory must be on the test working drive");
    const QString assetPath = QDir(temporary.path()).filePath(QStringLiteral("fixture.onnx"));
    passed &= require(writeFile(assetPath, QByteArrayLiteral("not-a-real-model-contract-fixture")),
                      "fixture asset must be written");
    QString hashError;
    const QString hash = palmprint::feature::DeepEmbeddingExtractor::sha256File(assetPath, &hashError);
    passed &= require(hash.size() == 64, "fixture SHA-256 must be computed");

    const QString manifestPath = QDir(temporary.path()).filePath(QStringLiteral("manifest.json"));
    QJsonObject active{
        {QStringLiteral("model_id"), QStringLiteral("fixture-model")},
        {QStringLiteral("model_version"), QStringLiteral("1")},
        {QStringLiteral("source_url"), QStringLiteral("https://example.invalid/original")},
        {QStringLiteral("license_spdx"), QStringLiteral("Apache-2.0")},
        {QStringLiteral("license_url"), QStringLiteral("https://example.invalid/license")},
        {QStringLiteral("training_data_license"), QStringLiteral("synthetic-fixture-only")},
        {QStringLiteral("conversion_process"), QStringLiteral("test fixture; no conversion")},
        {QStringLiteral("sha256"), hash},
        {QStringLiteral("asset_relative_path"), QStringLiteral("fixture.onnx")},
        {QStringLiteral("input_contract"), QStringLiteral("float32 NCHW [1,1,128,128]")},
        {QStringLiteral("output_contract"), QStringLiteral("float32 [1,2048]")},
        {QStringLiteral("backend"), QStringLiteral("opencv_dnn_onnx_cpu")},
        {QStringLiteral("io"), QJsonObject{
             {QStringLiteral("input_width"), 128}, {QStringLiteral("input_height"), 128},
             {QStringLiteral("input_channels"), 1}, {QStringLiteral("input_scale"), 1.0 / 255.0},
             {QStringLiteral("output_dimension"), 2048}}}
    };
    QJsonObject manifest{{QStringLiteral("schema_version"), 1},
                         {QStringLiteral("release"), QStringLiteral("v0.9.0-test")},
                         {QStringLiteral("active_model"), active}};
    passed &= require(writeFile(manifestPath, QJsonDocument(manifest).toJson()),
                      "valid manifest must be written");
    const auto ready = palmprint::feature::ModelManifestLoader::loadAndValidate(
        manifestPath, temporary.path(), palmprint::feature::FeatureMode::Fused);
    passed &= require(ready.ready() && ready.manifest.licenseSpdx == QStringLiteral("Apache-2.0") &&
                          ready.manifest.trainingDataLicense == QStringLiteral("synthetic-fixture-only"),
                      "manifest source/license/training terms/hash/contract must validate");
    QJsonObject missingLicense = active;
    missingLicense.remove(QStringLiteral("license_url"));
    manifest.insert(QStringLiteral("active_model"), missingLicense);
    writeFile(manifestPath, QJsonDocument(manifest).toJson());
    const auto missingLicenseStatus = palmprint::feature::ModelManifestLoader::loadAndValidate(
        manifestPath, temporary.path(), palmprint::feature::FeatureMode::Fused);
    passed &= require(missingLicenseStatus.state ==
                          palmprint::feature::ModelLifecycleState::ManifestInvalid,
                      "missing source/license fields must reject model activation");
    QJsonObject escapingAsset = active;
    escapingAsset.insert(QStringLiteral("asset_relative_path"), QStringLiteral("../escape.onnx"));
    manifest.insert(QStringLiteral("active_model"), escapingAsset);
    writeFile(manifestPath, QJsonDocument(manifest).toJson());
    const auto escapingAssetStatus = palmprint::feature::ModelManifestLoader::loadAndValidate(
        manifestPath, temporary.path(), palmprint::feature::FeatureMode::Fused);
    passed &= require(escapingAssetStatus.state ==
                          palmprint::feature::ModelLifecycleState::ManifestInvalid,
                      "asset path traversal must be rejected before file access");
    active.insert(QStringLiteral("sha256"), QString(64, QLatin1Char('0')));
    manifest.insert(QStringLiteral("active_model"), active);
    writeFile(manifestPath, QJsonDocument(manifest).toJson());
    const auto mismatch = palmprint::feature::ModelManifestLoader::loadAndValidate(
        manifestPath, temporary.path(), palmprint::feature::FeatureMode::Fused);
    passed &= require(mismatch.state == palmprint::feature::ModelLifecycleState::HashMismatch,
                      "model hash mismatch must reject activation");
    manifest.insert(QStringLiteral("active_model"), QJsonValue::Null);
    writeFile(manifestPath, QJsonDocument(manifest).toJson());
    const auto safe = palmprint::feature::ModelManifestLoader::loadAndValidate(
        manifestPath, temporary.path(), palmprint::feature::FeatureMode::TraditionalOnly);
    const auto refused = palmprint::feature::ModelManifestLoader::loadAndValidate(
        manifestPath, temporary.path(), palmprint::feature::FeatureMode::DeepOnly);
    passed &= require(safe.state == palmprint::feature::ModelLifecycleState::SafeDisabled &&
                          refused.state == palmprint::feature::ModelLifecycleState::NoActiveModel,
                      "no-model state must be safe by default and explicit for deep mode");

    const QString calibrationPath = QDir(temporary.path()).filePath(QStringLiteral("calibration.json"));
    writeFile(calibrationPath, calibrationJson(QStringLiteral("fused"), hash));
    const auto calibration = palmprint::evaluation::CalibrationLoader::load(
        calibrationPath, palmprint::feature::FeatureMode::Fused,
        QStringLiteral("fixture-model"), QStringLiteral("1"), hash, false);
    const auto bindingMismatch = palmprint::evaluation::CalibrationLoader::load(
        calibrationPath, palmprint::feature::FeatureMode::Fused,
        QStringLiteral("fixture-model"), QStringLiteral("2"), hash, false);
    passed &= require(calibration.valid && calibration.bindingMatches &&
                          !bindingMismatch.valid && !bindingMismatch.bindingMatches,
                      "calibration must bind model id/version/hash and reject mismatch");
    writeFile(calibrationPath, QByteArrayLiteral("{broken"));
    const auto corrupt = palmprint::evaluation::CalibrationLoader::load(
        calibrationPath, palmprint::feature::FeatureMode::TraditionalOnly, {}, {}, {}, true);
    passed &= require(!corrupt.valid && corrupt.safeFallbackUsed,
                      "corrupt config may only take explicit visible traditional fallback");
    writeFile(calibrationPath, calibrationJson(QStringLiteral("traditional-only"), {}, 1.1));
    const auto invalidThreshold = palmprint::evaluation::CalibrationLoader::load(
        calibrationPath, palmprint::feature::FeatureMode::TraditionalOnly, {}, {}, {}, false);
    passed &= require(!invalidThreshold.valid, "threshold outside [0,1] must be rejected");

    const std::vector<palmprint::evaluation::VerificationScore> scores{
        {true, 0.90}, {true, 0.80}, {true, 0.70},
        {false, 0.60}, {false, 0.40}, {false, 0.20}};
    const auto verification = palmprint::evaluation::Metrics::verification(scores);
    passed &= require(verification.valid && verification.genuineCount == 3 &&
                          verification.impostorCount == 3 && !verification.roc.empty() &&
                          verification.eer >= 0.0 && verification.eer <= 1.0,
                      "ROC/FAR/FRR/EER fixture must be deterministic and bounded");
    bool boundaryFound = false;
    for (const auto& point : verification.roc) {
        if (point.threshold == 0.70) {
            boundaryFound = boundaryFound || point.frr == 0.0;
        }
    }
    passed &= require(boundaryFound, "score equal to threshold must be accepted at boundary");

    const std::vector<palmprint::evaluation::IdentificationProbe> probes{
        {QStringLiteral("q1"), QStringLiteral("u1"), true,
         {{QStringLiteral("u2"), 0.7}, {QStringLiteral("u1"), 0.9}, {QStringLiteral("u3"), 0.6}}},
        {QStringLiteral("q2"), QStringLiteral("u3"), true,
         {{QStringLiteral("u1"), 0.8}, {QStringLiteral("u2"), 0.75}, {QStringLiteral("u3"), 0.7}}},
        {QStringLiteral("q3"), {}, false,
         {{QStringLiteral("u1"), 0.4}, {QStringLiteral("u2"), 0.3}}}};
    const auto identification = palmprint::evaluation::Metrics::identification(probes, 0.5);
    passed &= require(identification.valid && identification.rank1 == 0.5 &&
                          identification.top3 == 1.0 && identification.unknownRejectionRate == 1.0,
                      "Rank-1/Top-3/unknown fixture must be computed correctly");

    std::vector<palmprint::evaluation::DatasetSample> cleanSamples{
        {QStringLiteral("s1"), QStringLiteral("p1"), QStringLiteral("left"),
         QStringLiteral("session1"), QStringLiteral("seq1"), QStringLiteral("train")},
        {QStringLiteral("s2"), QStringLiteral("p1"), QStringLiteral("left"),
         QStringLiteral("session2"), QStringLiteral("seq2"), QStringLiteral("test")}};
    passed &= require(palmprint::evaluation::Metrics::checkLeakage(cleanSamples).valid,
                      "independent session/sequence split must pass leakage check");
    cleanSamples.push_back({QStringLiteral("s3"), QStringLiteral("p1"), QStringLiteral("left"),
                            QStringLiteral("session1"), QStringLiteral("seq1"), QStringLiteral("test")});
    passed &= require(!palmprint::evaluation::Metrics::checkLeakage(cleanSamples).valid,
                      "same subject/hand/session/sequence across splits must be rejected");
    const QJsonObject summary = palmprint::evaluation::Metrics::privacySafeSummary(
        verification, identification, QStringLiteral("fixture"), QStringLiteral("synthetic_fixture"));
    const QByteArray serialized = QJsonDocument(summary).toJson();
    passed &= require(!serialized.contains("p1") && !serialized.contains("q1") &&
                          summary.value(QStringLiteral("contains_images_roi_features_or_pii")).toBool() == false,
                      "summary must omit subject/probe/image/ROI/feature identifiers and PII");

    if (passed) {
        std::cout << "PASS: v0.9 model manifest/hash/license contract, calibration binding/fallback, "
                     "threshold boundaries, ROC/FAR/FRR/EER, Rank-k, leakage and privacy output verified.\n";
        return 0;
    }
    return 1;
}
