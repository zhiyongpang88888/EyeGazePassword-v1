#pragma once
#include <opencv2/opencv.hpp>

// 单只眼睛的检测结果（相对人脸框的坐标）
struct EyeInfo {
    cv::Rect box;        // 眼睛在整幅图像中的矩形
    cv::Point2f pupil;   // 瞳孔中心（整幅图像坐标）
    bool hasPupil = false;
};

// 控制模式：融合（头+眼）/ 只用眼睛 / 只用头部 / 相对增益头控
// RELATIVE（相对增益头控）移植自学生项目（25308202 许宇轩）的
// HeadPoseEstimator + GazeMapper：双眼中点相对中性位的偏移，乘可调增益后
// 直接映射成屏幕位置（含死区 + 增益调节），详见 头动控制改进说明.md
enum class ControlMode { Fused = 0, EyeOnly = 1, HeadOnly = 2, Relative = 3 };

// 引导式标定结果：把原始通道值线性映射到 [-1,1]
// 每个通道独立有效，某个通道标定失败时可以保留旧值或退回自动量程
struct CalibData {
    bool eyeValid = false;
    bool headValid = false;
    cv::Point2f eyeCenter{0.f, 0.f};
    cv::Point2f eyeScale{0.2f, 0.2f};
    cv::Point2f headCenter{0.f, 0.f};
    cv::Point2f headScale{0.1f, 0.1f};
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
    // RELATIVE 模式用的归一化头动信号（双眼中点优先，否则人脸中心）[0,1]
    cv::Point2f relSignal = {0.5f, 0.5f};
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

    // ---------- 相对增益头控（RELATIVE 模式，移植自学生项目的 GazeMapper） ----------
    // 标定：记录"中性位置"（自然坐姿时双眼中点的归一化坐标），去极值平均
    void beginNeutralCalibration();          // 开始采集中性位置
    void addNeutralSample(const cv::Point2f& signal);
    bool finishNeutralCalibration();         // 结束并计算中性位置（去极值平均）
    bool neutralCalibrated() const { return neutralCalibrated_; }
    cv::Point2f neutralSignal() const { return neutralSignal_; }

    // 相对控制映射：cursor[0,1] = 0.5 + gain * (signal - neutral)，带死区
    //   signal 为归一化双眼中点坐标；返回归一化屏幕坐标 [0,1]（已裁剪）
    cv::Point2f mapRelative(const cv::Point2f& signal) const;
    // 相对控制输出（含 EMA 平滑）：cursor 经指数滑动平均后再交给九宫格，
    // 压掉单帧检测抖动；重标/切换模式时调用 resetRelativeSmooth() 清掉旧状态
    cv::Point2f mapRelativeSmoothed(const cv::Point2f& signal);
    void resetRelativeSmooth() { relSmoothInit_ = false; relSmooth_ = cv::Point2f(0.5f, 0.5f); }
    void setRelativeGain(float g) { relativeGain_ = g; }
    float relativeGain() const { return relativeGain_; }
    // 相对控制用的信号：优先双眼中点（与本地项目一致），否则人脸中心；返回归一化 [0,1]
    cv::Point2f relativeSignal(const TrackResult& r, const cv::Size& frameSize) const;

    // ---------- 引导式标定（先眼通道 5 点，再头通道 5 点） ----------
    void startCalibration();                 // 按键 K / 菜单
    void cancelCalibration();                // 标定中按 ESC
    bool isCalibrating() const { return calibPhase_ != CalibPhase::Idle; }
    bool calibrationValid() const { return calib_.eyeValid || calib_.headValid; }
    bool hasEyeCalibration() const { return calib_.eyeValid; }
    bool hasHeadCalibration() const { return calib_.headValid; }
    bool calibLastEyeOk() const { return calibEyeOk_; }
    bool calibLastHeadOk() const { return calibHeadOk_; }
    bool calibHeadPhase() const { return calibIndex_ >= kCalibSteps; }
    bool calibPreparing() const { return calibPhase_ == CalibPhase::Prepare; }
    int calibStep() const { return calibIndex_ % kCalibSteps; }
    int calibTotal() const { return kCalibSteps; }
    float calibProgress() const;             // 当前点采集进度 0..1
    void calibTargetCell(int& r, int& c) const;
    bool consumeCalibFinished();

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
    static constexpr int kCalibSteps          = 5;
    static constexpr int kCalibPrepareFrames  = 30;
    static constexpr int kCalibSettleFrames   = 15;
    static constexpr int kCalibCollectFrames  = 40;
    static constexpr int kCalibMinSamples     = 15;
    static constexpr float kMinEyeScale       = 0.08f;
    static constexpr float kMinHeadScale      = 0.012f;

    CalibData calib_;
    CalibPhase calibPhase_ = CalibPhase::Idle;
    int calibIndex_ = 0;                 // 0..2*kCalibSteps-1
    int calibPhaseFrames_ = 0;
    bool calibFinished_ = false;
    bool calibEyeOk_ = false;            // 本次标定的眼通道是否成功
    bool calibHeadOk_ = false;           // 本次标定的头通道是否成功
    bool calibFreezeRef_ = false;        // 头相位期间冻结中立位，保证幅度可测
    cv::Point2f rawEye_{0.f, 0.f};
    cv::Point2f rawHead_{0.f, 0.f};
    std::vector<cv::Point2f> calibEyeSamples_[kCalibSteps];
    std::vector<cv::Point2f> calibHeadSamples_[kCalibSteps];

    void updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                           bool eyeOk, bool headOk);
    void finishCalibration();
    void resetUncalibratedRefs();   // 只重置未标定通道的零位，避免破坏已标定通道
    static float medianValue(std::vector<float>& v);
    static cv::Point2f medianPoint(std::vector<cv::Point2f>& v);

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

    // ---------- 相对增益头控（RELATIVE 模式） ----------
    cv::Point2f neutralSignal_{0.5f, 0.5f};   // 标定得到的中性位置（归一化）
    float relativeGain_ = 4.0f;               // 灵敏度（光标 = 中心 + gain*(signal-neutral)）
    std::vector<cv::Point2f> neutralSamples_; // 中性位置采样
    bool neutralCalibrated_ = false;
    cv::Point2f lastRelSignal_{0.5f, 0.5f};   // 最近一次相对信号（丢脸时保持）
    cv::Point2f relSmooth_{0.5f, 0.5f};       // EMA 平滑后的相对光标（[0,1]）
    bool relSmoothInit_ = false;              // 首帧直接取当前值，避免从 (0.5,0.5) 爬上来

    // ---------- 输出 ----------
    cv::Point2f lastCtl_{0.f, 0.f};
};
