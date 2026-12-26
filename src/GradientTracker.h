#pragma once
#include <deque>
#include <opencv2/opencv.hpp>

namespace grid {
// 单只眼睛的检测结果（原图坐标）
struct EyeInfo {
    cv::Rect box;        // 眼睛在整幅图像中的矩形
    cv::Point2f pupil;   // 瞳孔中心（整幅图像坐标）
    bool hasPupil = false;
};

// 一帧的检测结果
struct TrackResult {
    bool faceFound = false;
    bool gazeValid = false;  // 本帧是否成功定位到至少一只眼睛的瞳孔
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    // 单帧视线特征：x = 瞳孔相对眼框中心的归一化水平偏移，y = 瞳孔绝对 y（像素）。
    cv::Point2f rawGaze{0.f, 0.f};
    // 最近若干个有效 rawGaze 的逐分量中值。用于标定后的映射，抑制单帧跳变。
    cv::Point2f rawGazeSmooth{0.f, 0.f};
    // 视线偏移，范围大约 [-1, 1]，(0,0) 表示看正前方
    cv::Point2f gaze = {0.f, 0.f};
};

// 【任务2/3/4】人脸检测 + 人眼检测 + 粗略视线估计
// 梯度投票与亚像素细化，保留逐帧和中值滤波特征。
class GazeTracker {
public:
    // cascadeDir: haarcascade xml 文件所在目录
    bool load(const std::string& cascadeDir);

    // 输入 BGR 帧，输出检测结果
    TrackResult process(const cv::Mat& frame);

    // 只使用指定一侧的眼睛参与视线特征：0=图像左侧，1=图像右侧，-1=自动（左右各一只都可用）
    void setForcedEyeSide(int side) { forcedEyeSide_ = side; }

private:
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    // 稳定化状态：平滑 + 丢眼保持（防止十字乱跳，学生可换成卡尔曼滤波）
    cv::Point2f smoothGaze_{0.f, 0.f};   // 指数滑动平均后的视线
    int framesLostEyes_ = 0;             // 连续没检到眼睛的帧数

    // 自动量程：瞳孔物理移动小，原始偏移通常到不了 ±0.35 的分界线，
    // 用历史极值把实际范围拉伸到 [-1,1]（简化版"标定"，仅用于未标定的演示路径）
    float extX_ = 0.30f;                 // x 轴历史极值（缓慢遗忘）
    float extY_ = 0.30f;                 // y 轴历史极值

    std::deque<cv::Point2f> rawHistory_; // 最近若干个有效 rawGaze，用于中值滤波
    int forcedEyeSide_ = -1;             // -1 自动 / 0 左 / 1 右

    // 在眼睛 ROI 内找瞳孔（梯度投票）
    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut);
};
} // namespace grid
