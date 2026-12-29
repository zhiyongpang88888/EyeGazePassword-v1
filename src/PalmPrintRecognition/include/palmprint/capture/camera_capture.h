#pragma once

#include <QImage>
#include <QMutex>
#include <QThread>

#include <atomic>

namespace palmprint::capture {

class CameraCapture final : public QThread {
    Q_OBJECT

public:
    explicit CameraCapture(QObject* parent = nullptr);
    ~CameraCapture() override;

    CameraCapture(const CameraCapture&) = delete;
    CameraCapture& operator=(const CameraCapture&) = delete;

    bool startCapture(int cameraIndex);
    void stopCapture();

signals:
    void cameraOpened(int width, int height, double framesPerSecond);
    void frameReady(const QImage& image,
                    double sharpness,
                    double brightness,
                    double overallScore,
                    bool acceptable);
    void captureError(const QString& message);
    void cameraStopped();

protected:
    void run() override;

private:
    std::atomic_bool stopRequested_{false};
    QMutex stateMutex_;
    int cameraIndex_ = 0;
};

}  // namespace palmprint::capture
