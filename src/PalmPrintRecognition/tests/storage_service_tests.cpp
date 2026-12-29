#include "palmprint/core/app_paths.h"
#include "palmprint/quality/registration_quality.h"
#include "palmprint/service/identity_service.h"
#include "palmprint/service/roi_feature_pipeline.h"
#include "palmprint/storage/database_manager.h"
#include "palmprint/storage/feature_serializer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>
#include <iostream>

namespace {

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

QString uniqueConnection(const QString& prefix) {
    return prefix + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool createLegacyDatabase(const QString& path, bool brokenTemplateObject = false) {
    const QString connection = uniqueConnection(QStringLiteral("legacy_"));
    bool ok = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        ok = database.open();
        QSqlQuery query(database);
        ok = ok && query.exec(QStringLiteral(
            "CREATE TABLE users(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, "
            "student_or_external_id TEXT UNIQUE, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
            "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
        if (brokenTemplateObject) {
            ok = ok && query.exec(QStringLiteral(
                "CREATE VIEW palm_templates AS SELECT id, name AS feature_data FROM users"));
        } else {
            ok = ok && query.exec(QStringLiteral(
                "CREATE TABLE palm_templates(id INTEGER PRIMARY KEY AUTOINCREMENT, "
                "user_id INTEGER NOT NULL, hand_side TEXT NOT NULL, template_type TEXT NOT NULL, "
                "feature_data BLOB NOT NULL, quality_score REAL, source_image_path TEXT, "
                "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
                "FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE)"));
        }
        ok = ok && query.exec(QStringLiteral(
            "CREATE TABLE recognition_logs(id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "mode TEXT NOT NULL, claimed_user_id INTEGER, matched_user_id INTEGER, "
            "hand_side TEXT, score REAL, threshold REAL, accepted INTEGER NOT NULL DEFAULT 0, "
            "elapsed_ms REAL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"));
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return ok;
}

bool createVersion2Database(const QString& path, bool brokenRecognitionObject = false) {
    const QString connection = uniqueConnection(QStringLiteral("v2_"));
    bool ok = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        ok = database.open();
        QSqlQuery query(database);
        QStringList statements = {
            QStringLiteral("CREATE TABLE users(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, "
                           "student_or_external_id TEXT UNIQUE, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
                           "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"),
            QStringLiteral("CREATE TABLE palm_templates(id INTEGER PRIMARY KEY AUTOINCREMENT, "
                           "user_id INTEGER NOT NULL, hand_side TEXT NOT NULL, template_type TEXT NOT NULL, "
                           "feature_data BLOB NOT NULL, quality_score REAL, source_image_path TEXT, "
                           "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, algorithm_version INTEGER NOT NULL DEFAULT 1, "
                           "feature_dimension INTEGER NOT NULL DEFAULT 0, feature_format_version INTEGER NOT NULL DEFAULT 1, "
                           "capture_session TEXT, quality_json TEXT NOT NULL DEFAULT '{}', roi_transform_json TEXT, "
                           "active INTEGER NOT NULL DEFAULT 1, FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE)"),
            QStringLiteral("CREATE TABLE schema_version(id INTEGER PRIMARY KEY, version INTEGER NOT NULL, "
                           "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"),
            QStringLiteral("INSERT INTO schema_version(id, version) VALUES(1, 2)")
        };
        statements.insert(2, brokenRecognitionObject
            ? QStringLiteral("CREATE VIEW recognition_logs AS SELECT id, 'verification' AS mode, "
                             "NULL AS claimed_user_id, NULL AS matched_user_id, NULL AS hand_side, "
                             "0.0 AS score, 0.0 AS threshold, 0 AS accepted, 0.0 AS elapsed_ms, "
                             "created_at, 1 AS algorithm_version, 0 AS template_count, "
                             "NULL AS failure_reason FROM users")
            : QStringLiteral("CREATE TABLE recognition_logs(id INTEGER PRIMARY KEY AUTOINCREMENT, "
                             "mode TEXT NOT NULL, claimed_user_id INTEGER, matched_user_id INTEGER, hand_side TEXT, "
                             "score REAL, threshold REAL, accepted INTEGER NOT NULL DEFAULT 0, elapsed_ms REAL, "
                             "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, algorithm_version INTEGER NOT NULL DEFAULT 1, "
                             "template_count INTEGER NOT NULL DEFAULT 0, failure_reason TEXT)"));
        for (const auto& statement : statements) ok = ok && query.exec(statement);
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return ok;
}

int rawSchemaVersion(const QString& path) {
    const QString connection = uniqueConnection(QStringLiteral("raw_version_"));
    int version = -1;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        if (database.open()) {
            QSqlQuery query(database);
            if (query.exec(QStringLiteral("SELECT version FROM schema_version WHERE id = 1")) &&
                query.next()) {
                version = query.value(0).toInt();
            }
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return version;
}

bool tableHasColumn(const QString& path, const QString& table, const QString& column) {
    const QString connection = uniqueConnection(QStringLiteral("column_"));
    bool found = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        if (database.open()) {
            QSqlQuery query(database);
            if (query.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
                while (query.next()) found = found || query.value(1).toString() == column;
            }
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return found;
}

bool tableExists(const QString& path, const QString& table) {
    const QString connection = uniqueConnection(QStringLiteral("table_"));
    bool found = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        if (database.open()) {
            found = database.tables(QSql::Tables).contains(table);
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return found;
}

bool updateTemplateMetadata(const QString& path, qint64 templateId,
                            const QString& assignment) {
    const QString connection = uniqueConnection(QStringLiteral("tamper_"));
    bool ok = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        if (database.open()) {
            QSqlQuery query(database);
            query.prepare(QStringLiteral("UPDATE palm_templates SET %1 WHERE id = ?").arg(assignment));
            query.addBindValue(templateId);
            ok = query.exec() && query.numRowsAffected() == 1;
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return ok;
}

cv::Mat makeRoi(int variant) {
    cv::Mat image(256, 256, CV_8UC3, cv::Scalar(105, 105, 105));
    const int cell = variant == 0 ? 12 : 17;
    for (int row = 0; row < image.rows; ++row) {
        for (int column = 0; column < image.cols; ++column) {
            const bool high = ((row / cell) + (column / (cell + variant + 1))) % 2 == 0;
            const unsigned char value = high ? static_cast<unsigned char>(180 - variant * 10)
                                             : static_cast<unsigned char>(55 + variant * 12);
            image.at<cv::Vec3b>(row, column) = cv::Vec3b(value, value, value);
        }
    }
    cv::line(image, cv::Point(5, 40 + variant * 15),
             cv::Point(250, 210 - variant * 12), cv::Scalar(240, 240, 240), 5);
    cv::circle(image, cv::Point(80 + variant * 45, 170 - variant * 20),
               23 + variant * 4, cv::Scalar(25, 25, 25), 4);
    return image;
}

}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    QTemporaryDir temporaryDirectory(
        QDir::current().filePath(QStringLiteral("palmprint-storage-tests-XXXXXX")));
    if (!require(temporaryDirectory.isValid(), "temporary directory must be available")) return 1;
    bool passed = true;

    const auto configuredIdentityOptions = palmprint::service::IdentityService::loadOptions(
        palmprint::core::AppPaths::defaultConfigPath());
    passed &= require(std::abs(configuredIdentityOptions.minimumIdentificationQuality - 0.35) < 1e-9 &&
                          std::abs(configuredIdentityOptions.identificationThreshold - 0.72) < 1e-9 &&
                          configuredIdentityOptions.identificationTopK == 3,
                      "identification quality, threshold, and Top-K must load from config");

    const QString legacyPath = QDir(temporaryDirectory.path()).filePath(QStringLiteral("legacy.db"));
    passed &= require(createLegacyDatabase(legacyPath), "legacy v1 database must be created");
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(database.initialize(legacyPath, &error), "legacy schema migration must succeed");
        if (!error.isEmpty()) std::cerr << error.toLocal8Bit().constData() << '\n';
        passed &= require(database.schemaVersion() == 3, "migrated schema version must be 3");
    }
    passed &= require(tableHasColumn(legacyPath, QStringLiteral("palm_templates"),
                                     QStringLiteral("algorithm_version")),
                      "migration must add template algorithm version");
    passed &= require(tableHasColumn(legacyPath, QStringLiteral("recognition_logs"),
                                     QStringLiteral("failure_reason")),
                      "migration must add recognition failure reason");
    passed &= require(tableHasColumn(legacyPath, QStringLiteral("recognition_logs"),
                                     QStringLiteral("top_k_json")),
                      "migration must add identification Top-K storage");

    const QString v2Path = QDir(temporaryDirectory.path()).filePath(QStringLiteral("schema-v2.db"));
    passed &= require(createVersion2Database(v2Path), "schema v2 fixture must be created");
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(database.initialize(v2Path, &error),
                          "v0.5.x schema v2 database must upgrade to v3");
        passed &= require(database.schemaVersion() == 3,
                          "upgraded v0.5.x database must report schema v3");
    }
    passed &= require(tableHasColumn(v2Path, QStringLiteral("recognition_logs"),
                                     QStringLiteral("candidate_user_count")) &&
                          tableHasColumn(v2Path, QStringLiteral("recognition_logs"),
                                         QStringLiteral("top_k_json")),
                      "schema v2 to v3 migration must add both identification fields");

    const QString v3RollbackPath = QDir(temporaryDirectory.path()).filePath(
        QStringLiteral("schema-v3-rollback.db"));
    passed &= require(createVersion2Database(v3RollbackPath, true),
                      "broken schema v2 fixture must be created");
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(!database.initialize(v3RollbackPath, &error) && !error.isEmpty(),
                          "failing v2 to v3 migration must report an error");
    }
    passed &= require(rawSchemaVersion(v3RollbackPath) == 2 &&
                          !tableHasColumn(v3RollbackPath, QStringLiteral("recognition_logs"),
                                          QStringLiteral("candidate_user_count")),
                      "failed v2 to v3 migration must roll back fields and schema version");

    const QString rollbackPath = QDir(temporaryDirectory.path()).filePath(QStringLiteral("rollback.db"));
    passed &= require(createLegacyDatabase(rollbackPath, true),
                      "broken legacy database fixture must be created");
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(!database.initialize(rollbackPath, &error) && !error.isEmpty(),
                          "failing migration must report an error");
    }
    passed &= require(!tableExists(rollbackPath, QStringLiteral("schema_version")),
                      "failed migration must roll back schema_version creation");

    const QString futurePath = QDir(temporaryDirectory.path()).filePath(QStringLiteral("future.db"));
    {
        const QString connection = uniqueConnection(QStringLiteral("future_"));
        QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        raw.setDatabaseName(futurePath);
        passed &= require(raw.open(), "future schema fixture must open");
        QSqlQuery query(raw);
        passed &= require(query.exec(QStringLiteral(
                                  "CREATE TABLE schema_version(id INTEGER PRIMARY KEY, version INTEGER NOT NULL)")) &&
                              query.exec(QStringLiteral("INSERT INTO schema_version VALUES(1, 999)")),
                          "future schema fixture must be written");
        raw.close(); raw = QSqlDatabase(); QSqlDatabase::removeDatabase(connection);
    }
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(!database.initialize(futurePath, &error) && error.contains(QStringLiteral("不兼容")),
                          "future schema version must be rejected explicitly");
    }

    const QString malformedPath = QDir(temporaryDirectory.path()).filePath(QStringLiteral("malformed-v3.db"));
    {
        const QString connection = uniqueConnection(QStringLiteral("malformed_"));
        QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        raw.setDatabaseName(malformedPath);
        passed &= require(raw.open(), "malformed schema fixture must open");
        QSqlQuery query(raw);
        passed &= require(query.exec(QStringLiteral(
                                  "CREATE TABLE schema_version(id INTEGER PRIMARY KEY, version INTEGER NOT NULL)")) &&
                              query.exec(QStringLiteral("INSERT INTO schema_version VALUES(1, 3)")),
                          "malformed schema fixture must be written");
        raw.close(); raw = QSqlDatabase(); QSqlDatabase::removeDatabase(connection);
    }
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(!database.initialize(malformedPath, &error) &&
                              error.contains(QStringLiteral("缺少")),
                          "schema v3 with missing tables must be rejected explicitly");
    }

    const QString corruptPath = QDir(temporaryDirectory.path()).filePath(QStringLiteral("corrupt.db"));
    {
        QFile file(corruptPath);
        passed &= require(file.open(QIODevice::WriteOnly), "corrupt database fixture must open");
        file.write("not-a-sqlite-database\x01\x02", 24);
    }
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(!database.initialize(corruptPath, &error) && !error.isEmpty(),
                          "corrupt database must fail explicitly");
    }

    const QString databasePath = QDir(temporaryDirectory.path()).filePath(QStringLiteral("identity.db"));
    qint64 primaryUserId = 0;
    qint64 leftTemplateA = 0;
    {
        palmprint::storage::DatabaseManager database;
        QString error;
        passed &= require(database.initialize(databasePath, &error), "fresh v3 database must initialize");
        passed &= require(database.createUser(QStringLiteral("测试用户"), QStringLiteral("S001"),
                                               &primaryUserId, &error),
                          "user creation must succeed");
        qint64 duplicateExternalIdUser = 0;
        passed &= require(!database.createUser(QStringLiteral("重复编号"), QStringLiteral("S001"),
                                                &duplicateExternalIdUser, &error),
                          "duplicate external id must fail transactionally");
        passed &= require(database.updateUser(primaryUserId, QStringLiteral("测试用户甲"),
                                               QStringLiteral("S001"), &error),
                          "user edit must succeed");
        const auto search = database.listUsers(QStringLiteral("用户甲"), &error);
        passed &= require(search.size() == 1 && search.front().id == primaryUserId,
                          "user search must find edited user");

        const auto pipelineOptions = palmprint::service::RoiFeaturePipeline::loadOptions(
            palmprint::core::AppPaths::defaultConfigPath());
        palmprint::service::RoiFeaturePipeline pipeline(pipelineOptions);
        const auto processed = pipeline.process(makeRoi(0));
        passed &= require(processed.ok(), "synthetic ROI feature extraction must succeed");
        if (processed.ok()) {
            QString serializationError;
            const QByteArray blob = palmprint::storage::FeatureSerializer::serialize(
                processed.features, palmprint::service::RoiFeaturePipeline::LegacyAlgorithmVersion,
                &serializationError);
            const auto roundTrip = palmprint::storage::FeatureSerializer::deserialize(blob);
            passed &= require(roundTrip.ok() &&
                                  roundTrip.formatVersion ==
                                      palmprint::storage::FeatureSerializer::LegacyFormatVersion &&
                                  roundTrip.mode ==
                                      palmprint::feature::FeatureMode::TraditionalOnly,
                              "legacy PPF1 round-trip must remain readable as traditional-only");
            passed &= require(roundTrip.features.lbp.values == processed.features.lbp.values &&
                                  roundTrip.features.gabor.values == processed.features.gabor.values &&
                                  roundTrip.features.hog.values == processed.features.hog.values,
                              "round-trip feature values must be exact");
            QByteArray truncated = blob.left(blob.size() / 2);
            passed &= require(!palmprint::storage::FeatureSerializer::deserialize(truncated).ok(),
                              "truncated feature blob must fail");
            const QByteArray ppf2 = palmprint::storage::FeatureSerializer::serializeV2(
                processed.features, std::nullopt,
                palmprint::feature::FeatureMode::TraditionalOnly,
                {}, {}, {}, palmprint::service::RoiFeaturePipeline::AlgorithmVersion,
                &serializationError);
            const auto ppf2RoundTrip =
                palmprint::storage::FeatureSerializer::deserialize(ppf2);
            passed &= require(ppf2RoundTrip.ok() &&
                                  ppf2RoundTrip.formatVersion ==
                                      palmprint::storage::FeatureSerializer::FormatVersion &&
                                  !ppf2RoundTrip.deep.has_value(),
                              "PPF2 traditional-only round-trip must succeed without a deep segment");
            palmprint::feature::FeatureVector deep;
            deep.type = QStringLiteral("deep");
            deep.algorithmVersion = palmprint::feature::DeepEmbeddingExtractor::AlgorithmVersion;
            deep.values = {0.5F, 0.5F, 0.5F, 0.5F};
            const QByteArray fusedPpf2 = palmprint::storage::FeatureSerializer::serializeV2(
                processed.features, deep, palmprint::feature::FeatureMode::Fused,
                QStringLiteral("test-model"), QStringLiteral("1"), QString(64, QLatin1Char('a')),
                palmprint::service::RoiFeaturePipeline::AlgorithmVersion,
                &serializationError);
            const auto fusedRoundTrip =
                palmprint::storage::FeatureSerializer::deserialize(fusedPpf2);
            passed &= require(fusedRoundTrip.ok() && fusedRoundTrip.deep.has_value() &&
                                  fusedRoundTrip.deep->values == deep.values &&
                                  fusedRoundTrip.modelId == QStringLiteral("test-model") &&
                                  palmprint::storage::FeatureSerializer::totalDimension(
                                      fusedRoundTrip) == 12904,
                              "PPF2 fused round-trip must preserve deep data and model identity");
        }

        palmprint::service::IdentityServiceOptions serviceOptions;
        serviceOptions.minimumRegistrationQuality = 0.35;
        serviceOptions.minimumIdentificationQuality = 0.35;
        serviceOptions.duplicateTemplateThreshold = 0.985;
        serviceOptions.verificationThreshold = 0.70;
        serviceOptions.identificationThreshold = 0.70;
        serviceOptions.identificationTopK = 3;
        palmprint::service::IdentityService identity(
            database, palmprint::service::RoiFeaturePipeline(pipelineOptions), serviceOptions);

        const auto clearPalmQuality =
            palmprint::quality::RegistrationQualityEvaluator::evaluate(makeRoi(0));
        cv::Mat blurredPalm;
        cv::GaussianBlur(makeRoi(0), blurredPalm, cv::Size(101, 101), 30.0);
        const auto blurredPalmQuality =
            palmprint::quality::RegistrationQualityEvaluator::evaluate(blurredPalm);
        const auto overexposedPalmQuality =
            palmprint::quality::RegistrationQualityEvaluator::evaluate(
                cv::Mat(256, 256, CV_8UC3, cv::Scalar::all(252)));
        std::cout << "Registration ROI quality clear/blurred/overexposed: "
                  << clearPalmQuality.overallScore << '/'
                  << blurredPalmQuality.overallScore << '/'
                  << overexposedPalmQuality.overallScore
                  << ", sharpness=" << clearPalmQuality.sharpness
                  << ", contrast=" << clearPalmQuality.localContrast
                  << ", blurred-sharpness=" << blurredPalmQuality.sharpness
                  << ", blurred-contrast=" << blurredPalmQuality.localContrast << '\n';
        passed &= require(clearPalmQuality.acceptable &&
                              clearPalmQuality.overallScore >= 0.35,
                          "clear palm ROI must pass the ROI-specific quality gate");
        passed &= require(!blurredPalmQuality.acceptable &&
                              blurredPalmQuality.overallScore < clearPalmQuality.overallScore,
                          "strongly blurred palm ROI must fail below the clear ROI");
        passed &= require(!overexposedPalmQuality.acceptable,
                          "overexposed palm ROI must fail explicitly");

        const auto lowQuality = identity.registerTemplate(
            primaryUserId, palmprint::service::PalmSide::Left,
            cv::Mat(256, 256, CV_8UC3, cv::Scalar::all(0)));
        passed &= require(!lowQuality.success && !lowQuality.errorMessage.isEmpty(),
                          "low-quality registration must be rejected");

        const auto firstLeft = identity.registerTemplate(
            primaryUserId, palmprint::service::PalmSide::Left, makeRoi(0),
            QStringLiteral("session-1"));
        passed &= require(firstLeft.success, "first left-hand template must register");
        leftTemplateA = firstLeft.templateId;
        const auto duplicate = identity.registerTemplate(
            primaryUserId, palmprint::service::PalmSide::Left, makeRoi(0),
            QStringLiteral("session-1-repeat"));
        passed &= require(!duplicate.success && duplicate.errorMessage.contains(QStringLiteral("重复")),
                          "duplicate template must be rejected");
        const auto secondLeft = identity.registerTemplate(
            primaryUserId, palmprint::service::PalmSide::Left, makeRoi(1),
            QStringLiteral("session-2"));
        passed &= require(secondLeft.success, "second independent left template must register");
        const auto firstRight = identity.registerTemplate(
            primaryUserId, palmprint::service::PalmSide::Right, makeRoi(0),
            QStringLiteral("session-1"));
        passed &= require(firstRight.success,
                          "same image may register independently for the other hand side");

        const auto leftTemplates = database.listTemplates(primaryUserId, QStringLiteral("left"));
        const auto rightTemplates = database.listTemplates(primaryUserId, QStringLiteral("right"));
        passed &= require(leftTemplates.size() == 2 && rightTemplates.size() == 1,
                          "left/right isolation and multiple templates must persist");
        passed &= require(leftTemplates.front().featureFormatVersion ==
                              palmprint::storage::FeatureSerializer::FormatVersion &&
                              leftTemplates.front().templateType == QStringLiteral("traditional-only"),
                          "new registrations must persist explicit PPF2 mode metadata");

        passed &= require(database.setTemplateActive(secondLeft.templateId, primaryUserId,
                                                     false, &error),
                          "an enrolled template must be recoverably deactivated");
        passed &= require(database.listTemplates(primaryUserId, QStringLiteral("left"), true,
                                                 &error).size() == 1 &&
                              database.listTemplates(primaryUserId, QStringLiteral("left"), false,
                                                     &error).size() == 2,
                          "inactive templates must remain auditable but leave the active gallery");
        const auto inactiveExcluded = identity.verify(
            primaryUserId, palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(inactiveExcluded.completed && inactiveExcluded.accepted &&
                              inactiveExcluded.templateCount == 1,
                          "1:1 must exclude a deactivated template");
        passed &= require(!database.setTemplateActive(secondLeft.templateId, 999999, true,
                                                      &error),
                          "template state updates must be scoped to the owning user");
        passed &= require(database.setTemplateActive(secondLeft.templateId, primaryUserId,
                                                     true, &error) &&
                              database.listTemplates(primaryUserId, QStringLiteral("left"), true,
                                                     &error).size() == 2,
                          "a deactivated template must be recoverably restored");

        const auto verification = identity.verify(
            primaryUserId, palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(verification.completed && verification.accepted &&
                              verification.templateCount == 2 && verification.userScore >= 0.99,
                          "1:1 verification must aggregate only declared user/side templates");
        const auto noTemplates = identity.verify(
            primaryUserId, palmprint::service::PalmSide::Right, makeRoi(2));
        passed &= require(noTemplates.templateCount == 1,
                          "right-hand verification must not read left templates");

        auto strictOptions = serviceOptions;
        strictOptions.verificationThreshold = 0.999999;
        palmprint::service::IdentityService strictIdentity(
            database, palmprint::service::RoiFeaturePipeline(pipelineOptions), strictOptions);
        const auto rejected = strictIdentity.verify(
            primaryUserId, palmprint::service::PalmSide::Left, makeRoi(2));
        passed &= require(rejected.completed && !rejected.accepted &&
                              rejected.userScore < rejected.threshold,
                          "below-threshold 1:1 query must produce an explicit rejection");
        const auto invalidQuery = identity.verify(
            primaryUserId, palmprint::service::PalmSide::Left, cv::Mat{});
        passed &= require(!invalidQuery.completed && !invalidQuery.errorMessage.isEmpty(),
                          "empty 1:1 query must fail explicitly and not fabricate a score");
        const auto blurredVerification = identity.verify(
            primaryUserId, palmprint::service::PalmSide::Left, blurredPalm);
        passed &= require(!blurredVerification.completed &&
                              blurredVerification.quality.hardFailure &&
                              blurredVerification.errorMessage.contains(QStringLiteral("PQ1")),
                          "1:1 verification must use the same PQ1 quality gate as registration");

        qint64 noTemplateUserId = 0;
        passed &= require(database.createUser(QStringLiteral("无模板用户"), {},
                                               &noTemplateUserId, &error),
                          "no-template user fixture must be created");
        const auto missingEnrollment = identity.verify(
            noTemplateUserId, palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(!missingEnrollment.completed && missingEnrollment.templateCount == 0 &&
                              missingEnrollment.errorMessage.contains(QStringLiteral("无有效模板")),
                          "verification without enrollment must fail explicitly");

        qint64 secondUserId = 0;
        qint64 thirdUserId = 0;
        qint64 rightOnlyUserId = 0;
        passed &= require(database.createUser(QStringLiteral("候选用户乙"), QStringLiteral("S002"),
                                               &secondUserId, &error) &&
                              database.createUser(QStringLiteral("候选用户丙"), QStringLiteral("S003"),
                                                  &thirdUserId, &error) &&
                              database.createUser(QStringLiteral("仅右手用户"), QStringLiteral("S004"),
                                                  &rightOnlyUserId, &error),
                          "identification gallery users must be created");
        passed &= require(identity.registerTemplate(
                              secondUserId, palmprint::service::PalmSide::Left, makeRoi(2),
                              QStringLiteral("gallery-a")).success &&
                              identity.registerTemplate(
                                  thirdUserId, palmprint::service::PalmSide::Left, makeRoi(3),
                                  QStringLiteral("gallery-b")).success &&
                              identity.registerTemplate(
                                  rightOnlyUserId, palmprint::service::PalmSide::Right, makeRoi(0),
                                  QStringLiteral("gallery-right")).success,
                          "three identification gallery templates must register");

        const auto identification = identity.identify(
            palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(identification.completed && identification.identified &&
                              !identification.unknown &&
                              identification.topCandidates.size() == 3 &&
                              identification.topCandidates.front().userId == primaryUserId &&
                              identification.topCandidates.front().bestTemplateId == leftTemplateA &&
                              identification.topCandidates.front().templateCount == 2 &&
                              identification.candidateUserCount == 3 &&
                              identification.templateCount == 4,
                          "1:N must return correct Top-1/Top-3 and max-over-templates aggregation");
        bool rightOnlyLeakedIntoLeft = false;
        for (const auto& candidate : identification.topCandidates) {
            rightOnlyLeakedIntoLeft = rightOnlyLeakedIntoLeft ||
                                      candidate.userId == rightOnlyUserId;
        }
        passed &= require(!rightOnlyLeakedIntoLeft,
                          "left-hand identification must not include right-only users");

        const auto rightIdentification = identity.identify(
            palmprint::service::PalmSide::Right, makeRoi(0));
        passed &= require(rightIdentification.completed &&
                              rightIdentification.candidateUserCount == 2 &&
                              rightIdentification.templateCount == 2,
                          "right-hand identification must read only right-hand templates");
        bool leftOnlyLeakedIntoRight = false;
        for (const auto& candidate : rightIdentification.topCandidates) {
            leftOnlyLeakedIntoRight = leftOnlyLeakedIntoRight ||
                                      candidate.userId == secondUserId ||
                                      candidate.userId == thirdUserId;
        }
        passed &= require(!leftOnlyLeakedIntoRight,
                          "right-hand identification must not include left-only users");

        auto strictIdentificationOptions = serviceOptions;
        strictIdentificationOptions.identificationThreshold = 0.999999;
        palmprint::service::IdentityService strictIdentification(
            database, palmprint::service::RoiFeaturePipeline(pipelineOptions),
            strictIdentificationOptions);
        const auto unknown = strictIdentification.identify(
            palmprint::service::PalmSide::Left, makeRoi(4));
        passed &= require(unknown.completed && unknown.unknown && !unknown.identified &&
                              !unknown.topCandidates.empty() &&
                              unknown.topCandidates.front().userScore < unknown.threshold &&
                              unknown.errorMessage.contains(QStringLiteral("未知用户")),
                          "below-threshold 1:N query must reject as unknown without forced match");
        const auto lowQualityIdentification = identity.identify(
            palmprint::service::PalmSide::Left,
            cv::Mat(256, 256, CV_8UC3, cv::Scalar::all(0)));
        passed &= require(!lowQualityIdentification.completed &&
                              lowQualityIdentification.quality.hardFailure &&
                              lowQualityIdentification.errorMessage.contains(QStringLiteral("PQ1")),
                          "low-quality 1:N query must use the shared PQ1 gate explicitly");
        const auto emptyIdentification = identity.identify(
            palmprint::service::PalmSide::Left, cv::Mat{});
        passed &= require(!emptyIdentification.completed &&
                              !emptyIdentification.errorMessage.isEmpty(),
                          "empty identification query must fail explicitly");

        const auto logs = database.listRecognitionLogs();
        bool foundPersistedTopK = false;
        for (const auto& log : logs) {
            if (log.mode == QStringLiteral("identification") &&
                log.accepted && log.candidateUserCount == 3 && log.templateCount == 4) {
                const auto json = QJsonDocument::fromJson(log.topKJson.toUtf8());
                foundPersistedTopK = json.isArray() && json.array().size() == 3;
            }
        }
        passed &= require(logs.size() >= 10 && foundPersistedTopK,
                          "verification and identification Top-K logs must be written to history");

        palmprint::storage::PalmTemplateRecord invalidForeignKey;
        invalidForeignKey.userId = 999999;
        invalidForeignKey.handSide = QStringLiteral("left");
        invalidForeignKey.featureData = QByteArrayLiteral("x");
        invalidForeignKey.algorithmVersion = 1;
        invalidForeignKey.featureDimension = 1;
        invalidForeignKey.featureFormatVersion = 1;
        qint64 invalidTemplateId = 0;
        passed &= require(!database.insertTemplate(invalidForeignKey, &invalidTemplateId, &error),
                          "foreign key violation must reject template insert");

        qint64 disposableUserId = 0;
        passed &= require(database.createUser(QStringLiteral("待删除用户"), {},
                                               &disposableUserId, &error),
                          "disposable user must be created");
        const auto disposableTemplate = identity.registerTemplate(
            disposableUserId, palmprint::service::PalmSide::Left, makeRoi(2));
        passed &= require(disposableTemplate.success, "disposable template must register");
        passed &= require(database.deleteUser(disposableUserId, &error),
                          "confirmed user deletion storage operation must succeed");
        passed &= require(database.listTemplates(disposableUserId).empty(),
                          "user deletion must cascade to templates");
    }

    const QString emptyGalleryPath = QDir(temporaryDirectory.path()).filePath(
        QStringLiteral("empty-gallery.db"));
    {
        palmprint::storage::DatabaseManager emptyGallery;
        QString error;
        passed &= require(emptyGallery.initialize(emptyGalleryPath, &error),
                          "empty gallery database must initialize");
        const auto pipelineOptions = palmprint::service::RoiFeaturePipeline::loadOptions(
            palmprint::core::AppPaths::defaultConfigPath());
        palmprint::service::IdentityService identity(
            emptyGallery, palmprint::service::RoiFeaturePipeline(pipelineOptions));
        const auto noGallery = identity.identify(
            palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(!noGallery.completed && noGallery.templateCount == 0 &&
                              noGallery.errorMessage.contains(QStringLiteral("没有")),
                          "identification without same-side templates must fail explicitly");
        const auto logs = emptyGallery.listRecognitionLogs();
        passed &= require(logs.size() == 1 &&
                              logs.front().mode == QStringLiteral("identification") &&
                              !logs.front().failureReason.isEmpty(),
                          "no-gallery identification failure must be logged");
    }

    {
        palmprint::storage::DatabaseManager restarted;
        QString error;
        passed &= require(restarted.initialize(databasePath, &error),
                          "database must reopen after simulated restart");
        const auto pipelineOptions = palmprint::service::RoiFeaturePipeline::loadOptions(
            palmprint::core::AppPaths::defaultConfigPath());
        palmprint::service::IdentityService identity(
            restarted, palmprint::service::RoiFeaturePipeline(pipelineOptions));
        const auto restored = identity.loadTemplateFeatures(leftTemplateA, &error);
        passed &= require(restored.has_value() && restored->lbp.values.size() == 3776 &&
                              restored->gabor.values.size() == 1024 &&
                              restored->hog.values.size() == 8100,
                          "templates must deserialize with dimensions after restart");
        const auto persistedLogs = restarted.listRecognitionLogs();
        bool foundIdentificationAfterRestart = false;
        for (const auto& log : persistedLogs) {
            foundIdentificationAfterRestart = foundIdentificationAfterRestart ||
                                              log.mode == QStringLiteral("identification");
        }
        passed &= require(foundIdentificationAfterRestart,
                          "identification logs must persist across database restart");

        passed &= require(updateTemplateMetadata(databasePath, leftTemplateA,
                                                  QStringLiteral("algorithm_version = 999")),
                          "template version tamper fixture must update");
        error.clear();
        passed &= require(!identity.loadTemplateFeatures(leftTemplateA, &error) &&
                              error.contains(QStringLiteral("不兼容")),
                          "incompatible template algorithm version must be rejected");
        const auto incompatibleVersionIdentification = identity.identify(
            palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(!incompatibleVersionIdentification.completed &&
                              incompatibleVersionIdentification.errorMessage.contains(
                                  QStringLiteral("不兼容")),
                          "1:N must reject incompatible template algorithm versions");
        passed &= require(updateTemplateMetadata(databasePath, leftTemplateA,
                                                  QStringLiteral("algorithm_version = 2, feature_dimension = 1")),
                          "template dimension tamper fixture must update");
        error.clear();
        passed &= require(!identity.loadTemplateFeatures(leftTemplateA, &error) &&
                              error.contains(QStringLiteral("不兼容")),
                          "incompatible template dimension must be rejected");
        const auto incompatibleDimensionIdentification = identity.identify(
            palmprint::service::PalmSide::Left, makeRoi(0));
        passed &= require(!incompatibleDimensionIdentification.completed &&
                              incompatibleDimensionIdentification.errorMessage.contains(
                                  QStringLiteral("不兼容")),
                          "1:N must reject incompatible template dimensions");
    }

    if (passed) {
        std::cout << "PASS: schema v1/v2 migration/rollback, corrupt/future database errors, user CRUD, "
                     "foreign keys, feature round-trip, shared PQ1 registration/1:1/1:N gates, "
                     "quality/duplicate gates, hand isolation, template deactivate/restore, "
                     "multi-template 1:1 verification, Top-1/Top-3 identification, unknown rejection, "
                     "empty/low-quality/no-gallery failures, persistent logs, restart loading, and "
                     "compatibility failure paths verified.\n";
        return 0;
    }
    return 1;
}
