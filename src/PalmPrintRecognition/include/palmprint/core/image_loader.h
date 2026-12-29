#pragma once

#include <QImage>
#include <QString>

namespace cv {
class Mat;
}

namespace palmprint::core {

struct ImageLoadResult {
    QImage image;
    QString errorMessage;

    [[nodiscard]] bool ok() const noexcept { return !image.isNull(); }
};

class ImageLoader final {
public:
    static ImageLoadResult load(const QString& filePath);
    static ImageLoadResult fromCvMat(const cv::Mat& image);
    static cv::Mat toBgrMat(const QImage& image);
};

}  // namespace palmprint::core
