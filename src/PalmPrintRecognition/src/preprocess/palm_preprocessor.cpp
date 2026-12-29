#include "palmprint/preprocess/palm_preprocessor.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace palmprint::preprocess {
namespace {

bool validOddSize(int value) {
    return value >= 3 && value % 2 == 1;
}

cv::Mat enhanceWithGabor(const cv::Mat& source, const PreprocessOptions& options) {
    cv::Mat sourceFloat;
    source.convertTo(sourceFloat, CV_32F, 1.0 / 255.0);
    cv::Mat accumulated = cv::Mat::zeros(source.size(), CV_32F);

    const int orientations = std::max(1, options.gaborOrientations);
    for (int index = 0; index < orientations; ++index) {
        const double theta = CV_PI * static_cast<double>(index) /
                             static_cast<double>(orientations);
        cv::Mat kernel = cv::getGaborKernel(cv::Size(options.gaborKernelSize,
                                                     options.gaborKernelSize),
                                            options.gaborSigma,
                                            theta,
                                            options.gaborLambda,
                                            options.gaborGamma,
                                            0.0,
                                            CV_32F);
        kernel -= cv::mean(kernel)[0];
        const double norm = cv::norm(kernel, cv::NORM_L2);
        if (norm > 1.0e-12) {
            kernel /= norm;
        }

        cv::Mat response;
        cv::filter2D(sourceFloat, response, CV_32F, kernel, cv::Point(-1, -1), 0.0,
                     cv::BORDER_REFLECT101);
        accumulated += cv::abs(response);
    }
    accumulated /= static_cast<float>(orientations);

    cv::Mat normalized;
    cv::normalize(accumulated, normalized, 0.0, 255.0, cv::NORM_MINMAX, CV_8U);
    cv::Mat enhanced;
    const double blend = std::clamp(options.gaborBlend, 0.0, 1.0);
    cv::addWeighted(source, 1.0 - blend, normalized, blend, 0.0, enhanced);
    return enhanced;
}

}  // namespace

PreprocessResult PalmPreprocessor::process(const cv::Mat& roi,
                                           const PreprocessOptions& options) {
    const auto start = std::chrono::steady_clock::now();
    PreprocessResult result;

    if (roi.empty()) {
        result.errorMessage = QStringLiteral("ROI 为空，无法预处理。");
        return result;
    }
    if (roi.depth() != CV_8U ||
        (roi.channels() != 1 && roi.channels() != 3 && roi.channels() != 4)) {
        result.errorMessage = QStringLiteral("ROI 必须是 8 位单通道、BGR 或 BGRA 图像。");
        return result;
    }
    if (options.outputSize <= 0 || options.claheClipLimit <= 0.0 ||
        options.claheTileGridSize <= 0 || !validOddSize(options.gaussianKernelSize) ||
        options.gaussianSigma <= 0.0) {
        result.errorMessage = QStringLiteral("预处理参数无效。");
        return result;
    }
    if (options.enableGaborEnhancement &&
        (!validOddSize(options.gaborKernelSize) || options.gaborSigma <= 0.0 ||
         options.gaborLambda <= 0.0 || options.gaborGamma <= 0.0 ||
         options.gaborOrientations <= 0)) {
        result.errorMessage = QStringLiteral("Gabor 增强参数无效。");
        return result;
    }

    cv::Mat gray;
    if (roi.channels() == 1) {
        gray = roi;
    } else if (roi.channels() == 3) {
        cv::cvtColor(roi, gray, cv::COLOR_BGR2GRAY);
    } else {
        cv::cvtColor(roi, gray, cv::COLOR_BGRA2GRAY);
    }

    cv::Mat resized;
    cv::resize(gray, resized, cv::Size(options.outputSize, options.outputSize), 0.0, 0.0,
               gray.size().area() > options.outputSize * options.outputSize
                   ? cv::INTER_AREA
                   : cv::INTER_CUBIC);

    cv::Mat contrastEnhanced;
    const cv::Ptr<cv::CLAHE> clahe = cv::createCLAHE(
        options.claheClipLimit,
        cv::Size(options.claheTileGridSize, options.claheTileGridSize));
    clahe->apply(resized, contrastEnhanced);

    cv::GaussianBlur(contrastEnhanced,
                     result.image,
                     cv::Size(options.gaussianKernelSize, options.gaussianKernelSize),
                     options.gaussianSigma,
                     options.gaussianSigma,
                     cv::BORDER_REFLECT101);
    if (options.enableGaborEnhancement) {
        result.image = enhanceWithGabor(result.image, options);
    }

    result.elapsedMilliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    return result;
}

}  // namespace palmprint::preprocess
