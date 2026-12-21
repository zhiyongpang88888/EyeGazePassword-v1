#pragma once
#include <opencv2/opencv.hpp>

// 视线平滑器：三种可切换滤波，便于报告里做对比实验。
//   EMA      —— 指数滑动平均，最简单，恒定滞后
//   OneEuro  —— 自适应低通：慢速时强平滑压抖动，快速扫视时降平滑减滞后
//   Kalman   —— 匀速模型卡尔曼，利用速度先验进一步压噪声
class GazeSmoother {
public:
    enum class Mode { EMA = 0, OneEuro = 1, Kalman = 2 };

    void setMode(Mode m) { mode_ = m; reset(); }
    Mode mode() const { return mode_; }
    static const char* modeName(Mode m);

    void reset();
    cv::Point2f update(const cv::Point2f& x, double dt);

private:
    Mode mode_ = Mode::OneEuro;

    // ---- EMA ----
    cv::Point2f ema_{0.f, 0.f};
    bool emaInit_ = false;
    float emaAlpha_ = 0.35f;

    // ---- One-Euro ----
    cv::Point2f oeX_{0.f, 0.f};
    cv::Point2f oeDx_{0.f, 0.f};
    bool oeInit_ = false;
    float oeMinCutoff_ = 1.0f;   // Hz，慢速时的截止频率
    float oeBeta_ = 0.03f;       // 速度增益，越大越跟手
    float oeDCutoff_ = 1.0f;     // 速度估计的截止频率

    // ---- Kalman（x/y 两轴独立的一维匀速模型）----
    struct AxisKalman {
        double pos = 0.0, vel = 0.0;
        double P00 = 1.0, P01 = 0.0, P10 = 0.0, P11 = 1.0;
        bool init = false;
        void reset() { init = false; pos = vel = 0.0; P00 = P11 = 1.0; P01 = P10 = 0.0; }
        double update(double z, double dt, double q, double r);
    };
    AxisKalman kx_, ky_;
    double kQ_ = 20.0;      // 过程噪声（加速度方差）
    double kR_ = 0.0025;    // 观测噪声（视线测量方差）

    cv::Point2f oneEuro(const cv::Point2f& x, double dt);
};

// 一帧交互判定结果
struct InteractionOutput {
    bool aiming = false;          // 当前落在某个格子上（候选）
    int r = -1, c = -1;           // 候选格
    bool stable = false;          // 连续 N 帧稳定，进入驻留计数
    int picked = 0;               // 本帧选中的数字 1..9（0=未选中）
    bool blink = false;           // 本帧完成一次眨眼
    int progress = 0;             // 当前格已驻留帧数（UI 进度条）
    cv::Point2f gaze{0.f, 0.f};   // 滤波后的控制量
};

// 凝视/眨眼交互防抖：
//   1) 平滑：GazeSmoother 三选一
//   2) 迟滞：进入格子阈值 > 退出阈值，边界处不来回跳
//   3) 稳定门：候选格连续 kStableFrames 帧一致才开始计时
//   4) 驻留：计时满 dwellFrames 选中；中途离开则清零
//   5) 眨眼确认：驻留过半后眨眼立即选中（E4 的“眨眼=确认”）
//   6) 选中冷却：选中后短暂忽略输入，避免同一次凝视重复触发
class DwellSelector {
public:
    void setDwellFrames(int n);
    int dwellFrames() const { return dwellFrames_; }

    void setEnterThreshold(float enter);   // 进入左右/上下列的阈值
    float enterThreshold() const { return enter_; }
    void setExitThreshold(float exit);     // 退出回中间列的阈值（应小于 enter）
    float exitThreshold() const { return exit_; }
    void setBlinkEnabled(bool on) { blinkEnabled_ = on; }
    bool blinkEnabled() const { return blinkEnabled_; }

    void setFilterMode(GazeSmoother::Mode m) { smoother_.setMode(m); }
    GazeSmoother::Mode filterMode() const { return smoother_.mode(); }

    void reset();

    // gaze: 控制量 [-1,1]；faceFound/pupilCount 用于眨眼判定；
    // allowAiming: 标定中/冷却期传 false，会清空驻留进度。
    InteractionOutput update(const cv::Point2f& gaze, bool faceFound, int pupilCount,
                             bool allowAiming, double dt);

    int currentR() const { return curR_; }
    int currentC() const { return curC_; }
    bool stable() const { return stable_; }
    bool lastBlink() const { return lastBlink_; }
    const int* progressGrid() const { return &progress_[0][0]; }
    int progressAt(int r, int c) const { return progress_[r][c]; }

private:
    static int axisCell(float v, int cur, float enter, float exit);

    int dwellFrames_ = 25;
    float enter_ = 0.38f;
    float exit_  = 0.28f;
    float idle_  = 0.15f;      // 正中央待机区（与旧版一致）
    bool blinkEnabled_ = true;
    float minBlinkProgress_ = 0.35f;   // 驻留过半才允许眨眼确认

    static constexpr int kStableFrames   = 3;
    static constexpr int kBlinkMinFrames = 2;
    static constexpr int kBlinkMaxFrames = 12;
    static constexpr int kCooldownFrames = 8;

    GazeSmoother smoother_;
    int progress_[3][3] = {};
    int curR_ = -1, curC_ = -1;      // 当前候选格（迟滞状态）
    int candR_ = -1, candC_ = -1;    // 稳定门候选
    int candCount_ = 0;
    bool stable_ = false;
    int blinkFrames_ = 0;
    bool hadPupil_ = false;
    bool lastBlink_ = false;
    int cooldown_ = 0;
};
