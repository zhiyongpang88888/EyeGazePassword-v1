#pragma once

// 眼动/头动双通道视线估计与 5+5 点标定。
// 这个类只依赖 OpenCV，不包含任何界面代码，方便移植。

#include <opencv2/opencv.hpp>

#include <string>
#include <vector>

// 一只眼睛的检测结果。
struct EyeInfo {
    cv::Rect box;                     // 眼睛在整幅图像中的矩形
    cv::Point2f pupil{0.f, 0.f};      // 瞳孔中心（整幅图像坐标）
    bool hasPupil = false;            // 本帧是否成功找到瞳孔
};

// 控制模式：眼+头融合 / 只用眼 / 只用头。
enum class ControlMode { Fused = 0, EyeOnly = 1, HeadOnly = 2 };

// 标定结果：原始值 -> [-1,1] 的线性映射参数。
struct CalibData {
    bool eyeValid = false;
    bool headValid = false;
    cv::Point2f eyeCenter{0.f, 0.f};
    cv::Point2f eyeScale{0.2f, 0.2f};
    cv::Point2f headCenter{0.f, 0.f};
    cv::Point2f headScale{0.1f, 0.1f};
};

// 一帧的最终输出，是算法层和界面层之间唯一的契约。
struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    cv::Point2f gazeEye{0.f, 0.f};    // 眼睛通道，[-1,1]
    cv::Point2f gazeHead{0.f, 0.f};   // 头部通道，[-1,1]
    cv::Point2f rawEye{0.f, 0.f};     // 未扣结构偏置的原始眼动
    cv::Point2f rawHead{0.f, 0.f};    // 未做自动量程的原始头动
    bool poseFresh = false;           // 本帧头部转角项是否为新值
    cv::Point2f gaze{0.f, 0.f};       // 当前模式下的最终控制量
};

class GazeTracker {
public:
    static constexpr float kEyeWeight   = 0.55f;
    static constexpr float kHeadWeight  = 0.55f;
    static constexpr float kTransWeight = 0.70f;
    static constexpr float kPoseWeight  = 0.30f;

    // 加载 Haar 模型；cascadeDir 是包含 xml 的目录。
    bool load(const std::string& cascadeDir);

    // 处理一帧 BGR 图像。
    TrackResult process(const cv::Mat& frameBgr);

    void setControlMode(ControlMode m) { mode_ = m; }
    ControlMode controlMode() const { return mode_; }

    void resetHeadReference() {
        headRefInit_ = false;
        poseBiasInit_ = false;
        eyeBiasInit_ = false;
    }

    void setPoseEnabled(bool on) { poseEnabled_ = on; }
    bool poseEnabled() const { return poseEnabled_; }

    // 标定控制与查询。
    void startCalibration();
    void cancelCalibration();
    bool isCalibrating() const { return calibPhase_ != CalibPhase::Idle; }
    bool calibrationValid() const { return calib_.eyeValid || calib_.headValid; }
    bool eyeCalibrated() const { return calib_.eyeValid; }
    bool headCalibrated() const { return calib_.headValid; }
    float calibProgress() const;
    void calibTargetCell(int& r, int& c) const;
    int calibStep() const {
        return calibIndex_ < kCalibSteps ? calibIndex_ : calibIndex_ - kCalibSteps;
    }
    int calibTotal() const { return kCalibSteps; }
    bool calibHeadPhase() const { return calibIndex_ >= kCalibSteps; }
    bool calibPreparing() const { return calibPhase_ == CalibPhase::Prepare; }
    bool calibSettling() const { return calibPhase_ == CalibPhase::Settle; }
    bool calibEyeOk() const { return calibEyeOk_; }
    bool calibHeadOk() const { return calibHeadOk_; }

    // 读一次就清掉“标定完成”事件。
    bool consumeCalibFinished() {
        const bool v = calibFinished_;
        calibFinished_ = false;
        return v;
    }

    void clearCalibration();
    void recenterCalibration();

    bool saveCalibration(const std::string& path) const;
    bool loadCalibration(const std::string& path);

private:
    enum class CalibPhase { Idle, Prepare, Settle, Collect };

    static constexpr int   kCalibSteps         = 5;
    static constexpr int   kCalibPrepareFrames = 30;
    static constexpr int   kCalibSettleFrames  = 15;
    static constexpr int   kCalibCollectFrames = 40;
    static constexpr int   kCalibMinSamples    = 15;
    static constexpr float kMinEyeScale        = 0.08f;
    static constexpr float kMinHeadScale       = 0.012f;

    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut) const;
    cv::Point2f estimateHead(const TrackResult& r, bool& poseFresh, cv::Point2f& rawOut);
    static float autoRange(float v, float& ext, float floorVal, float gain = 1.f);
    static float medianValue(std::vector<float>& v);
    static cv::Point2f medianPoint(std::vector<cv::Point2f>& v);

    void resetUncalibratedRefs();
    void updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                           bool eyeOk, bool headOk);
    void finishCalibration();

    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    CalibData calib_;
    CalibPhase calibPhase_ = CalibPhase::Idle;
    int calibIndex_ = 0;
    int calibPhaseFrames_ = 0;
    bool calibFinished_ = false;
    bool calibEyeOk_ = false;
    bool calibHeadOk_ = false;
    bool calibFreezeRef_ = false;
    cv::Point2f rawEye_{0.f, 0.f};
    cv::Point2f rawHead_{0.f, 0.f};
    std::vector<cv::Point2f> calibEyeSamples_[kCalibSteps];
    std::vector<cv::Point2f> calibHeadSamples_[kCalibSteps];

    cv::Point2f smoothGaze_{0.f, 0.f};
    cv::Point2f eyeBias_{0.f, 0.f};
    bool eyeBiasInit_ = false;
    int eyeBiasN_ = 0;
    int framesLostEyes_ = 0;
    float extX_ = 0.30f;
    float extY_ = 0.30f;

    ControlMode mode_ = ControlMode::Fused;
    bool poseEnabled_ = true;
    cv::Point2f headRef_{0.f, 0.f};
    bool headRefInit_ = false;
    int headRefN_ = 0;
    cv::Point2f poseBias_{0.f, 0.f};
    bool poseBiasInit_ = false;
    int poseBiasN_ = 0;
    cv::Point2f lastPose_{0.f, 0.f};
    int framesNoPose_ = 0;
    cv::Point2f smoothHead_{0.f, 0.f};
    float extTx_ = 0.10f;
    float extTy_ = 0.10f;
    float extPx_ = 0.006f;
    float extPy_ = 0.006f;

    cv::Point2f lastCtl_{0.f, 0.f};
};
