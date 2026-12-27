#pragma once

// 用 Windows GDI 把中文画到 cv::Mat 上。
// OpenCV 的 cv::putText 只支持 ASCII，所以单独提供这个小模块。
// 头文件不暴露任何 Win32 类型，主程序只依赖 OpenCV 和 std::wstring。

#include <opencv2/opencv.hpp>

#include <string>

namespace zh {

// 返回文字在指定像素高度下的宽高。
cv::Size measure(const std::wstring& text, int pixelHeight, int weight = 400);

// 以 org 为左上角绘制文字；shadow=true 时加一层黑色偏移阴影。
void draw(cv::Mat& img, const std::wstring& text, const cv::Point& org,
          int pixelHeight, const cv::Scalar& color, int weight = 400,
          bool shadow = true);

// 自动缩小字号直到宽度不超过 maxWidth，返回实际使用的像素高度。
int drawFit(cv::Mat& img, const std::wstring& text, const cv::Point& org,
            int maxWidth, int maxPixelHeight, const cv::Scalar& color,
            int weight = 400, bool shadow = true);

}  // namespace zh
