#pragma once

#include <array>
#include <opencv2/core.hpp>
#include <string>

class GazeCalibrator {
public:
    static constexpr int kCellCount = 9;
    static constexpr int kSamplesPerCell = 30;

    explicit GazeCalibrator(bool six = false) : activeCount_(six ? 6 : kCellCount) {}
    void begin();
    bool addSample(const cv::Point2f& gaze);
    void cancel();
    int targetCell() const;
    float progress() const;
    bool isCalibrating() const;
    bool isCalibrated() const;
    int mapToCell(const cv::Point2f& gaze) const;
    bool save(const std::string& path) const;
    bool load(const std::string& path);

    // 测试前自动对中：先看中央格约 1 秒，把实测值与第 5 格标定中心的差记为平移偏移，
    // 之后映射时先减掉它（解决标定→测试之间的整体平移，实测每次测试可差 5~10 px）。
    cv::Point2f centerOf(int cell) const { return centers_[cell - 1]; }
    void setOffset(const cv::Point2f& offset) { offset_ = offset; }
    cv::Point2f offset() const { return offset_; }
    void clearOffset() { offset_ = cv::Point2f(0.f, 0.f); }

    // 标定稳定性检查：某格 30 帧抖动过大（中途动了）时丢弃重采。
    // consumeRejectedCell() 读一次即清零；lastCellSpreadY() 是最近被拒那一格的 y 标准差。
    bool consumeRejectedCell() { const bool r = cellRejected_; cellRejected_ = false; return r; }
    float lastCellSpreadY() const { return lastCellSpreadY_; }

private:
    const int activeCount_;
    cv::Point2f offset_{0.f, 0.f};
    bool cellRejected_ = false;
    float lastCellSpreadY_ = 0.f;
    std::array<cv::Point2f, kCellCount> centers_{};
    std::array<cv::Point2f, kCellCount> pendingCenters_{};
    // 每格保留原始样本，最后取中值：均值容易被离群样本拉偏。
    std::array<std::array<cv::Point2f, kSamplesPerCell>, kCellCount> samples_{};
    int cellIndex_ = 0;
    int sampleCount_ = 0;
    bool calibrating_ = false;
    bool calibrated_ = false;
};
