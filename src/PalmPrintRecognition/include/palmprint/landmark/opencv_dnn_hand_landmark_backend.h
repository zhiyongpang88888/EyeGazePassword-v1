#pragma once

#include "palmprint/landmark/hand_landmark_backend.h"

#include <opencv2/dnn.hpp>

#include <vector>

namespace palmprint::landmark {

struct OpenCvDnnHandLandmarkOptions {
    QString palmDetectorPath;
    QString handLandmarkPath;
    float minimumPalmConfidence = 0.5F;
    float minimumPresenceConfidence = 0.5F;
    // MediaPipe handedness is defined for horizontally mirrored input. Raw
    // OpenCV frames and ordinary files use false; mirror-saved selfie images
    // must be marked true explicitly because pixels alone cannot reveal this.
    bool inputImageMirrored = false;
};

class OpenCvDnnHandLandmarkBackend final : public IHandLandmarkBackend {
public:
    explicit OpenCvDnnHandLandmarkBackend(OpenCvDnnHandLandmarkOptions options);

    bool initialize(QString* errorMessage = nullptr) override;
    [[nodiscard]] bool isReady() const noexcept override;
    [[nodiscard]] QString name() const override;
    LandmarkResult infer(const cv::Mat& bgrImage) override;
    void setInputImageMirrored(bool mirrored) noexcept;
    [[nodiscard]] bool inputImageMirrored() const noexcept;

private:
    struct Anchor {
        float xCenter = 0.0F;
        float yCenter = 0.0F;
    };

    struct PalmDetection {
        cv::Rect2f box;
        std::array<cv::Point2f, 7> keypoints{};
        float confidence = 0.0F;
    };

    static std::vector<Anchor> generateAnchors();
    LandmarkResult fail(LandmarkFailure failure, const QString& message) const;
    bool runPalmDetector(const cv::Mat& image,
                         PalmDetection* detection,
                         LandmarkResult* failureResult);
    bool runLandmarkModel(const cv::Mat& image,
                          const PalmDetection& detection,
                          HandLandmarks* landmarks,
                          LandmarkResult* failureResult);

    OpenCvDnnHandLandmarkOptions options_;
    cv::dnn::Net palmDetector_;
    cv::dnn::Net handLandmarkDetector_;
    std::vector<Anchor> anchors_;
    bool ready_ = false;
};

}  // namespace palmprint::landmark
