#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <opencv2/opencv.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "ChineseText.h"
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

constexpr int kGridN = 3;
constexpr int kBarHeight = 88;

struct GridUI {
    cv::Rect cells[kGridN][kGridN];
    cv::Rect area;
};

struct CameraChoice {
    int index = -1;
    int backend = -1;
};

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

void layoutGrid(GridUI& grid, const cv::Rect& area)
{
    grid.area = area;
    const int w = area.width / kGridN;
    const int h = area.height / kGridN;
    for (int r = 0; r < kGridN; ++r)
        for (int c = 0; c < kGridN; ++c)
            grid.cells[r][c] = cv::Rect(area.x + c * w, area.y + r * h, w, h);
}

// 控制量 -> 九宫格。返回 false 表示还在中央待机区。
bool gazeToCell(const cv::Point2f& gaze, int& r, int& c,
                float dead = 0.35f, float idle = 0.15f)
{
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle)
        return false;
    c = gaze.x < -dead ? 0 : (gaze.x > dead ? 2 : 1);
    r = gaze.y < -dead ? 0 : (gaze.y > dead ? 2 : 1);
    return true;
}

// One Euro 自适应低通：手停住时用较小截止频率压抖，快速扫视时随速度
// 提高截止频率减小滞后。它只消费带时间戳的最终控制量，不改变追踪器。
class GazeSmoother {
public:
    cv::Point2f filter(const cv::Point2f& value, double dt)
    {
        if (!initialized_ || !std::isfinite(dt) || dt <= 1e-4 || dt > 0.5) {
            reset();
            initialized_ = true;
            raw_[0] = value.x;
            raw_[1] = value.y;
            filtered_[0] = value.x;
            filtered_[1] = value.y;
            derivative_[0] = 0.0;
            derivative_[1] = 0.0;
            return value;
        }

        const double values[2] = {value.x, value.y};
        cv::Point2f out;
        for (int axis = 0; axis < 2; ++axis) {
            const double dx = (values[axis] - raw_[axis]) / dt;
            const double edx = lowPass(derivative_[axis], dx, kDerivativeCutoff, dt);
            const double cutoff =
                kMinCutoff + kBeta * std::fabs(edx);
            const double next =
                lowPass(filtered_[axis], values[axis], cutoff, dt);
            raw_[axis] = values[axis];
            filtered_[axis] = next;
            derivative_[axis] = edx;
        }
        out.x = static_cast<float>(filtered_[0]);
        out.y = static_cast<float>(filtered_[1]);
        return out;
    }

    void reset() { initialized_ = false; }
    cv::Point2f filtered() const
    {
        if (!initialized_)
            return cv::Point2f(0.f, 0.f);
        return cv::Point2f(static_cast<float>(filtered_[0]),
                           static_cast<float>(filtered_[1]));
    }

private:
    static constexpr double kMinCutoff = 1.0;
    static constexpr double kBeta = 0.8;
    static constexpr double kDerivativeCutoff = 2.0;

    static double lowPass(double previous, double value, double cutoff,
                          double dt)
    {
        const double tau = 1.0 / (2.0 * 3.14159265358979323846 * cutoff);
        const double alpha = 1.0 / (1.0 + tau / dt);
        return alpha * value + (1.0 - alpha) * previous;
    }

    bool initialized_ = false;
    double raw_[2] = {};
    double filtered_[2] = {};
    double derivative_[2] = {};
};

enum class EyePhase { Unknown, Open, Closed };

struct BlinkFrame {
    EyePhase phase = EyePhase::Unknown;
    bool completed = false;
};

// 只根据现有 Haar 结果做保守的眨眼判定。双眼都稳定睁开后，若人脸一直在、
// 两只眼睛都从检测结果中消失 250~900 ms，再恢复为双眼睁开，才报告一次
// 完成的眨眼；单眼掉检、超时、丢脸或证据不清都不报告。
class BlinkDetector {
public:
    BlinkFrame update(const TrackResult& tr, double nowSec)
    {
        BlinkFrame out;
        if (!tr.faceFound || !std::isfinite(nowSec)) {
            reset();
            return out;
        }
        if (haveLast_ && nowSec < last_) {
            reset();
            return out;
        }
        haveLast_ = true;
        last_ = nowSec;

        int pupils = 0;
        for (const auto& eye : tr.eyes) {
            if (eye.hasPupil)
                ++pupils;
        }
        const bool openEvidence = pupils >= 2;
        const bool closedEvidence = tr.eyes.empty();

        if (openEvidence) {
            if (phase_ == EyePhase::Closed) {
                const double closedSec = nowSec - closedSince_;
                out.completed = closedSec >= kMinClosedSec &&
                                closedSec <= kMaxClosedSec;
                openSince_ = nowSec;
            } else if (phase_ != EyePhase::Open) {
                openSince_ = nowSec;
            }
            phase_ = EyePhase::Open;
            out.phase = EyePhase::Open;
            return out;
        }

        if (closedEvidence && phase_ == EyePhase::Open) {
            if (nowSec - openSince_ >= kMinOpenBaselineSec) {
                phase_ = EyePhase::Closed;
                closedSince_ = nowSec;
                out.phase = EyePhase::Closed;
            } else {
                phase_ = EyePhase::Unknown;
            }
            return out;
        }

        if (closedEvidence && phase_ == EyePhase::Closed) {
            if (nowSec - closedSince_ <= kMaxClosedSec) {
                out.phase = EyePhase::Closed;
                return out;
            }
            phase_ = EyePhase::Unknown;
            return out;
        }

        // 只看到一只眼、看得到眼框却找不到瞳孔等都算未知，不当作闭眼。
        phase_ = EyePhase::Unknown;
        return out;
    }

    void reset()
    {
        phase_ = EyePhase::Unknown;
        haveLast_ = false;
        last_ = 0.0;
        openSince_ = 0.0;
        closedSince_ = 0.0;
    }

private:
    static constexpr double kMinOpenBaselineSec = 0.15;
    static constexpr double kMinClosedSec = 0.25;
    static constexpr double kMaxClosedSec = 0.90;

    EyePhase phase_ = EyePhase::Unknown;
    bool haveLast_ = false;
    double last_ = 0.0;
    double openSince_ = 0.0;
    double closedSince_ = 0.0;
};

// 九宫格眼控选择状态机。所有时间都由调用方传入，绘制函数只读结果。
// 时间只在“睁眼、目标稳定且可用”的帧累计；闭眼会暂停，未知超时会取消。
class GazeInteraction {
public:
    struct Event {
        int confirmedDigit = 0;
        bool cancelled = false;
    };

    Event update(double nowSec, const cv::Point2f& gaze, EyePhase eyes,
                 bool faceFound, bool blinkCompleted)
    {
        Event ev;
        if (!faceFound) {
            const bool hadSelection = activeR_ >= 0;
            reset();
            ev.cancelled = hadSelection;
            return ev;
        }
        if (!haveTime_ || nowSec < last_) {
            reset();
            haveTime_ = true;
            last_ = nowSec;
            return ev;
        }
        const double dt = std::min(std::max(nowSec - last_, 0.0), 0.25);
        last_ = nowSec;

        if (latched_) {
            if (eyes == EyePhase::Open &&
                !cellContainsExpanded(gaze, latchR_, latchC_)) {
                latched_ = false;
                latchR_ = -1;
                latchC_ = -1;
            } else {
                return ev;
            }
        }

        if (eyes == EyePhase::Unknown) {
            if (activeR_ < 0) {
                candidateR_ = -1;
                candidateC_ = -1;
            }
            if (activeR_ >= 0) {
                unknownFor_ += dt;
                if (unknownFor_ > kUnknownCancelSec) {
                    const bool armed = armed_;
                    latch(activeR_, activeC_);
                    clearTarget();
                    ev.cancelled = armed;
                }
            }
            return ev;
        }
        if (eyes == EyePhase::Closed) {
            unknownFor_ = 0.0;
            if (activeR_ < 0) {
                candidateR_ = -1;
                candidateC_ = -1;
            }
            return ev;
        }
        unknownFor_ = 0.0;

        if (activeR_ >= 0) {
            if (cellContainsExpanded(gaze, activeR_, activeC_)) {
                candidateR_ = -1;
                candidateC_ = -1;
                if (!armed_) {
                    dwellSec_ += dt;
                    if (dwellSec_ >= kDwellSec) {
                        dwellSec_ = kDwellSec;
                        armed_ = true;
                        armedSec_ = 0.0;
                    }
                } else {
                    // 完成眨眼时闭眼期间已暂停倒计时；先处理确认，再累计
                    // 睁眼等待时间，避免恰好在边界上把确认误判为超时。
                    if (blinkCompleted) {
                        ev.confirmedDigit = activeR_ * kGridN + activeC_ + 1;
                        latch(activeR_, activeC_);
                        clearTarget();
                        return ev;
                    }
                    armedSec_ += dt;
                    if (armedSec_ >= kLongGazeCancelSec) {
                        ev.cancelled = true;
                        latch(activeR_, activeC_);
                        clearTarget();
                        return ev;
                    }
                }
                return ev;
            }

            // 真正离开原格（不是边界抖动）才取消。离开本身已经满足
            // “重新选格前先移开”，所以这里不需要再锁存。
            ev.cancelled = armed_;
            clearTarget();
        }

        int nr = -1;
        int nc = -1;
        if (!gazeToCell(gaze, nr, nc, kEnterThreshold, kIdleThreshold)) {
            candidateR_ = -1;
            candidateC_ = -1;
            return ev;
        }
        if (nr != candidateR_ || nc != candidateC_) {
            candidateR_ = nr;
            candidateC_ = nc;
            candidateSince_ = nowSec;
        }
        if (nowSec - candidateSince_ >= kCellStableSec) {
            activeR_ = candidateR_;
            activeC_ = candidateC_;
            candidateR_ = -1;
            candidateC_ = -1;
            dwellSec_ = 0.0;
            armed_ = false;
            armedSec_ = 0.0;
            unknownFor_ = 0.0;
        }
        return ev;
    }

    void reset()
    {
        haveTime_ = false;
        last_ = 0.0;
        candidateR_ = -1;
        candidateC_ = -1;
        candidateSince_ = 0.0;
        clearTarget();
        latched_ = false;
        latchR_ = -1;
        latchC_ = -1;
    }

    int activeRow() const { return activeR_; }
    int activeCol() const { return activeC_; }
    bool armed() const { return armed_; }
    bool mustLeave() const { return latched_; }
    float progress() const
    {
        if (activeR_ < 0)
            return 0.f;
        return static_cast<float>(std::min(1.0, dwellSec_ / kDwellSec));
    }

    static constexpr double kDwellSec = 1.0;
    static constexpr double kLongGazeCancelSec = 2.0;
    static constexpr double kCellStableSec = 0.18;
    static constexpr double kUnknownCancelSec = 0.5;
    static constexpr float kEnterThreshold = 0.38f;
    static constexpr float kIdleThreshold = 0.18f;
    static constexpr float kHysteresis = 0.06f;

private:
    static bool cellContainsExpanded(const cv::Point2f& gaze, int r, int c)
    {
        const float enter = kEnterThreshold - kHysteresis;
        float xmin = -2.f;
        float xmax = 2.f;
        float ymin = -2.f;
        float ymax = 2.f;
        if (c == 0)
            xmax = -enter;
        else if (c == 1) {
            xmin = -enter;
            xmax = enter;
        } else if (c == 2)
            xmin = enter;
        if (r == 0)
            ymax = -enter;
        else if (r == 1) {
            ymin = -enter;
            ymax = enter;
        } else if (r == 2)
            ymin = enter;
        return gaze.x >= xmin && gaze.x <= xmax && gaze.y >= ymin &&
               gaze.y <= ymax;
    }

    void latch(int r, int c)
    {
        latched_ = true;
        latchR_ = r;
        latchC_ = c;
    }

    void clearTarget()
    {
        activeR_ = -1;
        activeC_ = -1;
        candidateR_ = -1;
        candidateC_ = -1;
        dwellSec_ = 0.0;
        armed_ = false;
        armedSec_ = 0.0;
        unknownFor_ = 0.0;
    }

    bool haveTime_ = false;
    double last_ = 0.0;
    int activeR_ = -1;
    int activeC_ = -1;
    int candidateR_ = -1;
    int candidateC_ = -1;
    double candidateSince_ = 0.0;
    double dwellSec_ = 0.0;
    double armedSec_ = 0.0;
    double unknownFor_ = 0.0;
    bool armed_ = false;
    bool latched_ = false;
    int latchR_ = -1;
    int latchC_ = -1;
};

const wchar_t* ctrlNameZh(ControlMode m)
{
    switch (m) {
    case ControlMode::EyeOnly:
        return L"纯眼";
    case ControlMode::HeadOnly:
        return L"纯头";
    case ControlMode::Fused:
    default:
        return L"融合";
    }
}

ControlMode nextCtrl(ControlMode m)
{
    return static_cast<ControlMode>((static_cast<int>(m) + 1) % 3);
}

// ---------------------------------------------------------------------------
// 九宫格绘制
// ---------------------------------------------------------------------------

void drawGrid(cv::Mat& canvas, const GridUI& grid, int curR, int curC,
              bool armed, float progress)
{
    for (int r = 0; r < kGridN; ++r) {
        for (int c = 0; c < kGridN; ++c) {
            const bool hot = curR >= 0 && r == curR && c == curC;

            const cv::Rect cr = grid.cells[r][c];
            const cv::Rect clipped =
                cr & cv::Rect(0, 0, canvas.cols, canvas.rows);
            if (clipped.width <= 0 || clipped.height <= 0)
                continue;

            cv::Mat roi = canvas(clipped);
            const cv::Scalar base =
                hot ? (armed ? cv::Scalar(0, 100, 190)
                             : cv::Scalar(0, 150, 0))
                    : cv::Scalar(50, 50, 50);
            const double alpha = hot ? 0.55 : 0.40;
            cv::Mat layer(roi.size(), CV_8UC3, base);
            cv::addWeighted(layer, alpha, roi, 1.0 - alpha, 0.0, roi);

            cv::rectangle(canvas, cr,
                          hot ? (armed ? cv::Scalar(0, 190, 255)
                                       : cv::Scalar(0, 220, 0))
                              : cv::Scalar(90, 90, 90),
                          2);

            if (hot) {
                const float p = std::max(0.f, std::min(1.f, progress));
                const int barW =
                    static_cast<int>((cr.width - 4) * p);
                if (barW > 0) {
                    cv::rectangle(canvas,
                                  cv::Rect(cr.x + 2, cr.y + 2, barW, 6),
                                  cv::Scalar(0, 255, 255), cv::FILLED);
                }
            }

            const std::wstring label = std::to_wstring(r * kGridN + c + 1);
            const int digitFont = std::max(20, std::min(64, cr.height / 3));
            const cv::Size ts = zh::measure(label, digitFont, 700);
            const cv::Point org(cr.x + (cr.width - ts.width) / 2,
                                cr.y + (cr.height - ts.height) / 2);
            zh::draw(canvas, label, org, digitFont,
                     hot ? (armed ? cv::Scalar(0, 190, 255)
                                  : cv::Scalar(0, 255, 0))
                         : cv::Scalar(230, 230, 230),
                     700, true);
        }
    }
}

void drawOverlay(cv::Mat& frame, const TrackResult& tr)
{
    if (!tr.faceFound) {
        zh::draw(frame, L"未检测到人脸，请面向摄像头", cv::Point(20, 28), 24,
                 cv::Scalar(0, 0, 255), 400, true);
        return;
    }

    cv::rectangle(frame, tr.faceBox, cv::Scalar(0, 255, 255), 2);
    int pupils = 0;
    for (const auto& e : tr.eyes) {
        cv::rectangle(frame, e.box, cv::Scalar(255, 0, 0), 1);
        if (e.hasPupil) {
            cv::circle(frame,
                       cv::Point(cvRound(e.pupil.x), cvRound(e.pupil.y)),
                       3, cv::Scalar(0, 0, 255), cv::FILLED);
            ++pupils;
        }
    }
    std::wstring info = L"眼睛：";
    info += std::to_wstring(static_cast<int>(tr.eyes.size()));
    info += L"  瞳孔：";
    info += std::to_wstring(pupils);
    zh::draw(frame, info, cv::Point(20, 62), 20, cv::Scalar(0, 255, 255), 400,
             true);

    const cv::Point fc(tr.faceBox.x + tr.faceBox.width / 2,
                       tr.faceBox.y + tr.faceBox.height / 2);
    auto arrow = [&](const cv::Point2f& g, const cv::Scalar& color,
                     int thick) {
        const cv::Point tip(
            fc.x + static_cast<int>(g.x * 0.45f * tr.faceBox.width),
            fc.y + static_cast<int>(g.y * 0.45f * tr.faceBox.height));
        cv::line(frame, fc, tip, color, thick, cv::LINE_AA);
        cv::circle(frame, tip, 4, color, cv::FILLED);
    };
    arrow(tr.gazeEye, cv::Scalar(0, 255, 0), 2);    // 绿：眼睛
    arrow(tr.gazeHead, cv::Scalar(0, 165, 255), 2);  // 橙：头部
    arrow(tr.gaze, cv::Scalar(255, 0, 255), 1);      // 品红：融合

    const cv::Point center(frame.cols / 2, frame.rows / 2);
    const cv::Point tip(
        center.x + static_cast<int>(tr.gaze.x * 80.f),
        center.y + static_cast<int>(tr.gaze.y * 80.f));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

void drawCalibration(cv::Mat& canvas, const GridUI& grid,
                     const GazeTracker& tracker)
{
    int r = 1;
    int c = 1;
    tracker.calibTargetCell(r, c);
    if (r < 0 || r >= kGridN || c < 0 || c >= kGridN)
        return;

    const cv::Rect cr = grid.cells[r][c];
    const cv::Point center(cr.x + cr.width / 2, cr.y + cr.height / 2);

    cv::rectangle(canvas, cr, cv::Scalar(0, 220, 220), 3);
    const int radius = 16 + (tracker.calibPreparing() ? 4 : 0);
    cv::circle(canvas, center, radius, cv::Scalar(0, 255, 255),
               cv::FILLED, cv::LINE_AA);
    cv::circle(canvas, center, radius + 12, cv::Scalar(0, 200, 200), 2,
               cv::LINE_AA);

    const float p = tracker.calibProgress();
    if (p > 0.001f) {
        cv::ellipse(canvas, center, cv::Size(radius + 24, radius + 24),
                    0.0, -90.0, -90.0 + 360.0 * p, cv::Scalar(0, 255, 0), 5,
                    cv::LINE_AA);
    }

    std::wstring msg = L"标定 ";
    msg += tracker.calibHeadPhase() ? L"头动 " : L"眼动 ";
    msg += std::to_wstring(tracker.calibStep() + 1);
    msg += L"/";
    msg += std::to_wstring(tracker.calibTotal());

    if (tracker.calibPreparing())
        msg += L"  准备，请注视圆点";
    else if (tracker.calibHeadPhase())
        msg += L"  请转头看向圆点";
    else if (tracker.calibSettling())
        msg += L"  保持不动，注视圆点";
    else
        msg += L"  请注视圆点，保持头部不动";

    const int ty = std::max(6, grid.area.y - 30);
    zh::drawFit(canvas, msg,
                cv::Point(std::max(10, grid.area.x), ty),
                std::max(100, canvas.cols - 20), 22,
                cv::Scalar(0, 255, 255), 700, true);
}

std::wstring widen(const std::string& s);

void drawStatusBar(cv::Mat& canvas, const TrackResult& tr,
                   const GazeTracker& tracker, const PasswordGate& gate,
                   bool passwordMode, int calibToast, int pupils, double fps,
                   const GazeInteraction& interaction, EyePhase eyes,
                   std::int64_t nowMs)
{
    const int barH = std::min(kBarHeight, canvas.rows);
    const cv::Rect bar(0, canvas.rows - barH, canvas.cols, barH);
    cv::rectangle(canvas, bar, cv::Scalar(24, 24, 24), cv::FILLED);
    cv::line(canvas, cv::Point(0, bar.y), cv::Point(canvas.cols, bar.y),
             cv::Scalar(80, 80, 80), 1);

    auto calibName = [&tracker]() -> std::wstring {
        if (tracker.isCalibrating())
            return L"进行中";
        if (tracker.eyeCalibrated() && tracker.headCalibrated())
            return L"眼+头";
        if (tracker.eyeCalibrated())
            return L"眼动";
        if (tracker.headCalibrated())
            return L"头动";
        return L"自动";
    };

    std::wostringstream os1;
    os1 << L"模式：" << (passwordMode ? L"密码输入" : L"视线演示")
        << L"  控制：" << ctrlNameZh(tracker.controlMode())
        << L"  标定：" << calibName()
        << L"  眼睛/瞳孔：" << static_cast<int>(tr.eyes.size()) << L"/"
        << pupils << L"  帧率：" << std::fixed << std::setprecision(1) << fps;
    const std::wstring line1 = os1.str();

    std::wostringstream os2;
    os2 << L"眼动：(" << std::showpos << std::fixed << std::setprecision(2)
        << tr.gazeEye.x << L"," << tr.gazeEye.y
        << L")  头动：(" << tr.gazeHead.x << L"," << tr.gazeHead.y
        << L")  融合：(" << tr.gaze.x << L"," << tr.gaze.y << L")";
    const std::wstring line2 = os2.str();

    auto mask = [&gate]() {
        const std::size_t filled = std::min(
            gate.inputLength(), static_cast<std::size_t>(PasswordGate::kLen));
        std::wstring s(filled, L'*');
        s.append(static_cast<std::size_t>(PasswordGate::kLen) - filled, L'_');
        return s;
    };
    auto interactionHint = [&interaction, eyes]() -> std::wstring {
        if (interaction.mustLeave())
            return L"请移开视线后再选";
        if (interaction.armed())
            return L"请闭眼约0.3秒再睁开确认；继续凝视将取消";
        if (interaction.activeRow() >= 0) {
            const int percent = static_cast<int>(interaction.progress() * 100.f);
            std::wstring s = L"凝视进度 " + std::to_wstring(percent) + L"%";
            if (eyes == EyePhase::Closed)
                s += L"（闭眼已暂停）";
            else if (eyes == EyePhase::Unknown)
                s += L"（眼部信号不稳定）";
            return s;
        }
        return L"凝视约1秒后眨眼确认；空格可确认";
    };

    std::wstring line3;
    cv::Scalar color3(210, 210, 210);
    if (calibToast > 0) {
        line3 = L"标定完成：";
        if (tracker.calibEyeOk() && tracker.calibHeadOk())
            line3 += L"眼动+头动成功";
        else if (tracker.calibEyeOk())
            line3 += L"眼动成功，头动失败";
        else if (tracker.calibHeadOk())
            line3 += L"头动成功，眼动失败";
        else
            line3 += L"失败，请按K键重试";
        color3 = cv::Scalar(0, 255, 255);
    } else if (tracker.isCalibrating()) {
        line3 = L"标定中... ESC取消 V语音";
        color3 = cv::Scalar(0, 220, 220);
    } else if (passwordMode) {
        switch (gate.state()) {
        case PasswordGate::State::Unavailable:
            line3 = L"密码记录不可用：" + widen(gate.storageError());
            color3 = cv::Scalar(0, 0, 255);
            break;
        case PasswordGate::State::SetupFirst:
            line3 = widen(gate.notice()) + L" | 第1遍：" + mask() +
                    L"  " + interactionHint();
            color3 = cv::Scalar(0, 255, 255);
            break;
        case PasswordGate::State::SetupConfirm:
            line3 = widen(gate.notice()) + L" | 第2遍：" + mask() +
                    L"  " + interactionHint();
            color3 = cv::Scalar(0, 255, 255);
            break;
        case PasswordGate::State::ChangeFirst:
            line3 = widen(gate.notice()) + L" | 第1遍：" + mask() +
                    L"  " + interactionHint();
            color3 = cv::Scalar(0, 255, 255);
            break;
        case PasswordGate::State::ChangeConfirm:
            line3 = widen(gate.notice()) + L" | 第2遍：" + mask() +
                    L"  " + interactionHint();
            color3 = cv::Scalar(0, 255, 255);
            break;
        case PasswordGate::State::Locked: {
            const std::int64_t leftMs = gate.lockRemainingMs(nowMs);
            const std::int64_t secs = (leftMs + 999) / 1000;
            line3 = L"密码：" + mask() + L"  已锁定：" +
                    std::to_wstring(secs) + L" 秒后可重试";
            color3 = cv::Scalar(0, 0, 255);
            break;
        }
        case PasswordGate::State::Denied:
            line3 = L"密码错误，还可尝试 " +
                    std::to_wstring(gate.attemptsLeft()) +
                    L" 次；按 R 重试";
            color3 = cv::Scalar(0, 0, 255);
            break;
        case PasswordGate::State::Granted:
            line3 = L"验证通过；N 修改密码，R 重新锁定，M 返回演示";
            color3 = cv::Scalar(0, 255, 0);
            break;
        case PasswordGate::State::Ready:
            line3 = L"密码：" + mask();
            if (gate.attemptsLeft() < PasswordGate::kMaxAttempts)
                line3 += L"  剩余 " + std::to_wstring(gate.attemptsLeft()) +
                         L" 次（R 可重试）";
            line3 += L"  " + interactionHint();
            color3 = interaction.armed() ? cv::Scalar(0, 220, 255)
                                         : cv::Scalar(210, 210, 210);
            break;
        }
    } else {
        line3 = interactionHint() + L" | M 密码模式";
        color3 = interaction.armed() ? cv::Scalar(0, 220, 255)
                                     : cv::Scalar(210, 210, 210);
    }

    // 三行统一字号；小画面自动缩小，避免中文被裁掉。
    int statusFont = 20;
    const int maxW = std::max(100, canvas.cols - 28);
    while (statusFont > 11 &&
           (zh::measure(line1, statusFont).width > maxW ||
            zh::measure(line2, statusFont).width > maxW ||
            zh::measure(line3, statusFont).width > maxW)) {
        --statusFont;
    }

    const int lineGap = statusFont + 8;
    const int y0 = bar.y + 6;
    const int y1 = y0 + lineGap;
    const int y2 = y1 + lineGap;

    zh::draw(canvas, line1, cv::Point(14, y0), statusFont,
             cv::Scalar(230, 230, 230), 400, false);
    zh::draw(canvas, line2, cv::Point(14, y1), statusFont,
             cv::Scalar(190, 190, 190), 400, false);
    zh::draw(canvas, line3, cv::Point(14, y2), statusFont, color3, 400, false);
}

// ---------------------------------------------------------------------------
// 路径与摄像头
// ---------------------------------------------------------------------------

std::string toUtf8(const std::wstring& w)
{
#ifdef _WIN32
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(),
                                      static_cast<int>(w.size()), nullptr, 0,
                                      nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                        s.data(), n, nullptr, nullptr);
    return s;
#else
    return std::string(w.begin(), w.end());
#endif
}

std::wstring widen(const std::string& s)
{
#ifdef _WIN32
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(),
                                      static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                        w.data(), n);
    return w;
#else
    return std::wstring(s.begin(), s.end());
#endif
}

std::string exeDir()
{
#ifdef _WIN32
    std::vector<wchar_t> buf(32768);
    const DWORD n =
        GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0)
        return ".";
    std::wstring w(buf.data(), n);
    const size_t pos = w.find_last_of(L"\\/");
    if (pos != std::wstring::npos)
        w.resize(pos);
    return toUtf8(w);
#else
    return ".";
#endif
}

std::string joinPath(const std::string& dir, const std::string& name)
{
    if (dir.empty())
        return name;
    const char last = dir.back();
    if (last == '/' || last == '\\')
        return dir + name;
    return dir + "/" + name;
}

std::string envValue(const char* name)
{
#ifdef _WIN32
    char buf[1024] = {};
    const DWORD n = GetEnvironmentVariableA(name, buf,
                                            static_cast<DWORD>(sizeof(buf)));
    if (n > 0 && n < sizeof(buf))
        return std::string(buf, n);
    return {};
#else
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
#endif
}

std::string defaultPasswordPath()
{
    std::string base;
#ifdef _WIN32
    const std::string local = envValue("LOCALAPPDATA");
    if (!local.empty())
        base = joinPath(local, "EyeGazePassword");
    else
        base = joinPath(exeDir(), "data");
#else
    const std::string dataHome = envValue("XDG_DATA_HOME");
    const std::string home = envValue("HOME");
    if (!dataHome.empty())
        base = joinPath(dataHome, "EyeGazePassword");
    else if (!home.empty())
        base = joinPath(joinPath(home, ".local/share"), "EyeGazePassword");
    else
        base = joinPath(exeDir(), "data");
#endif
    return joinPath(base, "password.dat");
}

std::int64_t wallNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::wstring gateStateName(PasswordGate::State state)
{
    switch (state) {
    case PasswordGate::State::Unavailable:
        return L"UNAVAILABLE";
    case PasswordGate::State::SetupFirst:
    case PasswordGate::State::SetupConfirm:
        return L"SETUP";
    case PasswordGate::State::ChangeFirst:
    case PasswordGate::State::ChangeConfirm:
        return L"CHANGING";
    case PasswordGate::State::Ready:
        return L"READY";
    case PasswordGate::State::Granted:
        return L"GRANTED";
    case PasswordGate::State::Denied:
        return L"DENIED";
    case PasswordGate::State::Locked:
        return L"LOCKED";
    }
    return L"UNKNOWN";
}

bool fileExists(const std::string& path)
{
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(path), ec) && !ec;
}

bool hasCascadeFiles(const std::string& dir)
{
    return fileExists(joinPath(dir, "haarcascade_frontalface_alt2.xml")) &&
           (fileExists(joinPath(dir, "haarcascade_eye_tree_eyeglasses.xml")) ||
            fileExists(joinPath(dir, "haarcascade_eye.xml")));
}

std::string findCascadeDir(const std::string& overrideDir)
{
    if (!overrideDir.empty()) {
        if (hasCascadeFiles(overrideDir))
            return overrideDir;
        std::cout << "[ERROR] --cascades directory does not contain the "
                     "expected Haar xml files: "
                  << overrideDir << "\n";
        return {};
    }

    std::vector<std::string> candidates;
    const std::string exe = exeDir();
    candidates.push_back(joinPath(exe, "data/haarcascades"));
    candidates.push_back(joinPath(exe, "haarcascades"));
    candidates.push_back("data/haarcascades");
    candidates.push_back("../data/haarcascades");
    candidates.push_back("../../data/haarcascades");
    const std::string opencvEnv = envValue("OPENCV_DIR");
    if (!opencvEnv.empty())
        candidates.push_back(joinPath(opencvEnv, "etc/haarcascades"));

    for (const auto& c : candidates) {
        if (hasCascadeFiles(c))
            return c;
    }

    std::cout << "[ERROR] Haar model directory not found. Tried:\n";
    for (const auto& c : candidates)
        std::cout << "  " << c << "\n";
    return {};
}

bool ensureParentDir(const std::string& path)
{
    std::error_code ec;
    const std::filesystem::path p(path);
    if (p.has_parent_path())
        std::filesystem::create_directories(p.parent_path(), ec);
    return !ec;
}

const char* backendName(int b)
{
    switch (b) {
    case cv::CAP_MSMF:
        return "MSMF";
    case cv::CAP_DSHOW:
        return "DSHOW";
    case cv::CAP_ANY:
        return "ANY";
    default:
        return "UNKNOWN";
    }
}

std::vector<int> candidateBackends(int requestedBackend)
{
    if (requestedBackend >= 0)
        return std::vector<int>{requestedBackend};
    std::vector<int> out;
#ifdef _WIN32
    out.push_back(cv::CAP_MSMF);
    out.push_back(cv::CAP_DSHOW);
#endif
    out.push_back(cv::CAP_ANY);
    return out;
}

bool openCamera(cv::VideoCapture& cap, int index, int backend, int& usedBackend)
{
    cap.release();
    usedBackend = -1;
    bool ok = false;

    // MSMF 默认会尝试 D3D11 硬件加速；在某些集成摄像头/显卡组合上，
    // 这会导致“Failed to activate media source”而完全打不开摄像头。
    // 这里显式要求软件处理，避免这个间歇性故障。
    const std::vector<int> params = {
        cv::CAP_PROP_HW_ACCELERATION, cv::VIDEO_ACCELERATION_NONE};

    if (backend == cv::CAP_MSMF || backend == cv::CAP_ANY) {
        ok = cap.open(index, backend, params);
        if (!ok) {
            // 某些驱动/后端不接受该参数，退回默认打开方式。
            cap.release();
            ok = cap.open(index, backend);
        }
    } else {
        ok = cap.open(index, backend);
    }

    if (ok && cap.isOpened())
        usedBackend = backend;
    return usedBackend >= 0;
}

CameraChoice autoPickCamera(int requestedBackend, int width, int height)
{
    CameraChoice fallback;
    const std::vector<int> backends = candidateBackends(requestedBackend);

    for (int idx = 0; idx < 4; ++idx) {
        for (int backend : backends) {
            cv::VideoCapture cap;
            int used = -1;
            if (!openCamera(cap, idx, backend, used)) {
                std::cout << "[CAM] index=" << idx
                          << " backend=" << backendName(backend)
                          << " open failed\n";
                continue;
            }

            cap.set(cv::CAP_PROP_FRAME_WIDTH, width);
            cap.set(cv::CAP_PROP_FRAME_HEIGHT, height);

            cv::Mat frame;
            double mean = 0.0;
            for (int k = 0; k < 10; ++k) {
                cv::Mat tmp;
                cap >> tmp;
                if (!tmp.empty()) {
                    frame = tmp;
                    const cv::Scalar m = cv::mean(tmp);
                    mean = (m[0] + m[1] + m[2]) / 3.0;
                }
            }

            std::cout << "[CAM] index=" << idx
                      << " backend=" << backendName(used) << " open=1";
            if (!frame.empty()) {
                std::cout << " " << frame.cols << "x" << frame.rows
                          << " mean=" << mean;
            }
            std::cout << (mean > 30.0 ? " <- use" : " (dark)") << "\n";

            cap.release();
            if (mean > 30.0)
                return CameraChoice{idx, used};
            if (fallback.index < 0)
                fallback = CameraChoice{idx, used};
            // 这个索引已经能打开，只是画面偏暗；不要再用别的后端
            // 反复打开同一台摄像头，避免 Frame Server 状态来回切换。
            break;
        }
    }
    return fallback;
}

bool openBestCamera(cv::VideoCapture& cap, int camIndex, bool camSpecified,
                    int requestedBackend, int width, int height,
                    int& usedIndex, int& usedBackend)
{
    usedIndex = -1;
    usedBackend = -1;

    // 摄像头刚被别的程序释放、或 Frame Server 还处在恢复中时，
    // 第一次激活可能失败；短暂重试一次通常能成功。
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (camSpecified) {
            const std::vector<int> backends =
                candidateBackends(requestedBackend);
            for (int backend : backends) {
                if (openCamera(cap, camIndex, backend, usedBackend)) {
                    usedIndex = camIndex;
                    cap.set(cv::CAP_PROP_FRAME_WIDTH, width);
                    cap.set(cv::CAP_PROP_FRAME_HEIGHT, height);
                    return true;
                }
                std::cout << "[CAM] index=" << camIndex
                          << " backend=" << backendName(backend)
                          << " open failed\n";
            }
        } else {
            const CameraChoice choice =
                autoPickCamera(requestedBackend, width, height);
            if (choice.index >= 0 &&
                openCamera(cap, choice.index, choice.backend, usedBackend)) {
                usedIndex = choice.index;
                cap.set(cv::CAP_PROP_FRAME_WIDTH, width);
                cap.set(cv::CAP_PROP_FRAME_HEIGHT, height);
                return true;
            }
        }

        if (attempt == 0) {
            std::cout << "[CAM] retrying camera open...\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
    }
    return false;
}

int runCameraTest(int camIndex, bool camSpecified, int requestedBackend,
                  int width, int height, const std::string& snapshotPath)
{
    cv::VideoCapture cap;
    int usedIndex = -1;
    int usedBackend = -1;
    if (!openBestCamera(cap, camIndex, camSpecified, requestedBackend, width,
                        height, usedIndex, usedBackend)) {
        std::cout << "[CAM] camera test FAILED: no usable camera\n";
        std::cout << "[CAM] hints: close apps using the camera; check "
                     "Settings > Privacy & security > Camera; try "
                     "--backend dshow or --backend msmf; run from Visual "
                     "Studio or Explorer (not a low-integrity automation "
                     "shell).\n";
        return 1;
    }

    std::cout << "[CAM] camera test open ok index=" << usedIndex
              << " backend=" << backendName(usedBackend) << "\n";

    cv::Mat last;
    int got = 0;
    for (int i = 0; i < 30; ++i) {
        cv::Mat f;
        cap >> f;
        if (f.empty())
            continue;
        last = f;
        ++got;
    }

    if (got == 0 || last.empty()) {
        cap.release();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::cout << "[CAM] camera test FAILED: opened but no frames\n";
        return 1;
    }

    const cv::Scalar m = cv::mean(last);
    const double avg = (m[0] + m[1] + m[2]) / 3.0;
    std::cout << "[CAM] frames=" << got << " size=" << last.cols << "x"
              << last.rows << " mean=" << avg << "\n";
    if (avg < 5.0) {
        std::cout << "[CAM] WARN: frame is very dark; check lens cover, "
                     "privacy shutter or lighting\n";
    }

    if (!snapshotPath.empty()) {
        ensureParentDir(snapshotPath);
        bool saved = false;
        try {
            saved = cv::imwrite(snapshotPath, last);
        } catch (const cv::Exception&) {
            saved = false;
        }
        if (saved)
            std::cout << "[CAM] snapshot saved: " << snapshotPath << "\n";
        else
            std::cout << "[CAM] WARN: cannot write snapshot: " << snapshotPath
                      << "\n";
    }

    // 给 MSMF / Frame Server 一点时间完成异步释放，避免下一次启动
    // 立刻打开摄像头时遇到“设备仍被占用”的假故障。
    cap.release();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "[CAM] camera test PASS\n";
    return 0;
}

// ---------------------------------------------------------------------------
// 语音与帮助
// ---------------------------------------------------------------------------

void speakCalibStep(VoiceGuide& voice, const GazeTracker& tracker)
{
    static const wchar_t* eyeZh[5] = {
        L"眼动标定，第一点。请保持头部不动，注视屏幕中央的圆点。",
        L"眼动标定，第二点。请只转动眼睛，注视左边的圆点。",
        L"眼动标定，第三点。请只转动眼睛，注视右边的圆点。",
        L"眼动标定，第四点。请只转动眼睛，注视上边的圆点。",
        L"眼动标定，第五点。请只转动眼睛，注视下边的圆点。",
    };
    static const wchar_t* eyeEn[5] = {
        L"Eye calibration, point one. Keep your head still and look at the center dot.",
        L"Eye calibration, point two. Look left with your eyes only.",
        L"Eye calibration, point three. Look right with your eyes only.",
        L"Eye calibration, point four. Look up with your eyes only.",
        L"Eye calibration, point five. Look down with your eyes only.",
    };
    static const wchar_t* headZh[5] = {
        L"头动标定，第一点。请把头转向屏幕中央的圆点。",
        L"头动标定，第二点。请把头转向左边的圆点。",
        L"头动标定，第三点。请把头转向右边的圆点。",
        L"头动标定，第四点。请把头转向屏幕上方。",
        L"头动标定，第五点。请把头转向屏幕下方。",
    };
    static const wchar_t* headEn[5] = {
        L"Head calibration, point one. Turn your head toward the center dot.",
        L"Head calibration, point two. Turn your head toward the left dot.",
        L"Head calibration, point three. Turn your head toward the right dot.",
        L"Head calibration, point four. Turn your head toward the top dot.",
        L"Head calibration, point five. Turn your head toward the bottom dot.",
    };

    const int step = tracker.calibStep();
    if (step < 0 || step >= 5)
        return;

    if (!tracker.calibHeadPhase())
        voice.say(eyeZh[step], eyeEn[step]);
    else
        voice.say(headZh[step], headEn[step]);
}

void printHelp(const char* exe)
{
    std::cout
        << "EyeGazePassword (26308022ckzAI)\n"
        << "用法: " << exe << " [选项]\n"
        << "  --camera <n>        摄像头索引，默认自动尝试 0~3\n"
        << "  --backend <name>    auto / msmf / dshow / any，默认 auto\n"
        << "  --video <path>      从视频或图片读取（优先于摄像头）\n"
        << "  --cascades <dir>    Haar xml 目录，默认 exe 同级 data/haarcascades\n"
        << "  --width <n>         摄像头宽度，默认 1280\n"
        << "  --height <n>        摄像头高度，默认 720\n"
        << "  --frames <n>        处理 n 帧后退出\n"
        << "  --loop              视频循环播放\n"
        << "  --calibrate         启动后立即开始标定\n"
        << "  --no-voice          关闭语音\n"
        << "  --no-display        不创建窗口（自动化测试；--no-gui 为兼容别名）\n"
        << "  --snapshot <path>   保存标注画面；未给 --frames 时默认 1 帧\n"
        << "  --password-file <p> 密码记录路径（默认当前用户数据目录）\n"
        << "  --camera-test       摄像头自检（不加载 Haar、不开窗口）\n"
        << "  --self-test         无摄像头自检\n"
        << "  --help              显示本帮助\n"
        << "\n眼控: 凝视约1秒进入待确认，闭眼约0.3秒再睁开确认；\n"
        << "      待确认后继续凝视2秒取消。空格确认当前目标。\n"
        << "      密码模式下键盘 0-9 可直接输入；眼控九宫格中央为待机区。\n"
        << "热键: K 标定  M 密码/演示  H 控制模式  C 重取零位  X 清除标定\n"
        << "      P 头部转角  V 语音  R 清空本次输入  B 退格  N 修改密码\n"
        << "      ESC/Q 退出。首次使用须输入两次新密码，没有默认密码。\n";
}

// ---------------------------------------------------------------------------
// 自检
// ---------------------------------------------------------------------------

int runSelfTest(GazeTracker& tracker)
{
    int failures = 0;
    auto check = [&failures](bool ok, const char* name) {
        std::cout << "[SELFTEST] " << (ok ? "PASS " : "FAIL ") << name << "\n";
        if (!ok)
            ++failures;
    };

    const cv::Mat black(480, 640, CV_8UC3, cv::Scalar(0, 0, 0));
    const TrackResult tr = tracker.process(black);
    check(!tr.faceFound, "black frame: no face");
    check(std::fabs(tr.gaze.x) < 1e-6f && std::fabs(tr.gaze.y) < 1e-6f,
          "black frame: gaze is zero");

    check(PasswordGate::cryptoKnownAnswerTests(),
          "SHA-256/HMAC/PBKDF2 known answers");
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec);
        const std::string path =
            (dir / ("eyegaze_pin_selftest_" +
                    std::to_string(wallNowMs()) + ".dat"))
                .string();
        fs::remove(fs::u8path(path), ec);
        std::int64_t gateTime = 1000000;
        PasswordGate gate;
        check(gate.open(path, gateTime, 1000) &&
                  gate.state() == PasswordGate::State::SetupFirst,
              "password: missing record enters first-run setup");
        auto enter = [&gate, &gateTime](PasswordGate& g,
                                       const char* digits) {
            for (const char* p = digits; *p; ++p)
                g.inputDigit(*p, gateTime);
        };
        enter(gate, "1");
        gate.backspace();
        check(gate.inputLength() == 0, "password: backspace");
        check(!gate.inputDigit('x', gateTime),
              "password: reject non-digit input");
        enter(gate, "1234");
        check(gate.state() == PasswordGate::State::SetupConfirm &&
                  gate.inputLength() == 0,
              "password: first setup entry asks for confirmation");
        enter(gate, "1235");
        check(gate.state() == PasswordGate::State::SetupFirst,
              "password: mismatched first-run entries restart setup");
        enter(gate, "2468");
        enter(gate, "2468");
        check(gate.state() == PasswordGate::State::Granted,
              "password: two matching entries set password");
        {
            std::ifstream in(fs::u8path(path));
            std::string text((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
            check(text.find("\n2468\n") == std::string::npos &&
                      text.find("password ") == std::string::npos &&
                      text.find("kdf pbkdf2-hmac-sha256") != std::string::npos &&
                      text.find("hash ") != std::string::npos,
                  "password: record has no plaintext or default pin");
        }

        gate.clearInput(gateTime);
        for (int i = 0; i < 4; ++i) {
            enter(gate, "1111");
            if (i < 3 && gate.state() == PasswordGate::State::Denied)
                gate.clearInput(gateTime);
        }
        check(gate.state() == PasswordGate::State::Denied &&
                  gate.attemptsLeft() == 1,
              "password: failures counted without clearing on retry");
        gate.clearInput(gateTime);
        enter(gate, "2468");
        check(gate.state() == PasswordGate::State::Granted &&
                  gate.attemptsLeft() == PasswordGate::kMaxAttempts,
              "password: success clears persisted failure count");

        gate.clearInput(gateTime);
        for (int i = 0; i < 5; ++i) {
            if (gate.state() == PasswordGate::State::Denied)
                gate.clearInput(gateTime);
            enter(gate, "0000");
        }
        check(gate.state() == PasswordGate::State::Locked &&
                  gate.attemptsLeft() == 0,
              "password: fifth failure triggers lockout");
        check(!gate.inputDigit('2', gateTime) &&
                  gate.lockRemainingMs(gateTime) > 0,
              "password: locked gate rejects even correct input");
        gate.clearInput(gateTime);
        gate.refresh(gateTime + 29999);
        check(gate.state() == PasswordGate::State::Locked,
              "password: lockout survives clear and remains before deadline");
        gate.refresh(gateTime + 30000);
        check(gate.state() == PasswordGate::State::Ready &&
                  gate.attemptsLeft() == 1,
              "password: lockout expires without clearing failure count");
        gateTime += 30000;
        enter(gate, "0000");
        check(gate.state() == PasswordGate::State::Locked &&
                  gate.lockRemainingMs(gateTime) == 60000,
              "password: repeated failures after cooldown extend lockout");

        PasswordGate restarted;
        check(restarted.open(path, gateTime + 10000, 1000) &&
                  restarted.state() == PasswordGate::State::Locked,
              "password: lockout persists across restart");
        check(!restarted.inputDigit('2', gateTime + 10000),
              "password: restarted lock still rejects input");
        restarted.refresh(gateTime + 60000);
        enter(restarted, "2468");
        check(restarted.state() == PasswordGate::State::Granted,
              "password: correct pin after cooldown succeeds");
        PasswordGate afterSuccess;
        check(afterSuccess.open(path, gateTime + 60000, 1000) &&
                  afterSuccess.state() == PasswordGate::State::Ready &&
                  afterSuccess.attemptsLeft() == PasswordGate::kMaxAttempts,
              "password: success reset survives restart");

        check(restarted.beginChange(gateTime + 60000),
              "password: authenticated change starts");
        enter(restarted, "9753");
        enter(restarted, "9754");
        check(restarted.state() == PasswordGate::State::ChangeFirst,
              "password: change confirmation mismatch does not replace");
        PasswordGate oldStillWorks;
        oldStillWorks.open(path, gateTime + 60000, 1000);
        enter(oldStillWorks, "2468");
        check(oldStillWorks.state() == PasswordGate::State::Granted,
              "password: old pin remains valid after aborted change");
        oldStillWorks.beginChange(gateTime + 60000);
        enter(oldStillWorks, "9753");
        enter(oldStillWorks, "9753");
        check(oldStillWorks.state() == PasswordGate::State::Granted,
              "password: matching new entries replace password");
        PasswordGate changed;
        changed.open(path, gateTime + 60000, 1000);
        enter(changed, "2468");
        check(changed.state() == PasswordGate::State::Denied,
              "password: old pin rejected after change");
        changed.clearInput(gateTime + 60000);
        enter(changed, "9753");
        check(changed.state() == PasswordGate::State::Granted,
              "password: new pin works after restart");

        const std::string badPath = path + ".bad";
        {
            std::ofstream bad(fs::u8path(badPath), std::ios::binary);
            bad << "this is not a valid password record\n";
        }
        PasswordGate bad;
        check(!bad.open(badPath, gateTime, 1000) &&
                  bad.state() == PasswordGate::State::Unavailable &&
                  !bad.inputDigit('1', gateTime),
              "password: corrupt record fails closed");
        fs::remove(fs::u8path(path), ec);
        fs::remove(fs::u8path(badPath), ec);
    }

    int r = -1;
    int c = -1;
    check(!gazeToCell(cv::Point2f(0.f, 0.f), r, c),
          "idle center maps to no cell");
    check(gazeToCell(cv::Point2f(-0.9f, -0.9f), r, c) && r == 0 && c == 0,
          "top-left cell");
    check(gazeToCell(cv::Point2f(0.9f, 0.9f), r, c) && r == 2 && c == 2,
          "bottom-right cell");
    check(gazeToCell(cv::Point2f(0.5f, 0.f), r, c) && r == 1 && c == 2,
          "right-middle cell");
    check(gazeToCell(cv::Point2f(0.f, -0.5f), r, c) && r == 0 && c == 1,
          "top-middle cell");

    GazeSmoother smoother;
    cv::Point2f smoothOut;
    for (int i = 0; i < 30; ++i) {
        smoothOut = smoother.filter(
            cv::Point2f((i % 2 == 0) ? 0.02f : -0.02f, 0.f),
            1.0 / 30.0);
    }
    check(std::fabs(smoothOut.x) < 0.015f,
          "gaze filter damps alternating jitter");
    smoother.reset();
    const cv::Point2f jumpOut = smoother.filter(cv::Point2f(0.9f, -0.7f), 1.0 / 30.0);
    check(jumpOut.x == 0.9f && jumpOut.y == -0.7f,
          "gaze filter reset accepts a fresh sample");

    auto makeEyes = [](bool open, bool face) {
        TrackResult result;
        result.faceFound = face;
        if (open) {
            for (int i = 0; i < 2; ++i) {
                EyeInfo e;
                e.box = cv::Rect(100 + i * 50, 80, 30, 20);
                e.hasPupil = true;
                result.eyes.push_back(e);
            }
        }
        return result;
    };
    BlinkDetector blinkDetector;
    double blinkTime = 0.0;
    auto blinkSample = [&](bool open, bool face) {
        blinkTime += 1.0 / 30.0;
        return blinkDetector.update(makeEyes(open, face), blinkTime);
    };
    for (int i = 0; i < 12; ++i)
        blinkSample(true, true);
    for (int i = 0; i < 15; ++i)
        blinkSample(false, true);
    const BlinkFrame deliberateBlink = blinkSample(true, true);
    check(deliberateBlink.phase == EyePhase::Open && deliberateBlink.completed,
          "blink detector accepts a sustained close and reopen");

    blinkDetector.reset();
    blinkTime = 0.0;
    for (int i = 0; i < 12; ++i)
        blinkSample(true, true);
    for (int i = 0; i < 3; ++i)
        blinkSample(false, true);
    check(!blinkSample(true, true).completed,
          "blink detector ignores a short flicker");

    blinkDetector.reset();
    blinkTime = 0.0;
    for (int i = 0; i < 12; ++i)
        blinkSample(true, true);
    for (int i = 0; i < 7; ++i)
        blinkSample(false, true);
    blinkSample(true, false);
    check(!blinkSample(true, true).completed,
          "blink detector never treats face loss as a blink");

    GazeInteraction interaction;
    double interactionTime = 0.0;
    const cv::Point2f corner(-0.8f, -0.8f);
    auto interactionStep = [&](GazeInteraction& gi, double& tm,
                               const cv::Point2f& gaze, EyePhase eyes,
                               bool face = true, bool blink = false) {
        tm += 1.0 / 30.0;
        return gi.update(tm, gaze, eyes, face, blink);
    };
    for (int i = 0; i < 300 && !interaction.armed(); ++i)
        interactionStep(interaction, interactionTime, corner, EyePhase::Open);
    check(interaction.armed() && interaction.progress() == 1.f &&
              interaction.activeRow() == 0 && interaction.activeCol() == 0,
          "interaction: gaze dwell arms instead of selecting immediately");
    for (int i = 0; i < 10; ++i)
        interactionStep(interaction, interactionTime, corner, EyePhase::Closed);
    const GazeInteraction::Event confirmed =
        interactionStep(interaction, interactionTime, corner, EyePhase::Open,
                        true, true);
    check(confirmed.confirmedDigit == 1 && interaction.mustLeave(),
          "interaction: deliberate blink confirms one digit");
    bool repeated = false;
    for (int i = 0; i < 20; ++i) {
        const GazeInteraction::Event again =
            interactionStep(interaction, interactionTime, corner, EyePhase::Open,
                            true, true);
        repeated = repeated || again.confirmedDigit != 0;
    }
    check(!repeated, "interaction: no repeat while gaze stays in cell");
    interactionStep(interaction, interactionTime, cv::Point2f(0.f, 0.f),
                    EyePhase::Open);
    check(!interaction.mustLeave() && interaction.activeRow() < 0,
          "interaction: moving away rearms selection");

    GazeInteraction earlyBlink;
    double earlyTime = 0.0;
    for (int i = 0; i < 18; ++i)
        interactionStep(earlyBlink, earlyTime, corner, EyePhase::Open);
    check(earlyBlink.activeRow() == 0 && !earlyBlink.armed(),
          "interaction: target is still accumulating dwell");
    const GazeInteraction::Event ignoredBlink =
        interactionStep(earlyBlink, earlyTime, corner, EyePhase::Open, true,
                        true);
    bool earlyConfirmed = ignoredBlink.confirmedDigit != 0;
    for (int i = 0; i < 300; ++i) {
        const GazeInteraction::Event e =
            interactionStep(earlyBlink, earlyTime, corner, EyePhase::Open);
        earlyConfirmed = earlyConfirmed || e.confirmedDigit != 0;
        if (earlyBlink.armed())
            break;
    }
    check(!earlyConfirmed,
          "interaction: blink before armed state never confirms");

    GazeInteraction jitterInteraction;
    double jitterTime = 0.0;
    for (int i = 0; i < 60; ++i) {
        interactionStep(jitterInteraction, jitterTime,
                        (i % 2 == 0) ? cv::Point2f(-0.8f, -0.8f)
                                     : cv::Point2f(0.8f, -0.8f),
                        EyePhase::Open);
    }
    check(jitterInteraction.activeRow() < 0,
          "interaction: alternating neighbour gaze never commits");

    GazeInteraction hysteresisInteraction;
    double hysteresisTime = 0.0;
    for (int i = 0; i < 60 &&
                    hysteresisInteraction.activeRow() < 0; ++i)
        interactionStep(hysteresisInteraction, hysteresisTime, corner,
                        EyePhase::Open);
    for (int i = 0; i < 4; ++i)
        interactionStep(hysteresisInteraction, hysteresisTime,
                        cv::Point2f(-0.34f, -0.34f), EyePhase::Open);
    check(hysteresisInteraction.activeRow() == 0,
          "interaction: hysteresis keeps a slightly jittered target");

    GazeInteraction unknownInteraction;
    double unknownTime = 0.0;
    for (int i = 0; i < 300 && !unknownInteraction.armed(); ++i)
        interactionStep(unknownInteraction, unknownTime, corner,
                        EyePhase::Open);
    bool unknownCancelled = false;
    for (int i = 0; i < 30 && !unknownCancelled; ++i) {
        const GazeInteraction::Event e =
            interactionStep(unknownInteraction, unknownTime, corner,
                            EyePhase::Unknown);
        unknownCancelled = e.cancelled;
    }
    check(unknownCancelled && unknownInteraction.activeRow() < 0,
          "interaction: prolonged unknown eye evidence cancels");

    GazeInteraction cancelInteraction;
    double cancelTime = 0.0;
    for (int i = 0; i < 300 && !cancelInteraction.armed(); ++i)
        interactionStep(cancelInteraction, cancelTime, corner, EyePhase::Open);
    bool cancelled = false;
    int cancelledDigit = 0;
    for (int i = 0; i < 120 && !cancelled; ++i) {
        const GazeInteraction::Event e =
            interactionStep(cancelInteraction, cancelTime, corner,
                            EyePhase::Open);
        cancelled = e.cancelled;
        cancelledDigit += e.confirmedDigit;
    }
    check(cancelled && cancelledDigit == 0 && cancelInteraction.mustLeave(),
          "interaction: continued gaze cancels without a digit");

    GazeInteraction lossInteraction;
    double lossTime = 0.0;
    for (int i = 0; i < 300 && !lossInteraction.armed(); ++i)
        interactionStep(lossInteraction, lossTime, corner, EyePhase::Open);
    const GazeInteraction::Event lost =
        interactionStep(lossInteraction, lossTime, corner, EyePhase::Open,
                        false, true);
    check(lost.confirmedDigit == 0 && lossInteraction.activeRow() < 0,
          "interaction: face loss never confirms");

    check(nextCtrl(ControlMode::Fused) == ControlMode::EyeOnly,
          "control cycle fused->eye");
    check(nextCtrl(ControlMode::EyeOnly) == ControlMode::HeadOnly,
          "control cycle eye->head");
    check(nextCtrl(ControlMode::HeadOnly) == ControlMode::Fused,
          "control cycle head->fused");
    check(std::wstring(ctrlNameZh(ControlMode::Fused)) == L"融合",
          "control label fused");
    check(std::wstring(ctrlNameZh(ControlMode::EyeOnly)) == L"纯眼",
          "control label eye");
    check(std::wstring(ctrlNameZh(ControlMode::HeadOnly)) == L"纯头",
          "control label head");

    cv::Mat textTest(40, 160, CV_8UC3, cv::Scalar(0, 0, 0));
    zh::draw(textTest, L"中文测试", cv::Point(2, 2), 24,
             cv::Scalar(255, 255, 255), 400, false);
    cv::Mat textGray;
    cv::cvtColor(textTest, textGray, cv::COLOR_BGR2GRAY);
    check(cv::countNonZero(textGray) > 0, "Chinese text rendering");

    if (failures == 0)
        std::cout << "[SELFTEST] ALL PASS\n";
    else
        std::cout << "[SELFTEST] FAILURES=" << failures << "\n";
    return failures == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// Win32 菜单
// ---------------------------------------------------------------------------

#ifdef _WIN32
bool g_menuQuit = false;
int g_menuCmd = 0;
WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT = 1001,
    IDM_CLEAR_PIN = 1002,
    IDM_MODE = 1003,
    IDM_CTRL = 1004,
    IDM_CALIB = 1005,
    IDM_CLEAR_CALIB = 1006,
    IDM_VOICE = 1007,
    IDM_RECENTER = 1008,
    IDM_POSE = 1009,
    IDM_HELP = 1010,
    IDM_ABOUT = 1011,
    IDM_CHANGE_PIN = 1012,
};

LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == IDM_EXIT) {
            g_menuQuit = true;
            return 0;
        }
        if (id == IDM_HELP) {
            MessageBoxW(
                hWnd,
                L"K  开始标定\nM  密码/演示模式\nH  控制模式\nC  重取零位\n"
                L"X  清除标定\nP  头部转角\nV  语音\nR  清空本次输入\n"
                L"B  退格\nN  修改密码（验证通过后）\n空格 确认当前眼控目标\n"
                L"ESC/Q  退出\n\n凝视约1秒后眨眼确认；继续凝视2秒取消。\n"
                L"首次使用请输入两遍新密码，没有默认密码。",
                L"按键说明", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if (id == IDM_ABOUT) {
            MessageBoxW(hWnd,
                        L"眼控密码\n摄像头 + Haar + 九宫格凝视密码\n"
                        L"26308022ckzAI",
                        L"关于", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        g_menuCmd = id;
        return 0;
    }
    if (g_origWndProc)
        return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool installMenu(HWND hWnd)
{
    if (!hWnd)
        return false;

    HMENU hBar = CreateMenu();
    HMENU hFile = CreatePopupMenu();
    HMENU hControl = CreatePopupMenu();
    HMENU hVoice = CreatePopupMenu();
    HMENU hHelp = CreatePopupMenu();
    if (!hBar || !hFile || !hControl || !hVoice || !hHelp) {
        if (hFile)
            DestroyMenu(hFile);
        if (hControl)
            DestroyMenu(hControl);
        if (hVoice)
            DestroyMenu(hVoice);
        if (hHelp)
            DestroyMenu(hHelp);
        if (hBar)
            DestroyMenu(hBar);
        return false;
    }

    AppendMenuW(hFile, MF_STRING, IDM_EXIT, L"退出(&X)\tAlt+F4");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hFile), L"文件(&F)");

    AppendMenuW(hControl, MF_STRING, IDM_CALIB, L"开始标定(&K)");
    AppendMenuW(hControl, MF_STRING, IDM_CLEAR_CALIB, L"清除标定(&X)");
    AppendMenuW(hControl, MF_STRING, IDM_RECENTER, L"重取零位(&C)");
    AppendMenuW(hControl, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hControl, MF_STRING, IDM_MODE, L"密码/演示模式(&M)");
    AppendMenuW(hControl, MF_STRING, IDM_CTRL, L"切换控制模式(&H)");
    AppendMenuW(hControl, MF_STRING, IDM_POSE, L"头部转角项(&P)");
    AppendMenuW(hControl, MF_STRING, IDM_CLEAR_PIN, L"清空本次输入(&R)");
    AppendMenuW(hControl, MF_STRING, IDM_CHANGE_PIN, L"修改密码(&N)");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hControl),
                L"控制(&C)");

    AppendMenuW(hVoice, MF_STRING, IDM_VOICE, L"开关语音(&V)");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hVoice),
                L"语音(&V)");

    AppendMenuW(hHelp, MF_STRING, IDM_HELP, L"按键说明(&K)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT, L"关于(&A)");
    AppendMenuW(hBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hHelp),
                L"帮助(&H)");

    if (!SetMenu(hWnd, hBar)) {
        DestroyMenu(hBar);
        return false;
    }

    g_origWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hWnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(MenuWndProc)));
    DrawMenuBar(hWnd);
    return true;
}
#endif

}  // namespace

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    std::cout << "============================================================\n"
              << " EyeGazePassword - 眼控九宫格密码 (26308022ckzAI)\n"
              << " OpenCV " << CV_VERSION
              << "  |  salted PBKDF2 + lockout\n"
              << "============================================================\n";

    int camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    std::string cascadeOverride;
    std::string snapshotPath;
    std::string passwordPathOverride;
    int maxFrames = 0;
    int reqWidth = 1280;
    int reqHeight = 720;
    int requestedBackend = -1;
    bool autoCalib = false;
    bool loopVideo = false;
    bool noVoice = false;
    bool noDisplay = false;
    bool cameraTest = false;
    bool selfTest = false;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto needValue = [&](const char* opt) -> const char* {
            if (i + 1 >= argc) {
                std::cout << "[WARN] missing value for " << opt << "\n";
                return nullptr;
            }
            return argv[++i];
        };

        if (a == "--help" || a == "-h") {
            printHelp(argv[0]);
            return 0;
        } else if (a == "--camera") {
            if (const char* v = needValue("--camera")) {
                camIndex = std::atoi(v);
                camSpecified = true;
            }
        } else if (a == "--video") {
            if (const char* v = needValue("--video"))
                videoPath = v;
        } else if (a == "--cascades") {
            if (const char* v = needValue("--cascades"))
                cascadeOverride = v;
        } else if (a == "--width") {
            if (const char* v = needValue("--width")) {
                const int n = std::atoi(v);
                if (n >= 160)
                    reqWidth = n;
            }
        } else if (a == "--height") {
            if (const char* v = needValue("--height")) {
                const int n = std::atoi(v);
                if (n >= 120)
                    reqHeight = n;
            }
        } else if (a == "--frames") {
            if (const char* v = needValue("--frames"))
                maxFrames = std::atoi(v);
        } else if (a == "--backend") {
            if (const char* v = needValue("--backend")) {
                const std::string s = v;
                if (s == "auto") {
                    requestedBackend = -1;
                } else if (s == "msmf") {
                    requestedBackend = cv::CAP_MSMF;
                } else if (s == "dshow") {
                    requestedBackend = cv::CAP_DSHOW;
                } else if (s == "any") {
                    requestedBackend = cv::CAP_ANY;
                } else {
                    std::cout << "[WARN] unknown backend: " << s
                              << " (use auto/msmf/dshow/any)\n";
                }
            }
        } else if (a == "--snapshot") {
            if (const char* v = needValue("--snapshot"))
                snapshotPath = v;
        } else if (a == "--password-file") {
            if (const char* v = needValue("--password-file"))
                passwordPathOverride = v;
        } else if (a == "--calibrate") {
            autoCalib = true;
        } else if (a == "--loop") {
            loopVideo = true;
        } else if (a == "--no-voice") {
            noVoice = true;
        } else if (a == "--no-display" || a == "--no-gui") {
            noDisplay = true;
        } else if (a == "--camera-test") {
            cameraTest = true;
        } else if (a == "--self-test") {
            selfTest = true;
        } else {
            std::cout << "[WARN] unknown option: " << a << "\n";
        }
    }

    if (!snapshotPath.empty() && maxFrames <= 0)
        maxFrames = 1;
    if (!videoPath.empty() && camSpecified)
        std::cout << "[WARN] both --video and --camera given; using --video\n";

    if (cameraTest) {
        const int rc = runCameraTest(camIndex, camSpecified, requestedBackend,
                                     reqWidth, reqHeight, snapshotPath);
        return rc;
    }

    const std::string cascadeDir = findCascadeDir(cascadeOverride);
    if (cascadeDir.empty()) {
        std::cout << "[ERROR] cannot find Haar cascades. Copy the xml files "
                     "to <exe>/data/haarcascades or pass --cascades <dir>.\n";
        return 1;
    }
    std::cout << "[INFO] cascades: " << cascadeDir << "\n";

    GazeTracker tracker;
    if (!tracker.load(cascadeDir)) {
        std::cout << "[ERROR] failed to load Haar cascades from: "
                  << cascadeDir << "\n";
        return 1;
    }
    std::cout << "[INFO] Haar cascades loaded\n";

    if (selfTest)
        return runSelfTest(tracker);

    std::cout << "[CTRL] " << toUtf8(ctrlNameZh(tracker.controlMode()))
              << "\n";

    // 标定文件默认放在 exe 同级 data/calibration.yml。
    const std::string exeDataDir = joinPath(exeDir(), "data");
    std::string calibPath = joinPath(exeDataDir, "calibration.yml");
    bool calibLoaded = false;

    const std::string calibCandidates[] = {
        calibPath,
        "data/calibration.yml",
        "../data/calibration.yml",
        "../../data/calibration.yml",
    };
    for (const auto& p : calibCandidates) {
        if (!fileExists(p))
            continue;
        if (tracker.loadCalibration(p)) {
            calibPath = p;
            calibLoaded = true;
            break;
        }
    }

    if (calibLoaded) {
        std::cout << "[CALIB] loaded " << calibPath
                  << "  eye=" << (tracker.eyeCalibrated() ? 1 : 0)
                  << " head=" << (tracker.headCalibrated() ? 1 : 0) << "\n";
    } else {
        std::cout << "[CALIB] no calibration file; running auto-range mode\n";
    }

    {
        std::error_code ec;
        const std::filesystem::path cp(calibPath);
        if (cp.has_parent_path())
            std::filesystem::create_directories(cp.parent_path(), ec);
        if (ec)
            std::cout << "[WARN] cannot create calibration directory: "
                      << cp.parent_path().string() << "\n";
    }

    // 打开视频或摄像头。
    cv::VideoCapture cap;
    if (!videoPath.empty()) {
        cap.open(videoPath);
        if (!cap.isOpened()) {
            std::cout << "[ERROR] cannot open video/image: " << videoPath
                      << "\n";
            return 1;
        }
        std::cout << "[INFO] video: " << videoPath << "\n";
    } else {
        int usedIndex = -1;
        int usedBackend = -1;
        if (!openBestCamera(cap, camIndex, camSpecified, requestedBackend,
                            reqWidth, reqHeight, usedIndex, usedBackend)) {
            std::cout << "[ERROR] cannot open camera.\n"
                      << "[ERROR] hints:\n"
                      << "  - run: 26308022ckzAI.exe --camera-test\n"
                      << "  - try: --camera 1  or  --backend dshow / --backend "
                         "msmf\n"
                      << "  - close WeChat/DingTalk/Teams/Doubao/OBS if they "
                         "hold the camera\n"
                      << "  - check Settings > Privacy & security > Camera\n"
                      << "  - run from Visual Studio or Explorer, not from a "
                         "low-integrity automation shell\n";
            return 1;
        }
        std::cout << "[INFO] camera index=" << usedIndex
                  << " backend=" << backendName(usedBackend) << "\n";
    }

    const std::string winMain = "EyeGazePassword";
    if (!noDisplay) {
        try {
            cv::namedWindow(winMain, cv::WINDOW_AUTOSIZE);
        } catch (const cv::Exception& e) {
            std::cout << "[ERROR] cannot create OpenCV window: " << e.what()
                      << "\n"
                      << "[INFO] use --no-display for headless mode\n";
            return 1;
        }
    }

    VoiceGuide voice;
    bool voiceInited = false;
    bool voiceOn = !noVoice;
    voice.setEnabled(voiceOn);

    GridUI grid;
    PasswordGate gate;
    const std::string passwordPath =
        passwordPathOverride.empty() ? defaultPasswordPath()
                                     : passwordPathOverride;
    bool passwordRecordOpened = false;
    try {
        passwordRecordOpened = gate.open(passwordPath, wallNowMs());
    } catch (const std::exception&) {
        std::cout << "[GATE] ERROR password record access failed; refusing access\n";
        return 1;
    }
    if (!passwordRecordOpened)
        std::cout << "[GATE] ERROR record unavailable: "
                  << gate.storageError() << "\n";
    std::cout << "[GATE] record=" << passwordPath
              << " state=" << toUtf8(gateStateName(gate.state())) << "\n";
    PasswordGate::State announcedGateState = gate.state();
    bool passwordMode = false;
    int calibCooldown = 0;
    int calibToast = 0;
    int lastCalibStepKey = -1;
    GazeSmoother smoother;
    BlinkDetector blinkDetector;
    GazeInteraction interaction;
    bool haveFrameTime = false;
    double previousFrameTime = 0.0;
    double interactionClock = 0.0;
    const auto realClockStart = std::chrono::steady_clock::now();
    double fps = 0.0;
    int64_t prevTick = cv::getTickCount();
    bool menuInstalled = false;
    int menuAttempts = 0;
#ifdef _WIN32
    HWND mainWnd = nullptr;
    bool titleSet = false;
#endif

    if (autoCalib)
        tracker.startCalibration();

    auto announceGateState = [&]() {
        switch (gate.state()) {
        case PasswordGate::State::Unavailable:
            voice.say(L"密码记录不可用，当前无法验证。",
                      L"Password record unavailable. Access is disabled.");
            break;
        case PasswordGate::State::SetupFirst:
            voice.say(L"首次使用。请输入第一遍新的四位密码。",
                      L"First use. Enter a new four digit password, first time.");
            break;
        case PasswordGate::State::SetupConfirm:
            voice.say(L"请再次输入新密码。", L"Enter the new password again.");
            break;
        case PasswordGate::State::ChangeFirst:
            voice.say(L"修改密码。请输入第一遍新的四位密码。",
                      L"Change password. Enter the new password, first time.");
            break;
        case PasswordGate::State::ChangeConfirm:
            voice.say(L"请再次输入新密码。", L"Enter the new password again.");
            break;
        case PasswordGate::State::Granted:
            voice.say(L"验证通过。按 N 可以修改密码。",
                      L"Access granted. Press N to change the password.");
            break;
        case PasswordGate::State::Denied:
            voice.say(L"密码错误。按 R 可以重试。",
                      L"Wrong password. Press R to try again.");
            break;
        case PasswordGate::State::Locked:
            voice.say(L"错误次数过多，已锁定。请等倒计时结束后重试。",
                      L"Too many failures. Locked until the countdown ends.");
            break;
        case PasswordGate::State::Ready:
            break;
        }
    };

    auto resetGazeSelection = [&]() {
        interaction.reset();
        smoother.reset();
        haveFrameTime = false;
    };

    auto toggleVoice = [&]() {
        voiceOn = voice.toggle();
        std::cout << "[VOICE] " << (voiceOn ? "ON" : "OFF") << "\n";
        if (voiceOn)
            voice.say(L"语音指导已开启。", L"Voice guide on.");
    };

    auto startCal = [&]() {
        if (tracker.isCalibrating())
            return;
        tracker.startCalibration();
        gate.clearInput(wallNowMs());
        resetGazeSelection();
        calibToast = 0;
        lastCalibStepKey = -1;
        std::cout << "[CALIB] start 5 eye + 5 head points\n";
        voice.say(L"开始标定。请坐好，注视屏幕上的圆点。",
                  L"Calibration started. Look at the dot.");
    };

    auto clearCal = [&]() {
        if (tracker.isCalibrating())
            return;
        tracker.clearCalibration();
        std::error_code ec;
        std::filesystem::remove(calibPath, ec);
        resetGazeSelection();
        calibToast = 0;
        std::cout << "[CALIB] cleared\n";
        voice.say(L"标定已清除。", L"Calibration cleared.");
    };

    auto recenter = [&]() {
        tracker.recenterCalibration();
        resetGazeSelection();
        std::cout << "[CALIB] recentered\n";
        voice.say(L"已重新取零位。", L"Recentered.");
    };

    auto clearPinInput = [&]() {
        gate.clearInput(wallNowMs());
        resetGazeSelection();
        std::cout << "[PIN] current input cleared; attempts are unchanged\n";
    };

    auto switchPasswordMode = [&]() {
        passwordMode = !passwordMode;
        gate.clearInput(wallNowMs());
        resetGazeSelection();
        std::cout << "[MODE] "
                  << (passwordMode ? "PASSWORD" : "GAZE DEMO") << "\n";
        if (passwordMode)
            voice.say(L"密码输入模式。请按提示输入密码。",
                      L"Password mode.");
        else
            voice.say(L"视线演示模式。", L"Gaze demo mode.");
    };

    auto beginPinChange = [&]() {
        if (!passwordMode)
            return;
        if (gate.beginChange(wallNowMs())) {
            resetGazeSelection();
            std::cout << "[PIN] changing password; old record remains until saved\n";
        }
    };

    cv::Mat frame;
    int frameNo = 0;
    int faceFrames = 0;
    int eyeFrames = 0;
    int pupilFrames = 0;

    while (true) {
        if (maxFrames > 0 && frameNo >= maxFrames)
            break;

        cap >> frame;
        if (frame.empty()) {
            if (loopVideo && !videoPath.empty()) {
                cap.open(videoPath);
                if (!cap.isOpened())
                    break;
                interactionClock = 0.0;
                resetGazeSelection();
                blinkDetector.reset();
                continue;
            }
            break;
        }

        ++frameNo;
        if (frameNo == 1) {
            std::cout << "[INFO] frame " << frame.cols << "x" << frame.rows
                      << "\n";
        }
        cv::flip(frame, frame, 1);

        // Interaction uses media time for video and monotonic time for a camera.
        // Neither depends on how fast this computer happens to process frames.
        double frameTime = 0.0;
        if (!videoPath.empty()) {
            const double posMs = cap.get(cv::CAP_PROP_POS_MSEC);
            const double sourceSec =
                (std::isfinite(posMs) && posMs >= 0.0) ? posMs / 1000.0 : -1.0;
            if (sourceSec > interactionClock + 1e-6)
                frameTime = sourceSec;
            else
                frameTime = interactionClock + 1.0 / 30.0;
            interactionClock = frameTime;
        } else {
            frameTime = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - realClockStart)
                            .count();
        }
        const double frameDt =
            haveFrameTime ? std::max(0.0, frameTime - previousFrameTime) : 0.0;
        previousFrameTime = frameTime;
        haveFrameTime = true;

        const std::int64_t gateNowMs = wallNowMs();
        const PasswordGate::State gateBeforeRefresh = gate.state();
        gate.refresh(gateNowMs);
        if (gate.state() != announcedGateState) {
            announcedGateState = gate.state();
            std::cout << "[GATE] state=" << toUtf8(gateStateName(gate.state()))
                      << " entered=" << gate.inputLength() << "/"
                      << PasswordGate::kLen << "\n";
            announceGateState();
            if (gateBeforeRefresh == PasswordGate::State::Locked &&
                gate.state() == PasswordGate::State::Ready) {
                voice.say(L"锁定已解除，可以重试。",
                          L"Lockout ended. You can try again.");
            }
        }

        const TrackResult tr = tracker.process(frame);
        const BlinkFrame blink = blinkDetector.update(tr, frameTime);
        if (!tracker.isCalibrating() && tr.faceFound)
            smoother.filter(tr.gaze, frameDt);
        else
            smoother.reset();

        int pupils = 0;
        for (const auto& e : tr.eyes) {
            if (e.hasPupil)
                ++pupils;
        }
        if (tr.faceFound)
            ++faceFrames;
        if (!tr.eyes.empty())
            ++eyeFrames;
        if (pupils > 0)
            ++pupilFrames;

        if (!voiceInited && !noDisplay) {
            voiceInited = true;
            if (!voice.init())
                std::cout << "[WARN] voice guide unavailable; continuing\n";
            voice.setEnabled(voiceOn);
        }

        if (tracker.consumeCalibFinished()) {
            std::cout << "[CALIB] finished"
                      << "  eye=" << (tracker.calibEyeOk() ? "OK" : "FAILED")
                      << "  head=" << (tracker.calibHeadOk() ? "OK" : "FAILED")
                      << "\n";
            if (tracker.saveCalibration(calibPath))
                std::cout << "[CALIB] saved " << calibPath << "\n";
            else
                std::cout << "[CALIB] WARN cannot save " << calibPath << "\n";

            calibCooldown = 40;
            calibToast = 75;

            if (tracker.calibEyeOk() && tracker.calibHeadOk()) {
                voice.say(L"标定完成，眼动和头动都标定成功。",
                          L"Calibration finished. Eye and head calibrated.");
            } else if (tracker.calibEyeOk() || tracker.calibHeadOk()) {
                voice.say(L"标定部分完成。",
                          L"Calibration partially finished.");
            } else {
                voice.say(L"标定失败，请重新标定。",
                          L"Calibration failed. Please try again.");
            }
        }

        if (tracker.isCalibrating()) {
            const int key =
                (tracker.calibHeadPhase() ? 100 : 0) + tracker.calibStep();
            if (key != lastCalibStepKey) {
                lastCalibStepKey = key;
                std::cout << "[CALIB] "
                          << (tracker.calibHeadPhase() ? "HEAD " : "EYE ")
                          << (tracker.calibStep() + 1) << "/"
                          << tracker.calibTotal() << "\n";
                speakCalibStep(voice, tracker);
            }
        } else {
            lastCalibStepKey = -1;
        }

        drawOverlay(frame, tr);

        cv::Mat canvas = frame.clone();
        const int barH = std::min(kBarHeight, canvas.rows);
        const int availH = std::max(1, canvas.rows - barH);
        int gs = std::min(canvas.cols, availH) * 85 / 100;
        gs = std::max(gs, 60);
        gs = std::min(gs, canvas.cols);
        gs = std::min(gs, availH);
        if (gs < 30) {
            gs = std::max(1, std::min(canvas.cols, availH));
            if (gs < 1)
                gs = 1;
        }
        layoutGrid(grid,
                   cv::Rect((canvas.cols - gs) / 2, (availH - gs) / 2, gs, gs));

        if (calibCooldown > 0)
            --calibCooldown;

        const bool interactionAllowed =
            !tracker.isCalibrating() && calibCooldown <= 0 &&
            (!passwordMode || gate.acceptingInput());
        GazeInteraction::Event gazeEvent;
        if (interactionAllowed) {
            gazeEvent = interaction.update(frameTime, smoother.filtered(),
                                           blink.phase, tr.faceFound,
                                           blink.completed);
        } else {
            interaction.reset();
        }

        if (gazeEvent.confirmedDigit > 0) {
            if (passwordMode) {
                const bool accepted = gate.inputDigit(
                    static_cast<char>('0' + gazeEvent.confirmedDigit),
                    wallNowMs());
                std::cout << "[PIN] blink-confirmed digit "
                          << (accepted ? "accepted" : "rejected")
                          << "  entered=" << gate.inputLength() << "/"
                          << PasswordGate::kLen
                          << "  state=" << toUtf8(gateStateName(gate.state()))
                          << "\n";
            } else {
                std::cout << "[GAZE] looking at " << gazeEvent.confirmedDigit
                          << "\n";
            }
        } else if (gazeEvent.cancelled) {
            std::cout << "[GAZE] selection cancelled; look away to retry\n";
        }

        drawGrid(canvas, grid, interaction.activeRow(), interaction.activeCol(),
                 interaction.armed(), interaction.progress());
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);

        drawStatusBar(canvas, tr, tracker, gate, passwordMode, calibToast,
                      pupils, fps, interaction, blink.phase, gateNowMs);
        if (calibToast > 0)
            --calibToast;

        if (!snapshotPath.empty() &&
            frameNo >= (maxFrames > 0 ? maxFrames : 1)) {
            ensureParentDir(snapshotPath);
            bool saved = false;
            try {
                saved = cv::imwrite(snapshotPath, canvas);
            } catch (const cv::Exception&) {
                saved = false;
            }
            if (saved)
                std::cout << "[INFO] snapshot saved: " << snapshotPath << "\n";
            else
                std::cout << "[WARN] cannot save snapshot: " << snapshotPath
                          << "\n";
            if (noDisplay)
                break;
        }

        if (!noDisplay) {
            cv::imshow(winMain, canvas);

#ifdef _WIN32
            if (!mainWnd)
                mainWnd = FindWindowW(nullptr, widen(winMain).c_str());
            if (mainWnd && !titleSet) {
                if (SetWindowTextW(mainWnd,
                                   L"眼控密码 - 26308022ckzAI")) {
                    titleSet = true;
                    std::cout << "[INFO] window title set to Chinese\n";
                }
            }
            if (!menuInstalled && menuAttempts < 30 && mainWnd) {
                menuInstalled = installMenu(mainWnd);
                if (menuInstalled)
                    std::cout << "[INFO] menu installed\n";
                ++menuAttempts;
            }
#endif

            const int key = cv::waitKey(30);
            if (cv::getWindowProperty(winMain, cv::WND_PROP_VISIBLE) < 1.0)
                break;

#ifdef _WIN32
            if (g_menuQuit)
                break;

            if (g_menuCmd != 0) {
                const int cmd = g_menuCmd;
                g_menuCmd = 0;
                if (cmd == IDM_VOICE) {
                    toggleVoice();
                } else if (!tracker.isCalibrating()) {
                    switch (cmd) {
                    case IDM_CLEAR_PIN:
                        clearPinInput();
                        break;
                    case IDM_MODE:
                        switchPasswordMode();
                        break;
                    case IDM_CHANGE_PIN:
                        beginPinChange();
                        break;
                    case IDM_CTRL:
                        tracker.setControlMode(
                            nextCtrl(tracker.controlMode()));
                        resetGazeSelection();
                        std::cout << "[CTRL] "
                                  << toUtf8(ctrlNameZh(
                                         tracker.controlMode()))
                                  << "\n";
                        break;
                    case IDM_CALIB:
                        startCal();
                        break;
                    case IDM_CLEAR_CALIB:
                        clearCal();
                        break;
                    case IDM_RECENTER:
                        recenter();
                        break;
                    case IDM_POSE:
                        tracker.setPoseEnabled(!tracker.poseEnabled());
                        resetGazeSelection();
                        std::cout << "[POSE] "
                                  << (tracker.poseEnabled() ? "ON" : "OFF")
                                  << "\n";
                        break;
                    default:
                        break;
                    }
                }
            }
#endif

            if (key == 27) {
                if (tracker.isCalibrating()) {
                    tracker.cancelCalibration();
                    calibToast = 0;
                    lastCalibStepKey = -1;
                    std::cout << "[CALIB] cancelled\n";
                    voice.say(L"标定已取消。", L"Calibration cancelled.");
                } else {
                    break;
                }
            } else if (tracker.isCalibrating()) {
                if (key == 'v' || key == 'V')
                    toggleVoice();
            } else {
                if (key == 'q' || key == 'Q') {
                    break;
                } else if (key == 'k' || key == 'K') {
                    startCal();
                } else if (key == 'x' || key == 'X') {
                    clearCal();
                } else if (key == 'c' || key == 'C') {
                    recenter();
                } else if (key == 'p' || key == 'P') {
                    tracker.setPoseEnabled(!tracker.poseEnabled());
                    resetGazeSelection();
                    std::cout << "[POSE] "
                              << (tracker.poseEnabled() ? "ON" : "OFF") << "\n";
                } else if (key == 'v' || key == 'V') {
                    toggleVoice();
                } else if (key == 'r' || key == 'R') {
                    clearPinInput();
                } else if (key == 'm' || key == 'M') {
                    switchPasswordMode();
                } else if (key == 'n' || key == 'N') {
                    beginPinChange();
                } else if (key == 'h' || key == 'H') {
                    tracker.setControlMode(nextCtrl(tracker.controlMode()));
                    resetGazeSelection();
                    std::cout << "[CTRL] "
                              << toUtf8(ctrlNameZh(tracker.controlMode()))
                              << "\n";
                } else if (key == 8 || key == 'b' || key == 'B') {
                    if (passwordMode) {
                        gate.backspace();
                        resetGazeSelection();
                        std::cout << "[PIN] backspace, entered="
                                  << gate.inputLength() << "/"
                                  << PasswordGate::kLen << "\n";
                    }
                } else if ((key == 13 || key == 32) &&
                           interaction.armed() &&
                           interaction.activeRow() >= 0) {
                    const int digit = interaction.activeRow() * kGridN +
                                      interaction.activeCol() + 1;
                    if (passwordMode) {
                        const bool accepted =
                            gate.inputDigit(static_cast<char>('0' + digit),
                                            wallNowMs());
                        std::cout << "[PIN] keyboard-confirmed digit "
                                  << (accepted ? "accepted" : "rejected")
                                  << "  entered=" << gate.inputLength() << "/"
                                  << PasswordGate::kLen << "\n";
                    } else {
                        std::cout << "[GAZE] looking at " << digit << "\n";
                    }
                    resetGazeSelection();
                } else if (passwordMode && key >= '0' && key <= '9') {
                    const bool accepted =
                        gate.inputDigit(static_cast<char>(key), wallNowMs());
                    resetGazeSelection();
                    if (accepted)
                        std::cout << "[PIN] key accepted, entered="
                                  << gate.inputLength() << "/"
                                  << PasswordGate::kLen << "  state="
                                  << toUtf8(gateStateName(gate.state()))
                                  << "\n";
                }
            }
        }

        const int64_t now = cv::getTickCount();
        const double dt =
            static_cast<double>(now - prevTick) / cv::getTickFrequency();
        if (dt > 1e-6) {
            const double inst = 1.0 / dt;
            fps = (fps <= 0.0) ? inst : fps * 0.9 + inst * 0.1;
        }
        prevTick = now;
    }

    if (!noDisplay)
        cv::destroyAllWindows();

    // 让 MSMF / Frame Server 完成异步释放后再退出，避免下一次启动
    // 立刻打开摄像头时遇到“设备仍被占用”的假故障。
    cap.release();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "[INFO] processed " << frameNo << " frames"
              << "  face=" << faceFrames << " eyes=" << eyeFrames
              << " pupil=" << pupilFrames << "\n";
    return 0;
}
