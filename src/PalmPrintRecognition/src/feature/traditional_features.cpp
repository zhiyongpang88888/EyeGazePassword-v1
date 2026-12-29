#include "palmprint/feature/traditional_features.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numeric>

namespace palmprint::feature {
namespace {

using Clock = std::chrono::steady_clock;

double elapsedMilliseconds(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void l2Normalize(std::vector<float>& values) {
    double squaredNorm = 0.0;
    for (float value : values) {
        squaredNorm += static_cast<double>(value) * static_cast<double>(value);
    }
    if (squaredNorm <= 1.0e-20) {
        return;
    }
    const float inverseNorm = static_cast<float>(1.0 / std::sqrt(squaredNorm));
    for (float& value : values) {
        value *= inverseNorm;
    }
}

const std::array<unsigned char, 256>& uniformLbpMap() {
    static const std::array<unsigned char, 256> mapping = []() {
        std::array<unsigned char, 256> result{};
        unsigned char nextUniformIndex = 0;
        for (int code = 0; code < 256; ++code) {
            int transitions = 0;
            for (int bit = 0; bit < 8; ++bit) {
                const int current = (code >> bit) & 1;
                const int following = (code >> ((bit + 1) % 8)) & 1;
                transitions += current != following ? 1 : 0;
            }
            result[static_cast<std::size_t>(code)] =
                transitions <= 2 ? nextUniformIndex++ : static_cast<unsigned char>(58);
        }
        return result;
    }();
    return mapping;
}

FeatureVector extractLbp(const cv::Mat& gray, const TraditionalFeatureOptions& options) {
    const auto start = Clock::now();
    FeatureVector result{QStringLiteral("lbp"), {},
                         TraditionalFeatureExtractor::LbpAlgorithmVersion, 0.0};
    const int cells = options.lbpCellsPerAxis;
    result.values.assign(static_cast<std::size_t>(cells * cells * options.lbpBins), 0.0F);
    const auto& mapping = uniformLbpMap();

    for (int row = 1; row < gray.rows - 1; ++row) {
        for (int column = 1; column < gray.cols - 1; ++column) {
            const unsigned char center = gray.at<unsigned char>(row, column);
            const std::array<unsigned char, 8> neighbors{
                gray.at<unsigned char>(row - 1, column - 1),
                gray.at<unsigned char>(row - 1, column),
                gray.at<unsigned char>(row - 1, column + 1),
                gray.at<unsigned char>(row, column + 1),
                gray.at<unsigned char>(row + 1, column + 1),
                gray.at<unsigned char>(row + 1, column),
                gray.at<unsigned char>(row + 1, column - 1),
                gray.at<unsigned char>(row, column - 1)};
            unsigned int code = 0;
            for (std::size_t bit = 0; bit < neighbors.size(); ++bit) {
                code |= (neighbors[bit] >= center ? 1U : 0U) << bit;
            }

            const int cellRow = std::min(cells - 1, row * cells / gray.rows);
            const int cellColumn = std::min(cells - 1, column * cells / gray.cols);
            const int bin = mapping[code];
            const std::size_t offset = static_cast<std::size_t>(
                (cellRow * cells + cellColumn) * options.lbpBins + bin);
            result.values[offset] += 1.0F;
        }
    }

    for (int cell = 0; cell < cells * cells; ++cell) {
        const auto begin = result.values.begin() + cell * options.lbpBins;
        const auto end = begin + options.lbpBins;
        const float sum = std::accumulate(begin, end, 0.0F);
        if (sum > 0.0F) {
            for (auto iterator = begin; iterator != end; ++iterator) {
                *iterator /= sum;
            }
        }
    }
    l2Normalize(result.values);
    result.elapsedMilliseconds = elapsedMilliseconds(start);
    return result;
}

FeatureVector extractGabor(const cv::Mat& gray, const TraditionalFeatureOptions& options) {
    const auto start = Clock::now();
    FeatureVector result{QStringLiteral("gabor"), {},
                         TraditionalFeatureExtractor::GaborAlgorithmVersion, 0.0};
    const int cells = options.gaborCellsPerAxis;
    result.values.reserve(static_cast<std::size_t>(
        options.gaborWavelengths.size() * options.gaborOrientations * cells * cells * 2));

    cv::Mat sourceFloat;
    gray.convertTo(sourceFloat, CV_32F, 1.0 / 255.0);
    for (double wavelength : options.gaborWavelengths) {
        for (int orientation = 0; orientation < options.gaborOrientations; ++orientation) {
            const double theta = CV_PI * static_cast<double>(orientation) /
                                 static_cast<double>(options.gaborOrientations);
            cv::Mat kernel = cv::getGaborKernel(cv::Size(options.gaborKernelSize,
                                                         options.gaborKernelSize),
                                                options.gaborSigma,
                                                theta,
                                                wavelength,
                                                options.gaborGamma,
                                                0.0,
                                                CV_32F);
            kernel -= cv::mean(kernel)[0];
            const double kernelNorm = cv::norm(kernel, cv::NORM_L2);
            if (kernelNorm > 1.0e-12) {
                kernel /= kernelNorm;
            }
            cv::Mat response;
            cv::filter2D(sourceFloat, response, CV_32F, kernel, cv::Point(-1, -1), 0.0,
                         cv::BORDER_REFLECT101);
            response = cv::abs(response);

            for (int cellRow = 0; cellRow < cells; ++cellRow) {
                const int y0 = cellRow * gray.rows / cells;
                const int y1 = (cellRow + 1) * gray.rows / cells;
                for (int cellColumn = 0; cellColumn < cells; ++cellColumn) {
                    const int x0 = cellColumn * gray.cols / cells;
                    const int x1 = (cellColumn + 1) * gray.cols / cells;
                    cv::Scalar mean;
                    cv::Scalar standardDeviation;
                    cv::meanStdDev(response(cv::Rect(x0, y0, x1 - x0, y1 - y0)),
                                   mean,
                                   standardDeviation);
                    result.values.push_back(static_cast<float>(mean[0]));
                    result.values.push_back(static_cast<float>(standardDeviation[0]));
                }
            }
        }
    }
    l2Normalize(result.values);
    result.elapsedMilliseconds = elapsedMilliseconds(start);
    return result;
}

FeatureVector extractHog(const cv::Mat& gray, const TraditionalFeatureOptions& options) {
    const auto start = Clock::now();
    FeatureVector result{QStringLiteral("hog"), {},
                         TraditionalFeatureExtractor::HogAlgorithmVersion, 0.0};
    cv::Mat gradientX;
    cv::Mat gradientY;
    cv::Sobel(gray, gradientX, CV_32F, 1, 0, 1, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(gray, gradientY, CV_32F, 0, 1, 1, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Mat magnitude;
    cv::Mat angle;
    cv::cartToPolar(gradientX, gradientY, magnitude, angle, true);

    const int cellsPerAxis = gray.cols / options.hogCellSize;
    const int cellsPerBlock = options.hogBlockSize / options.hogCellSize;
    const int blockStrideInCells = options.hogBlockStride / options.hogCellSize;
    std::vector<float> cellHistograms(static_cast<std::size_t>(
        cellsPerAxis * cellsPerAxis * options.hogBins), 0.0F);
    const float degreesPerBin = 180.0F / static_cast<float>(options.hogBins);
    for (int row = 0; row < gray.rows; ++row) {
        const int cellRow = row / options.hogCellSize;
        for (int column = 0; column < gray.cols; ++column) {
            const int cellColumn = column / options.hogCellSize;
            float unsignedAngle = std::fmod(angle.at<float>(row, column), 180.0F);
            if (unsignedAngle < 0.0F) {
                unsignedAngle += 180.0F;
            }
            const float binPosition = unsignedAngle / degreesPerBin;
            const int lowerBin = static_cast<int>(std::floor(binPosition)) % options.hogBins;
            const int upperBin = (lowerBin + 1) % options.hogBins;
            const float upperWeight = binPosition - std::floor(binPosition);
            const float value = magnitude.at<float>(row, column);
            const std::size_t offset = static_cast<std::size_t>(
                (cellRow * cellsPerAxis + cellColumn) * options.hogBins);
            cellHistograms[offset + lowerBin] += value * (1.0F - upperWeight);
            cellHistograms[offset + upperBin] += value * upperWeight;
        }
    }

    for (int blockRow = 0;
         blockRow + cellsPerBlock <= cellsPerAxis;
         blockRow += blockStrideInCells) {
        for (int blockColumn = 0;
             blockColumn + cellsPerBlock <= cellsPerAxis;
             blockColumn += blockStrideInCells) {
            std::vector<float> block;
            block.reserve(static_cast<std::size_t>(
                cellsPerBlock * cellsPerBlock * options.hogBins));
            for (int cellRow = 0; cellRow < cellsPerBlock; ++cellRow) {
                for (int cellColumn = 0; cellColumn < cellsPerBlock; ++cellColumn) {
                    const std::size_t offset = static_cast<std::size_t>(
                        ((blockRow + cellRow) * cellsPerAxis + blockColumn + cellColumn) *
                        options.hogBins);
                    block.insert(block.end(),
                                 cellHistograms.begin() + static_cast<std::ptrdiff_t>(offset),
                                 cellHistograms.begin() +
                                     static_cast<std::ptrdiff_t>(offset + options.hogBins));
                }
            }
            l2Normalize(block);
            for (float& value : block) {
                value = std::min(value, 0.2F);
            }
            l2Normalize(block);
            result.values.insert(result.values.end(), block.begin(), block.end());
        }
    }
    result.elapsedMilliseconds = elapsedMilliseconds(start);
    return result;
}

bool optionsValid(const cv::Mat& gray, const TraditionalFeatureOptions& options) {
    return !gray.empty() && gray.type() == CV_8UC1 && gray.rows == gray.cols &&
           options.lbpCellsPerAxis > 0 && options.lbpCellsPerAxis <= gray.rows &&
           options.lbpBins == 59 && options.gaborCellsPerAxis > 0 &&
           options.gaborCellsPerAxis <= gray.rows && options.gaborKernelSize >= 3 &&
           options.gaborKernelSize % 2 == 1 && options.gaborSigma > 0.0 &&
           !options.gaborWavelengths.empty() &&
           std::all_of(options.gaborWavelengths.begin(),
                       options.gaborWavelengths.end(),
                       [](double value) { return value > 0.0; }) &&
           options.gaborOrientations > 0 && options.gaborGamma > 0.0 &&
           options.hogCellSize > 0 && options.hogBlockSize > 0 &&
           options.hogBlockStride > 0 && options.hogBins > 0 &&
           options.hogBlockSize <= gray.cols &&
           gray.cols % options.hogCellSize == 0 &&
           options.hogBlockSize % options.hogCellSize == 0 &&
           options.hogBlockStride % options.hogCellSize == 0 &&
           (gray.cols - options.hogBlockSize) % options.hogBlockStride == 0;
}

}  // namespace

bool FeatureVector::finite() const noexcept {
    return std::all_of(values.begin(), values.end(),
                       [](float value) { return std::isfinite(value); });
}

TraditionalFeatureSet TraditionalFeatureExtractor::extract(
    const cv::Mat& preprocessedGray,
    const TraditionalFeatureOptions& options) {
    const auto start = Clock::now();
    TraditionalFeatureSet result;
    if (!optionsValid(preprocessedGray, options)) {
        result.errorMessage = QStringLiteral(
            "传统特征输入或参数无效：需要固定方形 8 位灰度 ROI 与可整除的 HOG 参数。");
        return result;
    }

    result.lbp = extractLbp(preprocessedGray, options);
    result.gabor = extractGabor(preprocessedGray, options);
    result.hog = extractHog(preprocessedGray, options);
    if (!result.lbp.finite() || !result.gabor.finite() || !result.hog.finite()) {
        result.errorMessage = QStringLiteral("特征中出现 NaN 或 Inf。");
        return result;
    }
    result.elapsedMilliseconds = elapsedMilliseconds(start);
    return result;
}

}  // namespace palmprint::feature
