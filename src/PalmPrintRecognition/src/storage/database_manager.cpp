#include "palmprint/storage/database_manager.h"

#include "palmprint/core/app_paths.h"

#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace palmprint::storage {
namespace {

void setError(QString* target, const QString& message) {
    if (target != nullptr) *target = message;
}

QString queryError(const QString& action, const QSqlQuery& query) {
    return QStringLiteral("%1：%2").arg(action, query.lastError().text());
}

bool execute(QSqlQuery& query, const QString& sql, QString* errorMessage) {
    if (query.exec(sql)) return true;
    setError(errorMessage, queryError(QStringLiteral("数据库语句执行失败"), query) +
                               QStringLiteral("\nSQL：%1").arg(sql));
    return false;
}

bool tableExists(QSqlDatabase& database, const QString& name) {
    return database.tables(QSql::Tables).contains(name, Qt::CaseInsensitive);
}

QSet<QString> tableColumns(QSqlDatabase& database, const QString& table) {
    QSet<QString> columns;
    QSqlQuery query(database);
    if (query.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
        while (query.next()) columns.insert(query.value(1).toString());
    }
    return columns;
}

bool addColumnIfMissing(QSqlDatabase& database, const QString& table,
                        const QString& column, const QString& definition,
                        QString* errorMessage) {
    if (tableColumns(database, table).contains(column)) return true;
    QSqlQuery query(database);
    return execute(query,
                   QStringLiteral("ALTER TABLE %1 ADD COLUMN %2 %3")
                       .arg(table, column, definition),
                   errorMessage);
}

bool createBaseSchema(QSqlDatabase& database, QString* errorMessage) {
    const QStringList statements = {
        QStringLiteral("CREATE TABLE IF NOT EXISTS users ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, "
                       "student_or_external_id TEXT UNIQUE, "
                       "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
                       "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS palm_templates ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, user_id INTEGER NOT NULL, "
                       "hand_side TEXT NOT NULL CHECK(hand_side IN ('left', 'right')), "
                       "template_type TEXT NOT NULL DEFAULT 'traditional_fused', "
                       "feature_data BLOB NOT NULL, quality_score REAL, source_image_path TEXT, "
                       "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
                       "FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS recognition_logs ("
                       "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "mode TEXT NOT NULL CHECK(mode IN ('verification', 'identification')), "
                       "claimed_user_id INTEGER, matched_user_id INTEGER, "
                       "hand_side TEXT CHECK(hand_side IN ('left', 'right')), "
                       "score REAL, threshold REAL, accepted INTEGER NOT NULL DEFAULT 0, "
                       "elapsed_ms REAL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, "
                       "FOREIGN KEY(claimed_user_id) REFERENCES users(id) ON DELETE SET NULL, "
                       "FOREIGN KEY(matched_user_id) REFERENCES users(id) ON DELETE SET NULL)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_templates_user_hand "
                       "ON palm_templates(user_id, hand_side)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_logs_created_at "
                       "ON recognition_logs(created_at)")
    };
    QSqlQuery query(database);
    for (const QString& statement : statements) {
        if (!execute(query, statement, errorMessage)) return false;
    }
    return true;
}

bool migrateToVersion2(QSqlDatabase& database, QString* errorMessage) {
    struct ColumnMigration { const char* table; const char* column; const char* definition; };
    const ColumnMigration migrations[] = {
        {"palm_templates", "algorithm_version", "INTEGER NOT NULL DEFAULT 1"},
        {"palm_templates", "feature_dimension", "INTEGER NOT NULL DEFAULT 0"},
        {"palm_templates", "feature_format_version", "INTEGER NOT NULL DEFAULT 1"},
        {"palm_templates", "capture_session", "TEXT"},
        {"palm_templates", "quality_json", "TEXT NOT NULL DEFAULT '{}'"},
        {"palm_templates", "roi_transform_json", "TEXT"},
        {"palm_templates", "active", "INTEGER NOT NULL DEFAULT 1 CHECK(active IN (0, 1))"},
        {"recognition_logs", "algorithm_version", "INTEGER NOT NULL DEFAULT 1"},
        {"recognition_logs", "template_count", "INTEGER NOT NULL DEFAULT 0"},
        {"recognition_logs", "failure_reason", "TEXT"}
    };
    for (const auto& migration : migrations) {
        if (!addColumnIfMissing(database, QString::fromLatin1(migration.table),
                                QString::fromLatin1(migration.column),
                                QString::fromLatin1(migration.definition), errorMessage)) {
            return false;
        }
    }
    QSqlQuery query(database);
    return execute(query,
                   QStringLiteral("CREATE INDEX IF NOT EXISTS idx_templates_active_user_hand "
                                  "ON palm_templates(user_id, hand_side, active)"),
                   errorMessage);
}

bool migrateToVersion3(QSqlDatabase& database, QString* errorMessage) {
    if (!addColumnIfMissing(database, QStringLiteral("recognition_logs"),
                            QStringLiteral("candidate_user_count"),
                            QStringLiteral("INTEGER NOT NULL DEFAULT 0"), errorMessage) ||
        !addColumnIfMissing(database, QStringLiteral("recognition_logs"),
                            QStringLiteral("top_k_json"),
                            QStringLiteral("TEXT NOT NULL DEFAULT '[]'"), errorMessage)) {
        return false;
    }
    QSqlQuery query(database);
    return execute(query,
                   QStringLiteral("CREATE INDEX IF NOT EXISTS idx_templates_hand_active_user "
                                  "ON palm_templates(hand_side, active, user_id)"),
                   errorMessage);
}

bool validateSchemaV3(QSqlDatabase& database, QString* errorMessage) {
    const struct TableExpectation {
        const char* table;
        QStringList columns;
    } expectations[] = {
        {"users", {QStringLiteral("id"), QStringLiteral("name"),
                   QStringLiteral("student_or_external_id")}},
        {"palm_templates", {QStringLiteral("id"), QStringLiteral("user_id"),
                            QStringLiteral("hand_side"), QStringLiteral("feature_data"),
                            QStringLiteral("algorithm_version"),
                            QStringLiteral("feature_dimension"),
                            QStringLiteral("feature_format_version"),
                            QStringLiteral("active")}},
        {"recognition_logs", {QStringLiteral("id"), QStringLiteral("mode"),
                              QStringLiteral("algorithm_version"),
                              QStringLiteral("template_count"),
                              QStringLiteral("candidate_user_count"),
                              QStringLiteral("top_k_json"),
                              QStringLiteral("failure_reason")}},
        {"schema_version", {QStringLiteral("id"), QStringLiteral("version")}}
    };
    for (const auto& expectation : expectations) {
        const QString table = QString::fromLatin1(expectation.table);
        if (!tableExists(database, table)) {
            setError(errorMessage, QStringLiteral("schema v3 缺少数据表：%1").arg(table));
            return false;
        }
        const QSet<QString> actual = tableColumns(database, table);
        for (const QString& column : expectation.columns) {
            if (!actual.contains(column)) {
                setError(errorMessage,
                         QStringLiteral("schema v3 的 %1 缺少字段：%2").arg(table, column));
                return false;
            }
        }
    }
    return true;
}

UserRecord readUser(const QSqlQuery& query) {
    return {query.value(0).toLongLong(), query.value(1).toString(),
            query.value(2).toString(), query.value(3).toString(), query.value(4).toString()};
}

PalmTemplateRecord readTemplate(const QSqlQuery& query) {
    PalmTemplateRecord record;
    record.id = query.value(0).toLongLong();
    record.userId = query.value(1).toLongLong();
    record.handSide = query.value(2).toString();
    record.templateType = query.value(3).toString();
    record.featureData = query.value(4).toByteArray();
    record.algorithmVersion = query.value(5).toInt();
    record.featureDimension = query.value(6).toInt();
    record.featureFormatVersion = query.value(7).toInt();
    record.qualityScore = query.value(8).toDouble();
    record.captureSession = query.value(9).toString();
    record.qualityJson = query.value(10).toString();
    record.roiTransformJson = query.value(11).toString();
    record.active = query.value(12).toInt() != 0;
    record.createdAt = query.value(13).toString();
    return record;
}

}  // namespace

DatabaseManager::DatabaseManager()
    : connectionName_(QStringLiteral("palmprint_%1").arg(
          QUuid::createUuid().toString(QUuid::WithoutBraces))) {}

DatabaseManager::~DatabaseManager() { close(); }

bool DatabaseManager::initialize(const QString& databasePath, QString* errorMessage) {
    close();
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        setError(errorMessage, QStringLiteral("Qt SQLite 驱动 QSQLITE 不可用。"));
        return false;
    }
    if (!core::AppPaths::ensureParentDirectory(databasePath, errorMessage)) return false;

    QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName_);
    database.setDatabaseName(databasePath);
    if (!database.open()) {
        setError(errorMessage, QStringLiteral("无法打开 SQLite 数据库：%1\n原因：%2")
                                   .arg(databasePath, database.lastError().text()));
        database = QSqlDatabase();
        QSqlDatabase::removeDatabase(connectionName_);
        return false;
    }
    QSqlQuery query(database);
    if (!execute(query, QStringLiteral("PRAGMA foreign_keys = ON"), errorMessage)) {
        close(); return false;
    }
    if (!query.exec(QStringLiteral("PRAGMA quick_check")) || !query.next() ||
        query.value(0).toString() != QStringLiteral("ok")) {
        setError(errorMessage, QStringLiteral("数据库完整性检查失败，文件可能损坏：%1")
                                   .arg(query.lastError().text()));
        close(); return false;
    }
    if (!database.transaction()) {
        setError(errorMessage, QStringLiteral("无法启动 schema 迁移事务：%1")
                                   .arg(database.lastError().text()));
        close(); return false;
    }

    int currentVersion = 0;
    if (tableExists(database, QStringLiteral("schema_version"))) {
        if (!query.exec(QStringLiteral("SELECT version FROM schema_version WHERE id = 1")) ||
            !query.next()) {
            setError(errorMessage, QStringLiteral("schema_version 表无有效版本记录。"));
            database.rollback(); close(); return false;
        }
        currentVersion = query.value(0).toInt();
    } else if (tableExists(database, QStringLiteral("users")) ||
               tableExists(database, QStringLiteral("palm_templates")) ||
               tableExists(database, QStringLiteral("recognition_logs"))) {
        currentVersion = 1;
    }
    if (currentVersion < 0 || currentVersion > LatestSchemaVersion) {
        setError(errorMessage,
                 QStringLiteral("数据库 schema 版本 %1 与本程序支持的最高版本 %2 不兼容。")
                     .arg(currentVersion).arg(LatestSchemaVersion));
        database.rollback(); close(); return false;
    }

    if (!execute(query, QStringLiteral("CREATE TABLE IF NOT EXISTS schema_version ("
                                       "id INTEGER PRIMARY KEY CHECK(id = 1), "
                                       "version INTEGER NOT NULL, "
                                       "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"),
                 errorMessage)) {
        database.rollback(); close(); return false;
    }
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO schema_version(id, version) VALUES(1, ?)"));
    query.addBindValue(currentVersion);
    if (!query.exec()) {
        setError(errorMessage, queryError(QStringLiteral("写入 schema 初始版本失败"), query));
        database.rollback(); close(); return false;
    }
    if (currentVersion < 1 && !createBaseSchema(database, errorMessage)) {
        database.rollback(); close(); return false;
    }
    if (currentVersion < 2 && !migrateToVersion2(database, errorMessage)) {
        database.rollback(); close(); return false;
    }
    if (currentVersion < 3 && !migrateToVersion3(database, errorMessage)) {
        database.rollback(); close(); return false;
    }
    if (!validateSchemaV3(database, errorMessage)) {
        database.rollback(); close(); return false;
    }
    query.prepare(QStringLiteral("UPDATE schema_version SET version = ?, "
                                 "updated_at = CURRENT_TIMESTAMP WHERE id = 1"));
    query.addBindValue(LatestSchemaVersion);
    if (!query.exec()) {
        setError(errorMessage, queryError(QStringLiteral("更新 schema 版本失败"), query));
        database.rollback(); close(); return false;
    }
    if (!database.commit()) {
        setError(errorMessage, QStringLiteral("提交 schema 迁移事务失败：%1")
                                   .arg(database.lastError().text()));
        database.rollback(); close(); return false;
    }
    databasePath_ = databasePath;
    return true;
}

bool DatabaseManager::isOpen() const {
    return QSqlDatabase::contains(connectionName_) &&
           QSqlDatabase::database(connectionName_, false).isOpen();
}

QString DatabaseManager::databasePath() const { return databasePath_; }

int DatabaseManager::schemaVersion(QString* errorMessage) const {
    if (!isOpen()) { setError(errorMessage, QStringLiteral("数据库未打开。")); return -1; }
    QSqlQuery query(QSqlDatabase::database(connectionName_, false));
    if (!query.exec(QStringLiteral("SELECT version FROM schema_version WHERE id = 1")) ||
        !query.next()) {
        setError(errorMessage, queryError(QStringLiteral("读取 schema 版本失败"), query));
        return -1;
    }
    return query.value(0).toInt();
}

bool DatabaseManager::createUser(const QString& name, const QString& externalId,
                                 qint64* userId, QString* errorMessage) {
    if (!isOpen() || name.trimmed().isEmpty()) {
        setError(errorMessage, QStringLiteral("数据库未打开或用户姓名为空。")); return false;
    }
    QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
    if (!database.transaction()) { setError(errorMessage, database.lastError().text()); return false; }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("INSERT INTO users(name, student_or_external_id) VALUES(?, ?)"));
    query.addBindValue(name.trimmed());
    query.addBindValue(externalId.trimmed().isEmpty() ? QVariant{} : QVariant(externalId.trimmed()));
    if (!query.exec()) {
        setError(errorMessage, queryError(QStringLiteral("新增用户失败（外部编号可能重复）"), query));
        database.rollback(); return false;
    }
    if (userId != nullptr) *userId = query.lastInsertId().toLongLong();
    if (!database.commit()) { setError(errorMessage, database.lastError().text()); return false; }
    return true;
}

bool DatabaseManager::updateUser(qint64 userId, const QString& name,
                                 const QString& externalId, QString* errorMessage) {
    if (!isOpen() || userId <= 0 || name.trimmed().isEmpty()) {
        setError(errorMessage, QStringLiteral("用户 ID 或姓名无效。")); return false;
    }
    QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
    if (!database.transaction()) { setError(errorMessage, database.lastError().text()); return false; }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("UPDATE users SET name = ?, student_or_external_id = ?, "
                                 "updated_at = CURRENT_TIMESTAMP WHERE id = ?"));
    query.addBindValue(name.trimmed());
    query.addBindValue(externalId.trimmed().isEmpty() ? QVariant{} : QVariant(externalId.trimmed()));
    query.addBindValue(userId);
    if (!query.exec() || query.numRowsAffected() != 1) {
        setError(errorMessage, query.lastError().isValid()
                                   ? queryError(QStringLiteral("编辑用户失败"), query)
                                   : QStringLiteral("用户不存在。"));
        database.rollback(); return false;
    }
    if (!database.commit()) { setError(errorMessage, database.lastError().text()); return false; }
    return true;
}

bool DatabaseManager::deleteUser(qint64 userId, QString* errorMessage) {
    if (!isOpen() || userId <= 0) { setError(errorMessage, QStringLiteral("用户 ID 无效。")); return false; }
    QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
    if (!database.transaction()) { setError(errorMessage, database.lastError().text()); return false; }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("DELETE FROM users WHERE id = ?")); query.addBindValue(userId);
    if (!query.exec() || query.numRowsAffected() != 1) {
        setError(errorMessage, query.lastError().isValid() ? query.lastError().text()
                                                           : QStringLiteral("用户不存在。"));
        database.rollback(); return false;
    }
    if (!database.commit()) { setError(errorMessage, database.lastError().text()); return false; }
    return true;
}

std::vector<UserRecord> DatabaseManager::listUsers(const QString& searchText,
                                                   QString* errorMessage) const {
    std::vector<UserRecord> result;
    if (!isOpen()) { setError(errorMessage, QStringLiteral("数据库未打开。")); return result; }
    QSqlQuery query(QSqlDatabase::database(connectionName_, false));
    if (searchText.trimmed().isEmpty()) {
        query.prepare(QStringLiteral("SELECT id, name, COALESCE(student_or_external_id, ''), "
                                     "created_at, updated_at FROM users ORDER BY name, id"));
    } else {
        query.prepare(QStringLiteral("SELECT id, name, COALESCE(student_or_external_id, ''), "
                                     "created_at, updated_at FROM users WHERE name LIKE ? OR "
                                     "student_or_external_id LIKE ? ORDER BY name, id"));
        const QString pattern = QStringLiteral("%") + searchText.trimmed() + QStringLiteral("%");
        query.addBindValue(pattern); query.addBindValue(pattern);
    }
    if (!query.exec()) { setError(errorMessage, queryError(QStringLiteral("查询用户失败"), query)); return result; }
    while (query.next()) result.push_back(readUser(query));
    return result;
}

std::optional<UserRecord> DatabaseManager::userById(qint64 userId, QString* errorMessage) const {
    if (!isOpen()) { setError(errorMessage, QStringLiteral("数据库未打开。")); return std::nullopt; }
    QSqlQuery query(QSqlDatabase::database(connectionName_, false));
    query.prepare(QStringLiteral("SELECT id, name, COALESCE(student_or_external_id, ''), "
                                 "created_at, updated_at FROM users WHERE id = ?"));
    query.addBindValue(userId);
    if (!query.exec()) { setError(errorMessage, queryError(QStringLiteral("查询用户失败"), query)); return std::nullopt; }
    return query.next() ? std::optional<UserRecord>(readUser(query)) : std::nullopt;
}

bool DatabaseManager::insertTemplate(const PalmTemplateRecord& record, qint64* templateId,
                                     QString* errorMessage) {
    if (!isOpen() || record.userId <= 0 ||
        (record.handSide != QStringLiteral("left") && record.handSide != QStringLiteral("right")) ||
        record.featureData.isEmpty() || record.algorithmVersion <= 0 ||
        record.featureDimension <= 0 || record.featureFormatVersion <= 0) {
        setError(errorMessage, QStringLiteral("模板元数据无效。")); return false;
    }
    QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
    if (!database.transaction()) { setError(errorMessage, database.lastError().text()); return false; }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("INSERT INTO palm_templates(user_id, hand_side, template_type, "
                                 "feature_data, quality_score, algorithm_version, feature_dimension, "
                                 "feature_format_version, capture_session, quality_json, "
                                 "roi_transform_json, active) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(record.userId); query.addBindValue(record.handSide);
    query.addBindValue(record.templateType.isEmpty() ? QStringLiteral("traditional_fused") : record.templateType);
    query.addBindValue(record.featureData); query.addBindValue(record.qualityScore);
    query.addBindValue(record.algorithmVersion); query.addBindValue(record.featureDimension);
    query.addBindValue(record.featureFormatVersion);
    query.addBindValue(record.captureSession.trimmed().isEmpty() ? QVariant{} : QVariant(record.captureSession.trimmed()));
    query.addBindValue(record.qualityJson.isEmpty() ? QStringLiteral("{}") : record.qualityJson);
    query.addBindValue(record.roiTransformJson.isEmpty() ? QVariant{} : QVariant(record.roiTransformJson));
    query.addBindValue(record.active ? 1 : 0);
    if (!query.exec()) {
        setError(errorMessage, queryError(QStringLiteral("写入掌纹模板失败"), query));
        database.rollback(); return false;
    }
    if (templateId != nullptr) *templateId = query.lastInsertId().toLongLong();
    if (!database.commit()) { setError(errorMessage, database.lastError().text()); return false; }
    return true;
}

std::vector<PalmTemplateRecord> DatabaseManager::listTemplates(
    qint64 userId, const QString& handSide, bool activeOnly, QString* errorMessage) const {
    std::vector<PalmTemplateRecord> result;
    if (!isOpen() || userId <= 0) {
        setError(errorMessage, QStringLiteral("数据库未打开或用户 ID 无效。")); return result;
    }
    QString sql = QStringLiteral("SELECT id, user_id, hand_side, template_type, feature_data, "
                                 "algorithm_version, feature_dimension, feature_format_version, "
                                 "COALESCE(quality_score, 0), COALESCE(capture_session, ''), "
                                 "COALESCE(quality_json, '{}'), COALESCE(roi_transform_json, ''), "
                                 "active, created_at FROM palm_templates WHERE user_id = ?");
    if (!handSide.isEmpty()) sql += QStringLiteral(" AND hand_side = ?");
    if (activeOnly) sql += QStringLiteral(" AND active = 1");
    sql += QStringLiteral(" ORDER BY id");
    QSqlQuery query(QSqlDatabase::database(connectionName_, false)); query.prepare(sql);
    query.addBindValue(userId); if (!handSide.isEmpty()) query.addBindValue(handSide);
    if (!query.exec()) { setError(errorMessage, queryError(QStringLiteral("读取掌纹模板失败"), query)); return result; }
    while (query.next()) result.push_back(readTemplate(query));
    return result;
}

std::vector<PalmTemplateRecord> DatabaseManager::listTemplatesByHandSide(
    const QString& handSide, bool activeOnly, QString* errorMessage) const {
    std::vector<PalmTemplateRecord> result;
    if (!isOpen() ||
        (handSide != QStringLiteral("left") && handSide != QStringLiteral("right"))) {
        setError(errorMessage, QStringLiteral("数据库未打开或手别无效。"));
        return result;
    }
    QString sql = QStringLiteral("SELECT id, user_id, hand_side, template_type, feature_data, "
                                 "algorithm_version, feature_dimension, feature_format_version, "
                                 "COALESCE(quality_score, 0), COALESCE(capture_session, ''), "
                                 "COALESCE(quality_json, '{}'), COALESCE(roi_transform_json, ''), "
                                 "active, created_at FROM palm_templates WHERE hand_side = ?");
    if (activeOnly) sql += QStringLiteral(" AND active = 1");
    sql += QStringLiteral(" ORDER BY user_id, id");
    QSqlQuery query(QSqlDatabase::database(connectionName_, false));
    query.prepare(sql);
    query.addBindValue(handSide);
    if (!query.exec()) {
        setError(errorMessage, queryError(QStringLiteral("读取同手别掌纹模板失败"), query));
        return result;
    }
    while (query.next()) result.push_back(readTemplate(query));
    return result;
}

std::optional<PalmTemplateRecord> DatabaseManager::templateById(
    qint64 templateId, QString* errorMessage) const {
    if (!isOpen()) { setError(errorMessage, QStringLiteral("数据库未打开。")); return std::nullopt; }
    QSqlQuery query(QSqlDatabase::database(connectionName_, false));
    query.prepare(QStringLiteral("SELECT id, user_id, hand_side, template_type, feature_data, "
                                 "algorithm_version, feature_dimension, feature_format_version, "
                                 "COALESCE(quality_score, 0), COALESCE(capture_session, ''), "
                                 "COALESCE(quality_json, '{}'), COALESCE(roi_transform_json, ''), "
                                 "active, created_at FROM palm_templates WHERE id = ?"));
    query.addBindValue(templateId);
    if (!query.exec()) { setError(errorMessage, queryError(QStringLiteral("读取模板失败"), query)); return std::nullopt; }
    return query.next() ? std::optional<PalmTemplateRecord>(readTemplate(query)) : std::nullopt;
}

bool DatabaseManager::setTemplateActive(qint64 templateId, qint64 userId, bool active,
                                        QString* errorMessage) {
    if (!isOpen() || templateId <= 0 || userId <= 0) {
        setError(errorMessage, QStringLiteral("数据库未打开，或模板/用户 ID 无效。"));
        return false;
    }
    QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
    if (!database.transaction()) {
        setError(errorMessage, database.lastError().text());
        return false;
    }
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "UPDATE palm_templates SET active = ? WHERE id = ? AND user_id = ?"));
    query.addBindValue(active ? 1 : 0);
    query.addBindValue(templateId);
    query.addBindValue(userId);
    if (!query.exec() || query.numRowsAffected() != 1) {
        setError(errorMessage,
                 query.lastError().isValid()
                     ? queryError(QStringLiteral("更新模板状态失败"), query)
                     : QStringLiteral("模板不存在、已是目标状态，或不属于当前用户。"));
        database.rollback();
        return false;
    }
    if (!database.commit()) {
        setError(errorMessage, database.lastError().text());
        return false;
    }
    return true;
}

bool DatabaseManager::insertRecognitionLog(const RecognitionLogRecord& record,
                                           qint64* logId, QString* errorMessage) {
    if (!isOpen() ||
        (record.mode != QStringLiteral("verification") &&
         record.mode != QStringLiteral("identification"))) {
        setError(errorMessage, QStringLiteral("识别日志模式无效。")); return false;
    }
    QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
    if (!database.transaction()) { setError(errorMessage, database.lastError().text()); return false; }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("INSERT INTO recognition_logs(mode, claimed_user_id, matched_user_id, "
                                 "hand_side, score, threshold, accepted, elapsed_ms, algorithm_version, "
                                 "template_count, candidate_user_count, top_k_json, failure_reason) "
                                 "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(record.mode);
    query.addBindValue(record.claimedUserId ? QVariant::fromValue(*record.claimedUserId) : QVariant{});
    query.addBindValue(record.matchedUserId ? QVariant::fromValue(*record.matchedUserId) : QVariant{});
    query.addBindValue(record.handSide.isEmpty() ? QVariant{} : QVariant(record.handSide));
    query.addBindValue(record.score); query.addBindValue(record.threshold);
    query.addBindValue(record.accepted ? 1 : 0); query.addBindValue(record.elapsedMilliseconds);
    query.addBindValue(record.algorithmVersion); query.addBindValue(record.templateCount);
    query.addBindValue(record.candidateUserCount);
    query.addBindValue(record.topKJson.isEmpty() ? QStringLiteral("[]") : record.topKJson);
    query.addBindValue(record.failureReason.isEmpty() ? QVariant{} : QVariant(record.failureReason));
    if (!query.exec()) {
        setError(errorMessage, queryError(QStringLiteral("写入识别日志失败"), query));
        database.rollback(); return false;
    }
    if (logId != nullptr) *logId = query.lastInsertId().toLongLong();
    if (!database.commit()) { setError(errorMessage, database.lastError().text()); return false; }
    return true;
}

std::vector<RecognitionLogRecord> DatabaseManager::listRecognitionLogs(
    int limit, QString* errorMessage) const {
    std::vector<RecognitionLogRecord> result;
    if (!isOpen()) { setError(errorMessage, QStringLiteral("数据库未打开。")); return result; }
    QSqlQuery query(QSqlDatabase::database(connectionName_, false));
    query.prepare(QStringLiteral("SELECT l.id, l.mode, l.claimed_user_id, l.matched_user_id, "
                                 "COALESCE(cu.name, ''), COALESCE(mu.name, ''), "
                                 "COALESCE(l.hand_side, ''), COALESCE(l.score, 0), "
                                 "COALESCE(l.threshold, 0), l.accepted, COALESCE(l.elapsed_ms, 0), "
                                 "l.algorithm_version, l.template_count, l.candidate_user_count, "
                                 "COALESCE(l.top_k_json, '[]'), COALESCE(l.failure_reason, ''), "
                                 "l.created_at FROM recognition_logs l LEFT JOIN users cu "
                                 "ON cu.id = l.claimed_user_id LEFT JOIN users mu "
                                 "ON mu.id = l.matched_user_id ORDER BY l.id DESC LIMIT ?"));
    query.addBindValue(std::clamp(limit, 1, 1000));
    if (!query.exec()) { setError(errorMessage, queryError(QStringLiteral("读取识别历史失败"), query)); return result; }
    while (query.next()) {
        RecognitionLogRecord record;
        record.id = query.value(0).toLongLong(); record.mode = query.value(1).toString();
        if (!query.value(2).isNull()) record.claimedUserId = query.value(2).toLongLong();
        if (!query.value(3).isNull()) record.matchedUserId = query.value(3).toLongLong();
        record.claimedUserName = query.value(4).toString();
        record.matchedUserName = query.value(5).toString();
        record.handSide = query.value(6).toString();
        record.score = query.value(7).toDouble(); record.threshold = query.value(8).toDouble();
        record.accepted = query.value(9).toInt() != 0;
        record.elapsedMilliseconds = query.value(10).toDouble();
        record.algorithmVersion = query.value(11).toInt();
        record.templateCount = query.value(12).toInt();
        record.candidateUserCount = query.value(13).toInt();
        record.topKJson = query.value(14).toString();
        record.failureReason = query.value(15).toString();
        record.createdAt = query.value(16).toString();
        result.push_back(std::move(record));
    }
    return result;
}

void DatabaseManager::close() {
    if (!QSqlDatabase::contains(connectionName_)) { databasePath_.clear(); return; }
    {
        QSqlDatabase database = QSqlDatabase::database(connectionName_, false);
        if (database.isValid()) database.close();
    }
    QSqlDatabase::removeDatabase(connectionName_);
    databasePath_.clear();
}

}  // namespace palmprint::storage
