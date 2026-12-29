#pragma once

#include <QString>

namespace palmprint::core {

class AppPaths final {
public:
    static QString dataRoot();
    static QString assetsRoot();
    static QString landmarkModelDirectory();
    static QString palmDetectorModelPath();
    static QString handLandmarkModelPath();
    static QString defaultConfigPath();
    static QString databasePath();
    static bool ensureParentDirectory(const QString& filePath, QString* errorMessage = nullptr);
};

}  // namespace palmprint::core
