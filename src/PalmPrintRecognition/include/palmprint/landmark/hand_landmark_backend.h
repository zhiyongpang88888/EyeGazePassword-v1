#pragma once

#include "palmprint/landmark/hand_landmarks.h"

#include <QString>

namespace cv {
class Mat;
}

namespace palmprint::landmark {

class IHandLandmarkBackend {
public:
    virtual ~IHandLandmarkBackend() = default;

    virtual bool initialize(QString* errorMessage = nullptr) = 0;
    [[nodiscard]] virtual bool isReady() const noexcept = 0;
    [[nodiscard]] virtual QString name() const = 0;
    virtual LandmarkResult infer(const cv::Mat& bgrImage) = 0;
};

}  // namespace palmprint::landmark
