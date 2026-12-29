#include "palmprint/core/app_paths.h"

#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>

namespace palmprint::core {

QString AppPaths::dataRoot() {
    const auto path = qEnvironmentVariable("PALMPRINT_DATA_DIR");
    return path.isEmpty() ? QDir(QCoreApplication::applicationDirPath()).filePath("data")
                          : QDir::cleanPath(path);
}

QString AppPaths::assetsRoot() {
    return QDir(QCoreApplication::applicationDirPath()).filePath("assets");
}

QString AppPaths::landmarkModelDirectory() {
    return QDir(assetsRoot()).filePath(QStringLiteral("models/landmark/bundle"));
}

QString AppPaths::palmDetectorModelPath() {
    return QDir(landmarkModelDirectory()).filePath(QStringLiteral("hand_detector.tflite"));
}

QString AppPaths::handLandmarkModelPath() {
    return QDir(landmarkModelDirectory()).filePath(
        QStringLiteral("hand_landmarks_detector.tflite"));
}

QString AppPaths::defaultConfigPath() {
    return QDir(QCoreApplication::applicationDirPath()).filePath("config/default.ini");
}

QString AppPaths::databasePath() {
    return QDir(dataRoot()).filePath(QStringLiteral("database/palmprint.db"));
}

bool AppPaths::ensureParentDirectory(const QString& filePath, QString* errorMessage) {
    const QFileInfo fileInfo(filePath);
    QDir parentDirectory = fileInfo.dir();
    if (parentDirectory.exists() || parentDirectory.mkpath(QStringLiteral("."))) {
        return true;
    }

    if (errorMessage != nullptr) {
        *errorMessage = QStringLiteral("无法创建目录：%1").arg(parentDirectory.absolutePath());
    }
    return false;
}

}  // namespace palmprint::core
