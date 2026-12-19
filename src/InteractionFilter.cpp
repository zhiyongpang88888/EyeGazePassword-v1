#include "InteractionFilter.h"
#include <algorithm>
#include <cmath>

namespace {
const double kPi = 3.14159265358979323846;

double alphaForCutoff(double cutoffHz, double dt)
{
    if (cutoffHz <= 0.0 || dt <= 0.0) return 1.0;
    double tau = 1.0 / (2.0 * kPi * cutoffHz);
    return 1.0 / (1.0 + tau / dt);
}
} // namespace

const char* GazeSmoother::modeName(Mode m)
{
    switch (m) {
    case Mode::EMA:     return "EMA";
    case Mode::OneEuro: return "ONE-EURO";
    case Mode::Kalman:  return "KALMAN";
    default:            return "?";
    }
}

void GazeSmoother::reset()
{
    ema_ = cv::Point2f(0.f, 0.f);
    emaInit_ = false;
    oeX_ = cv::Point2f(0.f, 0.f);
    oeDx_ = cv::Point2f(0.f, 0.f);
    oeInit_ = false;
    kx_.reset();
    ky_.reset();
}

double GazeSmoother::AxisKalman::update(double z, double dt, double q, double r)
{
    if (!init) {
        pos = z; vel = 0.0; init = true;
        P00 = r; P01 = P10 = 0.0; P11 = 1.0;
        return pos;
    }
    if (dt <= 0.0) dt = 1.0 / 30.0;

    // 预测：F = [[1,dt],[0,1]]
    const double p00 = P00 + dt * (P10 + P01) + dt * dt * P11 + q * dt * dt * dt / 3.0;
    const double p01 = P01 + dt * P11 + q * dt * dt / 2.0;
    const double p10 = P10 + dt * P11 + q * dt * dt / 2.0;
    const double p11 = P11 + q * dt;
    pos += vel * dt;

    // 更新：H = [1,0]
    const double S  = p00 + r;
    const double k0 = p00 / S;
    const double k1 = p10 / S;
    const double y  = z - pos;
    pos += k0 * y;
    vel += k1 * y;

    P00 = (1.0 - k0) * p00;
    P01 = (1.0 - k0) * p01;
    P10 = p10 - k1 * p00;
    P11 = p11 - k1 * p01;
    return pos;
}

cv::Point2f GazeSmoother::oneEuro(const cv::Point2f& x, double dt)
{
    if (!oeInit_) {
        oeX_ = x;
        oeDx_ = cv::Point2f(0.f, 0.f);
        oeInit_ = true;
        return x;
    }
    if (dt <= 0.0) dt = 1.0 / 30.0;

    const cv::Point2f dx((float)((x.x - oeX_.x) / dt),
                         (float)((x.y - oeX_.y) / dt));
    const double aD = alphaForCutoff(oeDCutoff_, dt);
    oeDx_.x = (float)(aD * dx.x + (1.0 - aD) * oeDx_.x);
    oeDx_.y = (float)(aD * dx.y + (1.0 - aD) * oeDx_.y);

    const double speed = std::sqrt((double)oeDx_.x * oeDx_.x + (double)oeDx_.y * oeDx_.y);
    const double cutoff = oeMinCutoff_ + oeBeta_ * speed;
    const double a = alphaForCutoff(cutoff, dt);
    oeX_.x = (float)(a * x.x + (1.0 - a) * oeX_.x);
    oeX_.y = (float)(a * x.y + (1.0 - a) * oeX_.y);
    return oeX_;
}

cv::Point2f GazeSmoother::update(const cv::Point2f& x, double dt)
{
    switch (mode_) {
    case Mode::EMA:
        if (!emaInit_) { ema_ = x; emaInit_ = true; }
        else ema_ = ema_ * (1.f - emaAlpha_) + x * emaAlpha_;
        return ema_;

    case Mode::Kalman: {
        if (dt <= 0.0) dt = 1.0 / 30.0;
        // 单帧跳变保护：瞳孔误检可能给出远离的野值，先限幅
        cv::Point2f xin = x;
        xin.x = std::max(-1.f, std::min(1.f, xin.x));
        xin.y = std::max(-1.f, std::min(1.f, xin.y));
        float px = (float)kx_.update(xin.x, dt, kQ_, kR_);
        float py = (float)ky_.update(xin.y, dt, kQ_, kR_);
        return cv::Point2f(std::max(-1.f, std::min(1.f, px)),
                           std::max(-1.f, std::min(1.f, py)));
    }

    case Mode::OneEuro:
    default:
        return oneEuro(x, dt);
    }
}

void DwellSelector::reset()
{
    smoother_.reset();
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            progress_[r][c] = 0;
    curR_ = curC_ = -1;
    candR_ = candC_ = -1;
    candCount_ = 0;
    stable_ = false;
    blinkFrames_ = 0;
    hadPupil_ = false;
    lastBlink_ = false;
    cooldown_ = 0;
}

void DwellSelector::setDwellFrames(int n)
{
    dwellFrames_ = std::max(1, n);
}

void DwellSelector::setEnterThreshold(float enter)
{
    enter_ = std::max(0.16f, std::min(0.90f, enter));
    if (exit_ >= enter_) exit_ = std::max(0.1f, enter_ - 0.08f);
}

void DwellSelector::setExitThreshold(float exit)
{
    exit_ = std::max(0.08f, std::min(enter_ - 0.02f, exit));
}

// 单轴迟滞：已经在左/右列时，用更小的 exit 阈值才退回中间列；
// 从中间列进入两侧用更大的 enter 阈值。这样边界抖动不会来回跳格。
int DwellSelector::axisCell(float v, int cur, float enter, float exit)
{
    if (cur == 0) {
        if (v > -exit) return (v < enter) ? 1 : 2;
        return 0;
    }
    if (cur == 2) {
        if (v < exit) return (v > -enter) ? 1 : 0;
        return 2;
    }
    // cur == 1 或未定
    if (v < -enter) return 0;
    if (v > enter) return 2;
    return 1;
}

InteractionOutput DwellSelector::update(const cv::Point2f& gaze, bool faceFound,
                                        int pupilCount, bool allowAiming, double dt)
{
    InteractionOutput o;
    o.gaze = smoother_.update(gaze, dt);
    lastBlink_ = false;

    if (cooldown_ > 0) --cooldown_;

    // ---------- 眨眼检测 ----------
    bool blinkEvent = false;
    if (!faceFound) {
        blinkFrames_ = 0;
        hadPupil_ = false;
    } else if (pupilCount == 0) {
        if (hadPupil_) ++blinkFrames_;
    } else {
        // 眼睛重新睁开：如果刚才连续若干帧没有瞳孔，就是一次眨眼
        if (blinkFrames_ >= kBlinkMinFrames && blinkFrames_ <= kBlinkMaxFrames)
            blinkEvent = true;
        blinkFrames_ = 0;
        hadPupil_ = true;
    }
    lastBlink_ = blinkEvent;

    // ---------- 迟滞映射到格子 ----------
    bool aiming = false;
    int r = -1, c = -1;
    if (faceFound && allowAiming && cooldown_ <= 0) {
        const bool idle = std::fabs(o.gaze.x) < idle_ && std::fabs(o.gaze.y) < idle_;
        if (!idle) {
            c = axisCell(o.gaze.x, curC_, enter_, exit_);
            r = axisCell(o.gaze.y, curR_, enter_, exit_);
            aiming = true;
        }
    }

    // ---------- 稳定门 ----------
    if (aiming) {
        if (r == candR_ && c == candC_) ++candCount_;
        else { candR_ = r; candC_ = c; candCount_ = 1; }
        curR_ = r;
        curC_ = c;
    } else {
        candR_ = candC_ = -1;
        candCount_ = 0;
        curR_ = curC_ = -1;
    }
    stable_ = aiming && candCount_ >= kStableFrames;

    // ---------- 驻留计时 ----------
    if (stable_) {
        ++progress_[r][c];
        if (progress_[r][c] >= dwellFrames_) {
            o.picked = r * 3 + c + 1;
        }
    }

    // ---------- 眨眼确认：驻留过半后眨眼立即选中 ----------
    if (o.picked == 0 && blinkEvent && blinkEnabled_ && stable_ && r >= 0 && c >= 0) {
        const int need = (int)(minBlinkProgress_ * (float)dwellFrames_);
        if (progress_[r][c] >= need)
            o.picked = r * 3 + c + 1;
    }

    if (o.picked > 0) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                progress_[i][j] = 0;
        stable_ = false;
        cooldown_ = kCooldownFrames;
    } else if (!stable_) {
        // 离开当前格/丢脸/标定中：要求重新连续驻留
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                progress_[i][j] = 0;
    }

    o.aiming = aiming;
    o.r = r;
    o.c = c;
    o.stable = stable_;
    o.blink = blinkEvent;
    o.progress = (stable_ && r >= 0 && c >= 0) ? progress_[r][c] : 0;
    return o;
}
