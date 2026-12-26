#include "GazeCalibrator.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <vector>

// 版本 3：x=眼框归一化水平偏移，y=瞳孔绝对像素坐标；9 个中心点 + 按轴缩放最近邻。
constexpr int kCalibrationVersion = 3;

namespace {
float medianOf(const std::array<cv::Point2f, GazeCalibrator::kSamplesPerCell>& samples, bool useX)
{
    std::vector<float> v;
    v.reserve(samples.size());
    for (const auto& p : samples) v.push_back(useX ? p.x : p.y);
    std::sort(v.begin(), v.end());
    const size_t mid = v.size() / 2;
    if (v.size() % 2 == 1) return v[mid];
    return (v[mid - 1] + v[mid]) * 0.5f;
}
}

void GazeCalibrator::begin()
{
    pendingCenters_ = {};
    samples_ = {};
    cellIndex_ = 0;
    sampleCount_ = 0;
    offset_ = {};
    calibrating_ = true;
}

bool GazeCalibrator::addSample(const cv::Point2f& gaze)
{
    if (!calibrating_)
        return false;

    samples_[cellIndex_][sampleCount_] = gaze;
    ++sampleCount_;
    if (sampleCount_ < kSamplesPerCell)
        return false;

    // 稳定性检查：这一格 30 帧的抖动太大（常见于标定第一格时还在调坐姿），
    // 直接丢弃重采，免得把歪掉的中心存进去。
    {
        const auto& s = samples_[cellIndex_];
        double mx = 0.0, my = 0.0;
        for (const auto& p : s) { mx += p.x; my += p.y; }
        mx /= kSamplesPerCell;
        my /= kSamplesPerCell;
        double vx = 0.0, vy = 0.0;
        for (const auto& p : s) {
            vx += (p.x - mx) * (p.x - mx);
            vy += (p.y - my) * (p.y - my);
        }
        const float sx = static_cast<float>(std::sqrt(vx / kSamplesPerCell));
        const float sy = static_cast<float>(std::sqrt(vy / kSamplesPerCell));
        lastCellSpreadY_ = sy;
        if (sy > 1.5f || sx > 0.08f) {
            cellRejected_ = true;
            sampleCount_ = 0;
            samples_[cellIndex_] = {};
            return false;
        }
    }

    pendingCenters_[cellIndex_] = cv::Point2f(
        medianOf(samples_[cellIndex_], true),
        medianOf(samples_[cellIndex_], false));
    ++cellIndex_;
    sampleCount_ = 0;
    if (cellIndex_ == activeCount_) {
        centers_ = pendingCenters_;
        calibrating_ = false;
        calibrated_ = true;
        return true;
    }
    return false;
}

void GazeCalibrator::cancel()
{
    calibrating_ = false;
    cellIndex_ = 0;
    samples_ = {};
    sampleCount_ = 0;
}

int GazeCalibrator::targetCell() const
{
    return calibrating_ ? cellIndex_ + 1 : 0;
}

float GazeCalibrator::progress() const
{
    return calibrating_ ? static_cast<float>(sampleCount_) / kSamplesPerCell : 0.f;
}

bool GazeCalibrator::isCalibrating() const
{
    return calibrating_;
}

bool GazeCalibrator::isCalibrated() const
{
    return calibrated_;
}

int GazeCalibrator::mapToCell(const cv::Point2f& gaze) const
{
    if (!calibrated_)
        return 0;

    // 两轴量纲不同：x 是眼框归一化偏移（约 -0.1~0.3），y 是瞳孔像素坐标（约 200）。
    // 按 9 个中心在各自轴上的标准差缩放到同一尺度，再做最近邻。
    float meanX = 0.f, meanY = 0.f;
    for (int i = 0; i < activeCount_; ++i) {
        const auto& c = centers_[i]; meanX += c.x; meanY += c.y; }
    meanX /= activeCount_;
    meanY /= activeCount_;
    float varX = 0.f, varY = 0.f;
    for (int i = 0; i < activeCount_; ++i) {
        const auto& c = centers_[i];
        varX += (c.x - meanX) * (c.x - meanX);
        varY += (c.y - meanY) * (c.y - meanY);
    }
    const float sx = std::sqrt(std::max(varX / activeCount_, 1e-8f));
    const float sy = std::sqrt(std::max(varY / activeCount_, 1e-8f));

    int nearestCell = 1;
    float nearestDistance = std::numeric_limits<float>::max();
    for (int i = 0; i < activeCount_; ++i) {
        const float dx = (gaze.x - offset_.x - centers_[i].x) / sx;
        const float dy = (gaze.y - offset_.y - centers_[i].y) / sy;
        const float distance = dx * dx + dy * dy;
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearestCell = i + 1;
        }
    }
    return nearestCell;
}

bool GazeCalibrator::save(const std::string& path) const
{
    if (!calibrated_)
        return false;

    std::ofstream output(path, std::ios::trunc);
    if (!output)
        return false;
    output << "EyeGazeCalibration " << kCalibrationVersion << '\n';
    for (int i = 0; i < activeCount_; ++i)
        output << centers_[i].x << ' ' << centers_[i].y << '\n';
    return static_cast<bool>(output);
}

bool GazeCalibrator::load(const std::string& path)
{
    std::ifstream input(path);
    if (!input)
        return false;

    std::string signature;
    int version = 0;
    if (!(input >> signature >> version) || signature != "EyeGazeCalibration" ||
        version != kCalibrationVersion)
        return false;

    std::array<cv::Point2f, kCellCount> loadedCenters{};
    for (int i = 0; i < activeCount_; ++i) {
        float x = 0.f;
        float y = 0.f;
        if (!(input >> x >> y))
            return false;
        if (!std::isfinite(x) || !std::isfinite(y))
            return false;
        loadedCenters[i] = cv::Point2f(x, y);
    }

    if (!(input >> std::ws).eof()) return false;
    centers_ = loadedCenters;
    offset_ = {};
    calibrated_ = true;
    calibrating_ = false;
    return true;
}
