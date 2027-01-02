#pragma once
#include <opencv2/opencv.hpp>

// 瞳孔定位结果（坐标均为传入的眼睛 ROI 内相对坐标）
struct PupilResult {
    bool found = false;
    cv::Point2f center;      // 瞳孔圆心像素坐标
    cv::Point2f normalized;  // 归一化坐标 [0,1]x[0,1]
    float radius = 0.0f;     // Hough 圆半径；兜底路径为 0
    bool viaHough = false;   // true=圆检测命中，false=最暗点兜底
};

// 在眼睛 ROI 内定位瞳孔。
// 主路径：放大 ROI → 中值滤波 → 直方图均衡 → HoughCircles 找近似圆形的瞳孔；
// 兜底路径：Hough 未命中（模糊/反光/闭眼）时退化为全局最暗点。
// 只需 OpenCV core/imgproc，不依赖任何深度模型。
class PupilLocator {
public:
    PupilResult locate(const cv::Mat& eyeBGR);
};
