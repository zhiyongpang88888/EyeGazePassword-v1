#include "palmprint/capture/camera_capture.h"

#include "palmprint/capture/frame_quality.h"
#include "palmprint/core/image_loader.h"

#include <QMutexLocker>

#include <opencv2/videoio.hpp>

namespace palmprint::capture {

CameraCapture::CameraCapture(QObject* parent)
    : QThread(parent) {}

CameraCapture::~CameraCapture() {
    stopCapture();
}

bool CameraCapture::startCapture(int cameraIndex) {
    QMutexLocker locker(&stateMutex_);
    if (isRunning()) {
        return false;
    }

    cameraIndex_ = cameraIndex;
    stopRequested_.store(false);
    start();
    return true;
}

void CameraCapture::stopCapture() {
    stopRequested_.store(true);
    if (isRunning()) {
        wait(3000);
    }
}

void CameraCapture::run() {
    int cameraIndex = 0;
    {
        QMutexLocker locker(&stateMutex_);
        cameraIndex = cameraIndex_;
    }

    cv::VideoCapture camera;
    if (!camera.open(cameraIndex, cv::CAP_ANY)) {
        emit captureError(QStringLiteral("无法打开摄像头 %1。请检查设备连接、权限或摄像头是否被其他程序占用。")
                              .arg(cameraIndex));
        emit cameraStopped();
        return;
    }

    camera.set(cv::CAP_PROP_FRAME_WIDTH, 1280.0);
    camera.set(cv::CAP_PROP_FRAME_HEIGHT, 720.0);

    emit cameraOpened(static_cast<int>(camera.get(cv::CAP_PROP_FRAME_WIDTH)),
                      static_cast<int>(camera.get(cv::CAP_PROP_FRAME_HEIGHT)),
                      camera.get(cv::CAP_PROP_FPS));

    int consecutiveReadFailures = 0;
    while (!stopRequested_.load()) {
        cv::Mat frame;
        if (!camera.read(frame) || frame.empty()) {
            ++consecutiveReadFailures;
            if (consecutiveReadFailures >= 30) {
                emit captureError(QStringLiteral("摄像头连续读取失败，设备可能已断开。"));
                break;
            }
            msleep(20);
            continue;
        }

        consecutiveReadFailures = 0;
        const FrameQualityMetrics metrics = FrameQualityEvaluator::evaluate(frame);
        const core::ImageLoadResult converted = core::ImageLoader::fromCvMat(frame);
        if (!converted.ok()) {
            emit captureError(QStringLiteral("摄像头帧转换失败：%1").arg(converted.errorMessage));
            break;
        }

        emit frameReady(converted.image,
                        metrics.sharpness,
                        metrics.brightness,
                        metrics.overallScore,
                        metrics.acceptable);
        msleep(10);
    }

    camera.release();
    emit cameraStopped();
}

}  // namespace palmprint::capture
