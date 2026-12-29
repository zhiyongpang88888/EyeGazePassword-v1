#pragma once

#include <QString>

#include <opencv2/core/mat.hpp>

namespace palmprint::preprocess {

struct PreprocessOptions {
    int outputSize = 256;
    double claheClipLimit = 2.0;
    int claheTileGridSize = 8;
    int gaussianKernelSize = 5;
    double gaussianSigma = 1.0;
    bool enableGaborEnhancement = false;
    int gaborKernelSize = 21;
    double gaborSigma = 4.0;
    double gaborLambda = 10.0;
    double gaborGamma = 0.5;
    int gaborOrientations = 4;
    double gaborBlend = 0.5;
};

struct PreprocessResult {
    cv::Mat image;
    QString errorMessage;
    double elapsedMilliseconds = 0.0;

    [[nodiscard]] bool ok() const noexcept {
        return !image.empty() && errorMessage.isEmpty();
    }
};

class PalmPreprocessor final {
public:
    static constexpr int AlgorithmVersion = 1;

    static PreprocessResult process(const cv::Mat& roi,
                                    const PreprocessOptions& options = {});
};

}  // namespace palmprint::preprocess
