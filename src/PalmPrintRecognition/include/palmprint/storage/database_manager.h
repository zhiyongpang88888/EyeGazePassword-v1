#pragma once

#include <QByteArray>
#include <QString>

#include <optional>
#include <vector>

namespace palmprint::storage {

struct UserRecord {
    qint64 id = 0;
    QString name;
    QString externalId;
    QString createdAt;
    QString updatedAt;
};

struct PalmTemplateRecord {
    qint64 id = 0;
    qint64 userId = 0;
    QString handSide;
    QString templateType;
    QByteArray featureData;
    int algorithmVersion = 0;
    int featureDimension = 0;
    int featureFormatVersion = 0;
    double qualityScore = 0.0;
    QString captureSession;
    QString qualityJson;
    QString roiTransformJson;
    bool active = true;
    QString createdAt;
};

struct RecognitionLogRecord {
    qint64 id = 0;
    QString mode = QStringLiteral("verification");
    std::optional<qint64> claimedUserId;
    std::optional<qint64> matchedUserId;
    QString claimedUserName;
    QString matchedUserName;
    QString handSide;
    double score = 0.0;
    double threshold = 0.0;
    bool accepted = false;
    double elapsedMilliseconds = 0.0;
    int algorithmVersion = 0;
    int templateCount = 0;
    int candidateUserCount = 0;
    QString topKJson = QStringLiteral("[]");
    QString failureReason;
    QString createdAt;
};

class DatabaseManager final {
public:
    static constexpr int LatestSchemaVersion = 3;

    DatabaseManager();
    ~DatabaseManager();
    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    bool initialize(const QString& databasePath, QString* errorMessage = nullptr);
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] QString databasePath() const;
    [[nodiscard]] int schemaVersion(QString* errorMessage = nullptr) const;

    bool createUser(const QString& name, const QString& externalId,
                    qint64* userId, QString* errorMessage = nullptr);
    bool updateUser(qint64 userId, const QString& name, const QString& externalId,
                    QString* errorMessage = nullptr);
    bool deleteUser(qint64 userId, QString* errorMessage = nullptr);
    [[nodiscard]] std::vector<UserRecord> listUsers(
        const QString& searchText = {}, QString* errorMessage = nullptr) const;
    [[nodiscard]] std::optional<UserRecord> userById(
        qint64 userId, QString* errorMessage = nullptr) const;

    bool insertTemplate(const PalmTemplateRecord& record, qint64* templateId,
                        QString* errorMessage = nullptr);
    [[nodiscard]] std::vector<PalmTemplateRecord> listTemplates(
        qint64 userId, const QString& handSide = {}, bool activeOnly = true,
        QString* errorMessage = nullptr) const;
    [[nodiscard]] std::vector<PalmTemplateRecord> listTemplatesByHandSide(
        const QString& handSide, bool activeOnly = true,
        QString* errorMessage = nullptr) const;
    [[nodiscard]] std::optional<PalmTemplateRecord> templateById(
        qint64 templateId, QString* errorMessage = nullptr) const;
    bool setTemplateActive(qint64 templateId, qint64 userId, bool active,
                           QString* errorMessage = nullptr);

    bool insertRecognitionLog(const RecognitionLogRecord& record,
                              qint64* logId = nullptr,
                              QString* errorMessage = nullptr);
    [[nodiscard]] std::vector<RecognitionLogRecord> listRecognitionLogs(
        int limit = 100, QString* errorMessage = nullptr) const;

private:
    void close();
    QString connectionName_;
    QString databasePath_;
};

}  // namespace palmprint::storage
