#include "palmprint/landmark/visualization.h"

#include <opencv2/imgproc.hpp>

#include <utility>
#include <string>
#include <vector>

namespace palmprint::landmark {

cv::Mat drawHandLandmarks(const cv::Mat& image,
                          const HandLandmarks& landmarks,
                          const std::array<cv::Point2f, 4>* roiCorners) {
    if (image.empty()) {
        return {};
    }
    cv::Mat output = image.clone();
    constexpr std::pair<int, int> connections[] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 4},
        {0, 5}, {5, 6}, {6, 7}, {7, 8},
        {5, 9}, {9, 10}, {10, 11}, {11, 12},
        {9, 13}, {13, 14}, {14, 15}, {15, 16},
        {13, 17}, {17, 18}, {18, 19}, {19, 20}, {0, 17}
    };
    for (const auto& connection : connections) {
        cv::line(output,
                 landmarks.points[static_cast<std::size_t>(connection.first)],
                 landmarks.points[static_cast<std::size_t>(connection.second)],
                 cv::Scalar(40, 210, 255),
                 2,
                 cv::LINE_AA);
    }
    for (int index = 0; index < 21; ++index) {
        const cv::Point2f point = landmarks.points[static_cast<std::size_t>(index)];
        cv::circle(output, point, 4, cv::Scalar(30, 60, 240), cv::FILLED, cv::LINE_AA);
        cv::putText(output,
                    std::to_string(index),
                    point + cv::Point2f(5.0F, -5.0F),
                    cv::FONT_HERSHEY_SIMPLEX,
                    0.38,
                    cv::Scalar(255, 255, 255),
                    1,
                    cv::LINE_AA);
    }
    if (roiCorners != nullptr) {
        std::vector<cv::Point> polygon;
        polygon.reserve(4);
        for (const cv::Point2f& point : *roiCorners) {
            polygon.emplace_back(cvRound(point.x), cvRound(point.y));
        }
        const cv::Point* points = polygon.data();
        const int count = static_cast<int>(polygon.size());
        cv::polylines(output, &points, &count, 1, true, cv::Scalar(70, 240, 80), 3,
                      cv::LINE_AA);
        const cv::Point2f topCenter = ((*roiCorners)[0] + (*roiCorners)[1]) * 0.5F;
        const cv::Point2f bottomCenter = ((*roiCorners)[2] + (*roiCorners)[3]) * 0.5F;
        cv::arrowedLine(output,
                        bottomCenter,
                        topCenter,
                        cv::Scalar(255, 150, 40),
                        2,
                        cv::LINE_AA,
                        0,
                        0.15);
    }
    return output;
}

}  // namespace palmprint::landmark
