#include "palmprint/core/image_loader.h"

#include <QFile>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <vector>

namespace palmprint::core {

ImageLoadResult ImageLoader::load(const QString& filePath) {
    if (filePath.trimmed().isEmpty()) {
        return {{}, QStringLiteral("图片路径为空。")};
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {{}, QStringLiteral("无法打开图片文件：%1\n原因：%2")
                        .arg(filePath, file.errorString())};
    }

    const QByteArray bytes = file.readAll();
    if (bytes.isEmpty()) {
        return {{}, QStringLiteral("图片文件为空：%1").arg(filePath)};
    }

    const std::vector<unsigned char> encoded(bytes.begin(), bytes.end());
    cv::Mat decoded;
    try {
        decoded = cv::imdecode(encoded, cv::IMREAD_UNCHANGED);
    } catch (const cv::Exception&) {
        return {{}, QStringLiteral("图片解码异常，请检查图片格式和尺寸：%1").arg(filePath)};
    }
    if (decoded.empty()) {
        return {{}, QStringLiteral("OpenCV 无法解码该图片。请确认格式受支持且文件未损坏：%1")
                        .arg(filePath)};
    }

    ImageLoadResult result = fromCvMat(decoded);
    if (!result.ok()) {
        result.errorMessage = QStringLiteral("图片转换失败：%1\n文件：%2")
                                  .arg(result.errorMessage, filePath);
    }
    return result;
}

ImageLoadResult ImageLoader::fromCvMat(const cv::Mat& image) {
    if (image.empty()) {
        return {{}, QStringLiteral("输入图像为空。")};
    }
    if (image.depth() != CV_8U) {
        return {{}, QStringLiteral("不支持的图像深度：%1，仅支持 8 位图像。")
                        .arg(image.depth())};
    }

    cv::Mat converted;
    QImage::Format format = QImage::Format_Invalid;
    switch (image.channels()) {
    case 1:
        converted = image;
        format = QImage::Format_Grayscale8;
        break;
    case 3:
        cv::cvtColor(image, converted, cv::COLOR_BGR2RGB);
        format = QImage::Format_RGB888;
        break;
    case 4:
        cv::cvtColor(image, converted, cv::COLOR_BGRA2RGBA);
        format = QImage::Format_RGBA8888;
        break;
    default:
        return {{}, QStringLiteral("不支持的图片通道数：%1").arg(image.channels())};
    }

    const QImage view(converted.data,
                      converted.cols,
                      converted.rows,
                      static_cast<qsizetype>(converted.step),
                      format);
    return {view.copy(), {}};
}

cv::Mat ImageLoader::toBgrMat(const QImage& image) {
    if (image.isNull()) {
        return {};
    }

    const QImage rgba = image.convertToFormat(QImage::Format_RGBA8888);
    const cv::Mat rgbaView(rgba.height(),
                           rgba.width(),
                           CV_8UC4,
                           const_cast<uchar*>(rgba.constBits()),
                           static_cast<std::size_t>(rgba.bytesPerLine()));
    cv::Mat bgr;
    cv::cvtColor(rgbaView, bgr, cv::COLOR_RGBA2BGR);
    return bgr;
}

}  // namespace palmprint::core
