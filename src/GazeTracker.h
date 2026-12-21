#pragma once
#include <opencv2/opencv.hpp>

// 单只眼睛的检测结果（相对人脸框的坐标）
struct EyeInfo {
    cv::Rect box;        // 眼睛在整幅图像中的矩形
    cv::Point2f pupil;   // 瞳孔中心（整幅图像坐标）
    bool hasPupil = false;
};

// 控制模式：融合（头+眼）/ 只用眼睛 / 只用头部
enum class ControlMode { Fused = 0, EyeOnly = 1, HeadOnly = 2 };

// 引导式标定结果：
//   眼通道：9 点网格（3x3）标定，按网格分片做双线性反解，比单一 center/scale 线性映射
//           更贴合每个人的眼球运动非线性；查表失败时退回 center/scale 线性映射。
//   头通道：沿用 5 点（中心+上下左右）求 center/scale。
// 每个通道独立有效，某个通道标定失败时可以保留旧值或退回自动量程。
struct CalibData {
    bool eyeValid = false;
    bool headValid = false;
    cv::Point2f eyeCenter{0.f, 0.f};
    cv::Point2f eyeScale{0.2f, 0.2f};
    cv::Point2f headCenter{0.f, 0.f};
    cv::Point2f headScale{0.1f, 0.1f};

    // 9 点网格：eyeGrid[r][c] 是注视目标 (r,c) 时测到的原始眼动值，
    // 目标归一化坐标固定为 x = c-1、y = r-1。
    bool eyeGridValid = false;
    cv::Point2f eyeGrid[3][3] = {};
    float eyeRms = 0.f;        // 标定回代 RMS 误差（归一化单位，越小越好）
};

// 一帧的检测结果
struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    cv::Point2f gazeEye  = {0.f, 0.f};  // 眼睛分量，[-1,1]
    cv::Point2f gazeHead = {0.f, 0.f};  // 头部分量，[-1,1]
    cv::Point2f rawEye   = {0.f, 0.f};  // 未扣结构偏置的原始眼动（标定/调试）
    cv::Point2f rawHead  = {0.f, 0.f};  // 未做自动量程的原始头动
    bool poseFresh = false;             // 本帧姿态项是新测的（false=丢检保持）
    // 当前模式下的控制量，范围 [-1,1]，(0,0) 表示待机区 —— 九宫格只消费这一个
    cv::Point2f gaze = {0.f, 0.f};
};

// 【任务2/3/4】人脸检测 + 人眼检测 + 视线估计（眼睛 + 头部双通道融合）
//
// 视线在人体上的真实分解是 world ≈ head + eye（小角度下头姿角与眼球角直接相加），
// 所以这里把两条通道分别估出来再融合：
//   眼通道：瞳孔在眼框中的相对位置（眼球相对头的转角）
//   头通道：脸框相对中立位的位移（头的平移）+ 眼中点在脸框内的相对位置（头的转角）
// 两条通道都按"镜像所见即所得"约定：向右/向下为正。
class GazeTracker {
public:
    // 融合权重：两者相关运动时约等于把眼睛量程原样保留，单独用某一通道时仍够得着边缘格
    static constexpr float kEyeWeight  = 0.55f;
    static constexpr float kHeadWeight = 0.55f;

    // 头通道内部：平移是主力（信噪比高），转角项只有脸宽的百分之几，只当辅助
    static constexpr float kTransWeight = 0.70f;
    static constexpr float kPoseWeight  = 0.30f;

    // cascadeDir: haarcascade xml 文件所在目录
    bool load(const std::string& cascadeDir);

    // 输入 BGR 帧，输出检测结果
    TrackResult process(const cv::Mat& frame);

    void setControlMode(ControlMode m) { mode_ = m; }
    ControlMode controlMode() const { return mode_; }

    // 把当前姿态设为中立位/零位（按键 C 触发）：脸位置、眼中点结构偏置、瞳孔零位一起重取
    void resetHeadReference() { headRefInit_ = false; poseBiasInit_ = false; eyeBiasInit_ = false; }

    void setPoseEnabled(bool on) { poseEnabled_ = on; }
    bool poseEnabled() const { return poseEnabled_; }

    // ---------- 引导式标定（9 点眼网格 + 5 点头） ----------
    void startCalibration();                 // 按键 K / 菜单
    void cancelCalibration();                // 标定中按 ESC
    bool isCalibrating() const { return calibPhase_ != CalibPhase::Idle; }
    bool calibrationValid() const { return calib_.eyeValid || calib_.headValid; }
    bool hasEyeCalibration() const { return calib_.eyeValid; }
    bool hasEyeGrid() const { return calib_.eyeGridValid; }
    bool hasHeadCalibration() const { return calib_.headValid; }
    bool calibLastEyeOk() const { return calibEyeOk_; }
    bool calibLastHeadOk() const { return calibHeadOk_; }
    bool calibHeadPhase() const { return calibIndex_ >= kEyeSteps; }
    bool calibPreparing() const { return calibPhase_ == CalibPhase::Prepare; }
    int calibStep() const;                   // 当前阶段内的 0 基序号
    int calibTotal() const;                  // 当前阶段总点数（眼 9 / 头 5）
    float calibProgress() const;             // 当前点采集进度 0..1
    void calibTargetCell(int& r, int& c) const;
    bool consumeCalibFinished();
    float calibEyeRms() const { return calib_.eyeRms; }

    void recenterCalibration();              // 按键 C：以当前姿态重取零位
    void clearCalibration();                 // 按键 X：回到自动量程
    bool loadCalibration(const std::string& path);
    bool saveCalibration(const std::string& path) const;
    const CalibData& calibration() const { return calib_; }

private:
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    // 在眼睛 ROI 内找瞳孔（暗区质心）
    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut);

    // 头部方向：平移 + 转角两个子项，rawOut 返回未量程的原始头动（供标定用）
    cv::Point2f estimateHead(const TrackResult& r, bool& poseFresh, cv::Point2f& rawOut);

    // 自动量程：用历史极值把实际范围拉伸到 [-1,1]（简化版标定）
    static float autoRange(float v, float& ext, float floorVal, float gain = 1.f);

    // ---------- 引导式标定状态 ----------
    enum class CalibPhase { Idle, Prepare, Settle, Collect };
    static constexpr int kEyeSteps            = 9;   // 眼：3x3 全部格子
    static constexpr int kHeadSteps           = 5;   // 头：中心+上下左右
    static constexpr int kCalibSteps          = kEyeSteps + kHeadSteps;
    static constexpr int kCalibPrepareFrames  = 30;
    static constexpr int kCalibSettleFrames   = 15;
    static constexpr int kCalibCollectFrames  = 40;
    static constexpr int kCalibMinSamples     = 15;
    static constexpr float kMinEyeScale       = 0.08f;
    static constexpr float kMinHeadScale      = 0.012f;

    CalibData calib_;
    CalibPhase calibPhase_ = CalibPhase::Idle;
    int calibIndex_ = 0;                 // 0..kEyeSteps-1 眼点；之后为头点
    int calibPhaseFrames_ = 0;
    bool calibFinished_ = false;
    bool calibEyeOk_ = false;            // 本次标定的眼通道是否成功
    bool calibHeadOk_ = false;           // 本次标定的头通道是否成功
    bool calibFreezeRef_ = false;        // 头相位期间冻结中立位，保证幅度可测
    cv::Point2f rawEye_{0.f, 0.f};
    cv::Point2f rawHead_{0.f, 0.f};
    std::vector<cv::Point2f> calibEyeSamples_[kEyeSteps];
    std::vector<cv::Point2f> calibHeadSamples_[kHeadSteps];

    void updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                           bool eyeOk, bool headOk);
    void finishCalibration();
    void resetUncalibratedRefs();   // 只重置未标定通道的零位，避免破坏已标定通道
    static float medianValue(std::vector<float>& v);
    static cv::Point2f medianPoint(std::vector<cv::Point2f>& v);

    // 9 点网格映射：原始眼动 -> 归一化 [-1,1]
    static cv::Point2f mapEyeGrid(const cv::Point2f grid[3][3], const cv::Point2f& raw);
    // 单点采样离散度（相对中位数的 RMS 距离），用于标定质量评估
    static float sampleScatter(const std::vector<cv::Point2f>& v, const cv::Point2f& med);

    // ---------- 眼通道状态 ----------
    cv::Point2f smoothGaze_{0.f, 0.f};   // 指数滑动平均后的视线
    cv::Point2f eyeBias_{0.f, 0.f};      // 瞳孔"正前方"零位（眼框几何导致的结构性偏置）
    bool eyeBiasInit_ = false;
    int eyeBiasN_ = 0;                   // 零位收敛期计数（前几个样本不作数）
    int framesLostEyes_ = 0;             // 连续没检到眼睛的帧数
    float extX_ = 0.30f;                 // x 轴历史极值（缓慢遗忘）
    float extY_ = 0.30f;                 // y 轴历史极值

    // ---------- 头通道状态 ----------
    ControlMode mode_ = ControlMode::Fused;
    bool poseEnabled_ = true;
    cv::Point2f headRef_{0.f, 0.f};      // 头部中立位（像素）
    bool headRefInit_ = false;
    int headRefN_ = 0;                   // 中立位收敛期计数
    cv::Point2f poseBias_{0.f, 0.f};     // 眼中点在脸框内的结构偏置
    bool poseBiasInit_ = false;
    int poseBiasN_ = 0;                  // 结构偏置收敛期计数
    cv::Point2f lastPose_{0.f, 0.f};     // 姿态项保持值（丢检时用）
    int framesNoPose_ = 0;
    cv::Point2f smoothHead_{0.f, 0.f};
    float extTx_ = 0.10f, extTy_ = 0.10f;   // 平移量程（脸宽的 10% 起步）
    float extPx_ = 0.006f, extPy_ = 0.006f; // 转角量程（脸宽的 0.6% 起步）

    // ---------- 输出 ----------
    cv::Point2f lastCtl_{0.f, 0.f};
};
