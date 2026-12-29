#pragma once

#include <QString>

#include <opencv2/core/mat.hpp>

#include <vector>

namespace palmprint::feature {

struct FeatureVector {
    QString type;
    std::vector<float> values;
    int algorithmVersion = 0;
    double elapsedMilliseconds = 0.0;

    [[nodiscard]] bool finite() const noexcept;
};

struct TraditionalFeatureOptions {
    int lbpCellsPerAxis = 8;
    int lbpBins = 59;

    int gaborCellsPerAxis = 8;
    int gaborKernelSize = 21;
    double gaborSigma = 4.0;
    std::vector<double> gaborWavelengths{8.0, 16.0};
    int gaborOrientations = 4;
    double gaborGamma = 0.5;

    int hogCellSize = 16;
    int hogBlockSize = 32;
    int hogBlockStride = 16;
    int hogBins = 9;
};

struct TraditionalFeatureSet {
    FeatureVector lbp;
    FeatureVector gabor;
    FeatureVector hog;
    QString errorMessage;
    double elapsedMilliseconds = 0.0;

    [[nodiscard]] bool ok() const noexcept {
        return errorMessage.isEmpty() && !lbp.values.empty() && !gabor.values.empty() &&
               !hog.values.empty();
    }
};

class TraditionalFeatureExtractor final {
public:
    static constexpr int LbpAlgorithmVersion = 1;
    static constexpr int GaborAlgorithmVersion = 1;
    static constexpr int HogAlgorithmVersion = 1;

    static TraditionalFeatureSet extract(
        const cv::Mat& preprocessedGray,
        const TraditionalFeatureOptions& options = {});
};

}  // namespace palmprint::feature
