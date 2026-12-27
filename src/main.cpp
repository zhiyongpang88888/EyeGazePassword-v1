// EyeGazePassword — 眼神密码系统（真实 OpenCV 版）
// 摄像头采集 → 人脸检测 → 人眼检测 → 瞳孔质心 → 眼/头双通道融合 → 九宫格凝视 → 密码校验
// 编译环境：Visual Studio 2022 + OpenCV 4.x (x64)
// 按模块显式包含：兼容 OpenCV 4.x 与 5.x
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/videoio.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"

// [免 user32 版] 已移除 Win32 菜单模块，全部功能改用键盘快捷键（见文末按键表）

// ---------- 九宫格 UI ----------
static const int kGridN = 3;

// [交互改进·长凝视取消] 连续瞄准同一格超过该帧数即视为"长凝视"，取消本次选择/清空输入（约 5 秒）
static const int kLongGazeFrames = 150;

// [交互改进·眨眼确认] 多信号眨眼检测器，独立于识别链路，带实时诊断
// 睁眼基线：双眼平均高宽比 + 平均高度(像素)，EMA 缓慢更新。
// 闭眼判据(多信号 OR)：① 双眼检不到(Haar 闭眼时最典型的信号) ② 眼框明显变扁 ③ 眼框明显变矮。
// 从"确认睁眼"→"确认闭眼"→"恢复睁眼"触发一次眨眼事件（等价于"回车/确认"）。
// 诊断字段供界面/控制台实时观察：eyeN、ratio、base、closed、closeFrames、blinkCount。
struct BlinkDetector {
    float openRatio = 1.0f;       // 睁眼基线：眼框 height/width
    float openH     = 20.f;       // 睁眼基线：眼框平均高度(像素)
    bool  baseReady = false;
    int   closeFrames = 0;        // 当前连续闭眼帧数
    int   closedDuration = 0;     // 本次闭眼累计帧数
    int   cooldown = 0;           // 触发后冷却，防抖
    bool  wasClosed = false;      // 上一帧是否处于"已确认闭眼"状态
    bool  blink = false;          // 本帧是否产生一次眨眼边沿
    int   blinkCount = 0;         // 累计眨眼次数（诊断）
    // 诊断快照
    int   dbgEyeN = 0;
    float dbgRatio = 0.f;
    bool  dbgClosed = false;
    static const int kCloseFrames = 1;   // 连续闭眼 1 帧即算闭上（快速眨眼也能捕获）
    static const int kCooldown    = 8;   // 两次眨眼最小间隔
    static const int kMaxClosed   = 40;  // 闭眼超过该帧数视为低头/离席，不触发

    bool update(const std::vector<EyeInfo>& eyes) {
        blink = false;
        if (cooldown > 0) --cooldown;

        int n = (int)eyes.size();
        float ratio = 0.f, h = 0.f;
        if (n >= 2) {
            float r = 0.f, hh = 0.f;
            for (const auto& e : eyes)
                if (e.box.width > 0) {
                    r  += (float)e.box.height / (float)e.box.width;
                    hh += (float)e.box.height;
                }
            ratio = r / n;
            h = hh / n;
        }

        // 睁眼基线：双眼都在、高宽比合理时缓慢更新
        if (n >= 2 && ratio > 0.30f && ratio < 1.60f) {
            if (!baseReady) { openRatio = ratio; openH = h; baseReady = true; }
            else { openRatio = openRatio * 0.92f + ratio * 0.08f;
                   openH     = openH * 0.92f + h * 0.08f; }
        }

        // 闭眼判据(多信号)：双眼检不到 / 眼框变扁 / 眼框变矮
        bool closed = baseReady && (
            n < 2 ||
            ratio < openRatio * 0.72f ||
            (openH > 6.f && h < openH * 0.70f)
        );
        if (closed) {
            if (closeFrames == 0) closedDuration = 0;
            ++closeFrames;
            ++closedDuration;
        } else {
            closeFrames = 0;
        }

        // 从"已确认闭眼"恢复到"睁眼"，且闭眼时长合理 → 一次眨眼边沿
        if (wasClosed && !closed && cooldown == 0 &&
            closedDuration >= kCloseFrames && closedDuration <= kMaxClosed) {
            blink = true;
            ++blinkCount;
            cooldown = kCooldown;
        }
        wasClosed = (closeFrames >= kCloseFrames);

        dbgEyeN = n; dbgRatio = ratio; dbgClosed = closed;
        return blink;
    }
};

struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;
    int dwellFrames = 25;      // 约 1 秒（30fps 下）
    int progress[3][3] = {};
};

static void layoutGrid(GridUI& g, const cv::Rect& area)
{
    g.area = area;
    int w = area.width / kGridN, h = area.height / kGridN;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            g.cells[r][c] = cv::Rect(area.x + c * w, area.y + r * h, w, h);
}

static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c,
                       float dead = 0.35f, float idle = 0.15f)
{
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle) return false;  // 待机区
    c = gaze.x < -dead ? 0 : (gaze.x > dead ? 2 : 1);
    r = gaze.y < -dead ? 0 : (gaze.y > dead ? 2 : 1);
    return true;
}

// [交互改进] blinkConfirmMode=false：原版"盯够 dwell 自动输入"；
//            blinkConfirmMode=true ：进度满只高亮"预选"，不自动输入，等眨眼确认（=回车）
//            presetCell 在确认模式下回传当前预选数字（0=无），picked 恒为 0。
static int drawGrid(cv::Mat& canvas, GridUI& g, int curR, int curC, bool aiming,
                    bool blinkConfirmMode = false, int* presetCell = nullptr)
{
    static const char* labels[3][3] = { {"1","2","3"}, {"4","5","6"}, {"7","8","9"} };
    int picked = 0;
    if (presetCell) *presetCell = 0;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            bool hot = aiming && r == curR && c == curC;
            if (hot) {
                g.progress[r][c]++;
                if (g.progress[r][c] >= g.dwellFrames) {
                    if (blinkConfirmMode) {
                        // 确认模式：进度钳位在满值，仅高亮预选，等待眨眼确认
                        g.progress[r][c] = g.dwellFrames;
                        if (presetCell) *presetCell = r * 3 + c + 1;
                    } else {
                        picked = r * 3 + c + 1;
                        g.progress[r][c] = 0;
                        for (int i = 0; i < 3; i++)
                            for (int j = 0; j < 3; j++) g.progress[i][j] = 0;
                    }
                }
            } else {
                g.progress[r][c] = 0;
            }

            cv::Rect cr = g.cells[r][c];
            cv::Mat roi = canvas(cr);
            cv::Mat lay(roi.size(), CV_8UC3,
                        hot ? cv::Scalar(0, 150, 0) : cv::Scalar(50, 50, 50));
            cv::addWeighted(lay, hot ? 0.55 : 0.40, roi, hot ? 0.45 : 0.60, 0, roi);
            cv::rectangle(canvas, cr, hot ? cv::Scalar(0, 220, 0) : cv::Scalar(90, 90, 90), 2);

            if (hot) {
                float p = (float)g.progress[r][c] / g.dwellFrames;
                cv::rectangle(canvas,
                    cv::Rect(cr.x + 2, cr.y + 2, (int)((cr.width - 4) * p), 6),
                    cv::Scalar(0, 255, 255), cv::FILLED);
            }

            int baseline = 0;
            cv::Size ts = cv::getTextSize(labels[r][c], cv::FONT_HERSHEY_SIMPLEX, 1.6, 3, &baseline);
            cv::Point org(cr.x + (cr.width - ts.width) / 2,
                          cr.y + (cr.height + ts.height) / 2);
            cv::putText(canvas, labels[r][c], org, cv::FONT_HERSHEY_SIMPLEX, 1.6,
                        hot ? cv::Scalar(0, 255, 0) : cv::Scalar(230, 230, 230),
                        3, cv::LINE_AA);
        }
    }
    return picked;
}

static const char* ctrlName(ControlMode m)
{
    switch (m) {
    case ControlMode::EyeOnly:  return "EYE ONLY";
    case ControlMode::HeadOnly: return "HEAD ONLY";
    default:                    return "FUSED";
    }
}
static ControlMode nextCtrl(ControlMode m)
{
    return (ControlMode)(((int)m + 1) % 3);
}

// ---------- 检测框与视线向量绘制 ----------
static void drawOverlay(cv::Mat& frame, const TrackResult& tr)
{
    if (!tr.faceFound) {
        cv::putText(frame, "No face", cv::Point(20, 30),
                    cv::FONT_HERSHEY_SIMPLEX, 0.8, cv::Scalar(0, 0, 255), 2);
        return;
    }
    cv::rectangle(frame, tr.faceBox, cv::Scalar(0, 255, 255), 2);
    int pupils = 0;
    for (auto& e : tr.eyes) {
        cv::rectangle(frame, e.box, cv::Scalar(255, 0, 0), 1);
        if (e.hasPupil) {
            cv::circle(frame, e.pupil, 3, cv::Scalar(0, 0, 255), cv::FILLED);
            pupils++;
        }
    }
    cv::putText(frame, "eyes=" + std::to_string(tr.eyes.size()) +
                       "  pupil=" + std::to_string(pupils),
                cv::Point(20, 30), cv::FONT_HERSHEY_SIMPLEX, 0.7,
                (pupils == 2 ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255)), 2);

    cv::Point fc(tr.faceBox.x + tr.faceBox.width / 2,
                 tr.faceBox.y + tr.faceBox.height / 2);
    auto arrow = [&](const cv::Point2f& g, const cv::Scalar& color, int thick) {
        cv::Point tip = fc + cv::Point((int)(g.x * 0.45f * tr.faceBox.width),
                                       (int)(g.y * 0.45f * tr.faceBox.height));
        cv::line(frame, fc, tip, color, thick, cv::LINE_AA);
        cv::circle(frame, tip, 4, color, cv::FILLED);
    };
    arrow(tr.gazeEye,  cv::Scalar(0, 255, 0),   2);   // 绿：眼
    arrow(tr.gazeHead, cv::Scalar(0, 165, 255), 2);   // 橙：头
    arrow(tr.gaze,     cv::Scalar(255, 0, 255), 1);   // 品红：融合

    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

// ---------- 标定目标绘制 ----------
static void drawCalibration(cv::Mat& canvas, const GridUI& grid, const GazeTracker& t)
{
    if (!t.isCalibrating()) return;
    int r = 1, c = 1;
    t.calibTargetCell(r, c);
    cv::Rect cr = grid.cells[r][c];
    cv::Point center(cr.x + cr.width / 2, cr.y + cr.height / 2);

    cv::rectangle(canvas, cr, cv::Scalar(0, 220, 220), 3);
    int radius = 16 + (t.calibPreparing() ? 4 : 0);
    cv::circle(canvas, center, radius, cv::Scalar(0, 255, 255), cv::FILLED, cv::LINE_AA);
    cv::circle(canvas, center, radius + 12, cv::Scalar(0, 200, 200), 2, cv::LINE_AA);

    float p = t.calibProgress();
    if (p > 0.001f) {
        cv::ellipse(canvas, center, cv::Size(radius + 24, radius + 24), 0.0,
                    -90.0, -90.0 + 360.0 * p, cv::Scalar(0, 255, 0), 5, cv::LINE_AA);
    }

    std::string msg = std::string("CALIBRATION ") + (t.calibHeadPhase() ? "HEAD " : "EYE ")
                    + std::to_string(t.calibStep() + 1) + "/" + std::to_string(t.calibTotal());
    if (t.calibPreparing())      msg += "  -  get ready, look at the dot";
    else if (t.calibHeadPhase()) msg += "  -  turn head toward the dot";
    else                         msg += "  -  keep head still, look at the dot";
    cv::putText(canvas, msg, cv::Point(20, canvas.rows - 80),
                cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 255), 2);
}

// ---------- 工具函数 ----------
static std::string findCascadeDir()
{
    const char* candidates[] = {
        "data/haarcascades",
        "../data/haarcascades",
        "../../data/haarcascades",
        "EyeGazePassword/data/haarcascades",
    };
    for (auto p : candidates) {
        cv::FileStorage fs(std::string(p) + "/haarcascade_frontalface_alt2.xml", cv::FileStorage::READ);
        if (fs.isOpened()) return p;
    }
#ifdef _WIN32
    // MSVC 认为 getenv 不安全（C4996），Windows 下改用 _dupenv_s
    char* envBuf = nullptr;
    size_t envSize = 0;
    if (_dupenv_s(&envBuf, &envSize, "OPENCV_DIR") == 0 && envBuf != nullptr) {
        std::string dir(envBuf);
        std::free(envBuf);
        return dir + "/etc/haarcascades";
    }
    return "";
#else
    const char* opencvDir = std::getenv("OPENCV_DIR");
    if (opencvDir != nullptr)
        return std::string(opencvDir) + "/etc/haarcascades";
    return "";
#endif
}

static int autoPickCamera()
{
    for (int i = 0; i < 4; i++) {
        cv::VideoCapture c(i);
        if (!c.isOpened()) continue;
        cv::Mat f;
        for (int k = 0; k < 10; k++) c >> f;   // 丢掉前几帧
        if (f.empty()) continue;
        cv::Scalar m = cv::mean(f);
        double avg = (m[0] + m[1] + m[2]) / 3.0;
        std::cout << "[INFO] camera " << i << " mean=" << avg
                  << (avg > 30 ? "  <- use" : "  (dark, skip)") << "\n";
        if (avg > 30) return i;
    }
    return 0;
}

// ============================================================
int main(int argc, char** argv)
{
    // 命令行参数
    int  camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    int  maxFrames = 0;
    bool autoCalib = false;
    bool loopVideo = false;
    bool noGui = false;                     // --no-gui：不创建窗口/不渲染（CI 冒烟测试、纯算法验证用）
    std::string setPasswordArg;             // [改密码功能] --set-password 2468
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc)      { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc)  { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--calibrate")              { autoCalib = true; }
        else if (a == "--loop")                   { loopVideo = true; }
        else if (a == "--no-gui")                 { noGui = true; }
        else if (a == "--set-password" && i + 1 < argc) { setPasswordArg = argv[++i]; }
    }

    // 跟踪器 + 级联模型
    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load Haar cascades. "
                  << "把 data/haarcascades 放到 exe 同级目录，或设置 OPENCV_DIR。\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    // 加载已有标定
    std::string calibPath = "data/calibration.yml";
    const char* calibCandidates[] = {
        "data/calibration.yml", "../data/calibration.yml", "../../data/calibration.yml"
    };
    for (auto p : calibCandidates) {
        std::ifstream f(p);
        if (!f.good()) continue;
        if (tracker.loadCalibration(p)) { calibPath = p; break; }
    }

    // 视频源
    cv::VideoCapture cap;
    if (!videoPath.empty()) {
        cap.open(videoPath);
    } else {
        if (!camSpecified) camIndex = autoPickCamera();
        cap.open(camIndex);
    }
    if (!cap.isOpened()) {
        std::cerr << "[ERROR] cannot open camera/video.\n";
        return 1;
    }

    // 窗口（--no-gui 下不创建，避免无人值守 CI 报错）
    const std::string winMain = "EyeGazePassword";
    if (!noGui) cv::namedWindow(winMain, cv::WINDOW_AUTOSIZE);

    VoiceGuide voice;
    if (!noGui) voice.init();
    GridUI grid;
    PasswordGate gate;
    // [改密码功能] 加载 data/password.txt（首次运行以默认 1234 生成加盐哈希并落盘）
    const std::string credPath = "data/password.txt";
    if (!gate.loadOrCreate(credPath)) {
        // data 目录不存在时退化为内存默认密码 1234，不阻断运行
        std::cerr << "[WARN] cannot write " << credPath
                  << ", using in-memory default PIN 1234 (create data/ folder to enable saving)\n";
        gate.setPassword("1234");   // 设置内存盐+哈希
    }
    std::cout << "[PASSWORD] credential loaded -> " << credPath << "\n";
    // 命令行 --set-password 2468：直接改密码后退出（VS 调试→命令参数填一次即可）
    if (!setPasswordArg.empty()) {
        if (gate.setPassword(setPasswordArg))
            std::cout << "[PASSWORD] password changed to " << setPasswordArg << " (saved to " << credPath << ")\n";
        else
            std::cout << "[PASSWORD] invalid password (must be 4 digits)\n";
        return 0;
    }

    // [改密码功能] 程序内 N 键改密码向导状态：
    //   0=未改密码 1=输入旧密码 2=输入新密码 3=确认新密码
    int  changeStep = 0;
    std::string chgOld, chgNew, chgBuf;
    std::string chgMsg;                     // 提示文字（成功/失败）
    int  chgToast = 0;                      // 提示显示帧数
    auto feedChangeDigit = [&](char d) {
        if (d < '0' || d > '9') return;
        chgBuf.push_back(d);
        std::cout << "[CHANGE] step " << changeStep << " buf=" << chgBuf << "\n";
        if (chgBuf.size() < (size_t)PasswordGate::kLen) return;
        std::string v = chgBuf; chgBuf.clear();
        if (changeStep == 1) {              // 校验旧密码
            if (gate.checkPin(v)) { chgOld = v; changeStep = 2; chgMsg = ""; }
            else { changeStep = 0; chgMsg = "OLD PIN WRONG - change cancelled"; chgToast = 90; }
        } else if (changeStep == 2) {       // 暂存新密码
            chgNew = v; changeStep = 3; chgMsg = "";
        } else if (changeStep == 3) {       // 确认新密码
            if (v == chgNew && gate.changePassword(chgOld, chgNew)) {
                changeStep = 0; chgMsg = "PASSWORD CHANGED & SAVED"; chgToast = 120;
                std::cout << "[PASSWORD] changed OK -> " << credPath << "\n";
            } else {
                changeStep = 0; chgMsg = "MISMATCH / SAVE FAILED - cancelled"; chgToast = 90;
            }
        }
    };

    bool passwordMode = false;
    int calibCooldown = 0;
    int calibToast = 0;
    int lastCalibStepKey = -1;
    int lastR = -1, lastC = -1, same = 0;

    // [交互改进] 眨眼确认 + 长凝视取消
    bool blinkConfirm = true;        // 默认开启眨眼确认；按 B 切回原版"盯够自动输入"
    BlinkDetector blinkDet;
    bool longGazeBlock = false;      // 长凝视取消后锁定，直到视线离开该格才解除
    int  blinkToast = 0;             // "BLINK CONFIRMED" 提示帧数
    int  blinkSeenToast = 0;         // 检测到眨眼即时反馈（即使未预选也提示，便于确认识别生效）
    int  cancelToast = 0;            // "LONG GAZE CANCELLED" 提示帧数
    // 确认一个数字（眨眼确认 / 回车兜底 / 传统自动输入 共用）
    auto commitDigit = [&](int d) {
        if (passwordMode) {
            char ch = (char)('0' + d);
            if (changeStep != 0) feedChangeDigit(ch);   // 改密码向导中：数字进向导
            else {
                gate.inputDigit(ch);
                std::cout << "[KEY] " << d << "  password=" << gate.entered() << "\n";
            }
        } else {
            std::cout << "[GAZE] looking at " << d << "\n";
        }
    };

    if (autoCalib) tracker.startCalibration();

    cv::Mat frame;
    int frameNo = 0;
    while (true) {
        cap >> frame;
        if (frame.empty()) {
            if (loopVideo && !videoPath.empty()) {
                cap.open(videoPath);
                if (!cap.isOpened()) break;
                continue;
            }
            break;
        }
        if (maxFrames > 0 && frameNo >= maxFrames) break;
        ++frameNo;
        cv::flip(frame, frame, 1);   // 镜像

        TrackResult tr = tracker.process(frame);

        // 标定完成事件（consume 语义：读一次即清）
        if (tracker.consumeCalibFinished()) {
            std::cout << "[CALIB] finished. eyeOk=" << tracker.calibrationValid() << "\n";
            tracker.saveCalibration(calibPath);
            calibCooldown = 40;
            calibToast = 75;
            lastCalibStepKey = -1;
        }

        // 标定点切换提示
        if (tracker.isCalibrating()) {
            int k = (tracker.calibHeadPhase() ? 100 : 0) + tracker.calibStep();
            if (k != lastCalibStepKey) {
                lastCalibStepKey = k;
                std::cout << "[CALIB] step " << (tracker.calibHeadPhase() ? "HEAD " : "EYE ")
                          << (tracker.calibStep() + 1) << "/" << tracker.calibTotal() << "\n";
                if (tracker.calibHeadPhase())
                    voice.say(L"头部标定，请用头部跟随圆点。", L"Head calibration, turn your head to the dot.");
                else
                    voice.say(L"眼动标定，请保持头部不动，只用眼睛看圆点。",
                              L"Eye calibration, keep your head still and look at the dot.");
            }
        } else {
            lastCalibStepKey = -1;
        }

        drawOverlay(frame, tr);

        cv::Mat canvas = frame.clone();
        int barH = 56;
        int gs = std::min(canvas.cols, canvas.rows - barH) * 85 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2,
                                  (canvas.rows - barH - gs) / 2, gs, gs));

        if (calibCooldown > 0) --calibCooldown;

        int curR = -1, curC = -1;
        bool aiming = !tracker.isCalibrating() && calibCooldown <= 0
                   && tr.faceFound && gazeToCell(tr.gaze, curR, curC);
        if (aiming && curR == lastR && curC == lastC) same++;
        else { same = 0; lastR = curR; lastC = curC; }
        bool stable = aiming && same >= 3;

        // 视线离开当前格 → 解除长凝视锁定
        if (!aiming || curR != lastR || curC != lastC) longGazeBlock = false;

        // [交互改进] 眨眼检测（独立于识别链路，仅读 tr.eyes）
        bool blinkEvt = blinkDet.update(tr.eyes);
        if (blinkEvt && !tracker.isCalibrating()) {
            blinkSeenToast = 25;
            std::cout << "[BLINK] #" << blinkDet.blinkCount << " detected (eyeN="
                      << blinkDet.dbgEyeN << " ratio=" << blinkDet.dbgRatio
                      << " base=" << blinkDet.openRatio << ")\n";
        }
        // 调试行（视线向量）
        char dbg[280];
        snprintf(dbg, sizeof(dbg),
                 "eye=(%.2f,%.2f) head=(%.2f,%.2f) ctl=(%.2f,%.2f) mode=%s calib=%s %s",
                 tr.gazeEye.x, tr.gazeEye.y, tr.gazeHead.x, tr.gazeHead.y,
                 tr.gaze.x, tr.gaze.y, ctrlName(tracker.controlMode()),
                 tracker.calibrationValid() ? "YES" : "AUTO",
                 blinkConfirm ? "BLINK-CONFIRM:ON" : "BLINK-CONFIRM:OFF");
        cv::putText(canvas, dbg, cv::Point(12, canvas.rows - barH - 12),
                    cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(220, 220, 220), 1, cv::LINE_AA);

        // 眨眼实时诊断行（画在视线调试行上方，便于观察睁眼/闭眼状态）
        char bdiag[120];
        snprintf(bdiag, sizeof(bdiag),
                 "BLINK eyeN=%d ratio=%.2f base=%.2f %s cf=%d cnt=%d",
                 blinkDet.dbgEyeN, blinkDet.dbgRatio, blinkDet.openRatio,
                 blinkDet.dbgClosed ? "CLOSED" : "OPEN  ",
                 blinkDet.closeFrames, blinkDet.blinkCount);
        cv::putText(canvas, bdiag, cv::Point(12, canvas.rows - barH - 108),
                    cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 255), 1, cv::LINE_AA);

        int preset = 0;
        int picked = drawGrid(canvas, grid, curR, curC, stable, blinkConfirm, &preset);

        // 控制台每秒打印一次眨眼诊断（含预选数字 preset），便于定位"睁眼确认"卡在哪一步
        if (frameNo % 30 == 0) {
            std::cout << "[BLINK-DIAG] eyeN=" << blinkDet.dbgEyeN
                      << " ratio=" << blinkDet.dbgRatio
                      << " base=" << blinkDet.openRatio
                      << " baseH=" << blinkDet.openH
                      << " baseReady=" << (blinkDet.baseReady ? 1 : 0)
                      << " closed=" << (blinkDet.dbgClosed ? 1 : 0)
                      << " cf=" << blinkDet.closeFrames
                      << " wasClosed=" << (blinkDet.wasClosed ? 1 : 0)
                      << " cnt=" << blinkDet.blinkCount
                      << " preset=" << preset
                      << " aim=" << (aiming ? curR * 3 + curC + 1 : 0) << "\n";
        }
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);

        // [交互改进] 长凝视取消：连续盯同一格过久 → 取消预选/清空输入并锁定，防止误触
        if (stable && !longGazeBlock && same >= kLongGazeFrames) {
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) grid.progress[i][j] = 0;
            longGazeBlock = true;
            cancelToast = 90;
            std::cout << "[LONG-GAZE] cancelled (same=" << same << ")\n";
            if (!blinkConfirm && passwordMode && changeStep == 0) gate.clear();  // 传统模式顺带清空本次输入
        }

        // 选中数字：确认模式需"预选 + 眨眼确认(闭眼=回车)"，传统模式维持原版盯够自动输入
        int confirmed = 0;
        if (!tracker.isCalibrating() && !longGazeBlock) {
            if (blinkConfirm) {
                if (preset > 0 && blinkEvt) {
                    confirmed = preset;
                    blinkToast = 45;
                    for (int i = 0; i < 3; i++)
                        for (int j = 0; j < 3; j++) grid.progress[i][j] = 0;
                }
            } else {
                confirmed = picked;
            }
        }

        if (confirmed > 0) commitDigit(confirmed);

        // 预选提示 / 眨眼即时反馈 / 确认反馈 / 长凝视取消反馈（画在九宫格上方）
        if (blinkConfirm && preset > 0 && !longGazeBlock && !tracker.isCalibrating()) {
            cv::putText(canvas, "BLINK or ENTER to confirm " + std::to_string(preset),
                        cv::Point(12, canvas.rows - barH - 36),
                        cv::FONT_HERSHEY_SIMPLEX, 0.65, cv::Scalar(0, 255, 255), 2, cv::LINE_AA);
        }
        if (blinkSeenToast > 0) {
            cv::putText(canvas, "BLINK DETECTED",
                        cv::Point(12, canvas.rows - barH - 84),
                        cv::FONT_HERSHEY_SIMPLEX, 0.65, cv::Scalar(0, 255, 255), 2, cv::LINE_AA);
            --blinkSeenToast;
        }
        if (blinkToast > 0) {
            cv::putText(canvas, "BLINK CONFIRMED",
                        cv::Point(12, canvas.rows - barH - 60),
                        cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 0), 2, cv::LINE_AA);
            --blinkToast;
        }
        if (cancelToast > 0) {
            cv::putText(canvas, "LONG GAZE >> CANCELLED (look away to reset)",
                        cv::Point(12, canvas.rows - barH - 60),
                        cv::FONT_HERSHEY_SIMPLEX, 0.65, cv::Scalar(0, 100, 255), 2, cv::LINE_AA);
            --cancelToast;
        }

        // 状态栏
        {
            std::string status;
            if (chgToast > 0) {
                status = chgMsg;
                --chgToast;
            } else if (changeStep != 0) {
                status = changeStep == 1 ? "CHANGE PIN: enter OLD 4-digit PIN (Esc=cancel)"
                       : changeStep == 2 ? "CHANGE PIN: enter NEW 4-digit PIN (Esc=cancel)"
                                         : "CHANGE PIN: re-enter NEW PIN to confirm (Esc=cancel)";
            } else if (calibToast > 0) {
                status = "CALIBRATION FINISHED";
                --calibToast;
            } else {
                status = passwordMode ? "Mode: PASSWORD (N=change PIN, B=blink mode)" : "Mode: GAZE DEMO (B=blink mode)";
                status += blinkConfirm ? "  [BLINK=ENTER]" : "  [AUTO-DWELL]";
                if (gate.state() == 1) status += "  >> ACCESS GRANTED";
                if (gate.state() == 2) status += "  >> WRONG PASSWORD";
                if (gate.state() == 3) status += "  >> LOCKED (press R to unlock)";
            }
            cv::rectangle(canvas, cv::Rect(0, canvas.rows - barH, canvas.cols, barH),
                          cv::Scalar(30, 30, 30), cv::FILLED);
            cv::putText(canvas, status, cv::Point(12, canvas.rows - barH + 22),
                        cv::FONT_HERSHEY_SIMPLEX, 0.65, cv::Scalar(0, 255, 255), 2);
            const std::string& curBuf = (changeStep != 0) ? chgBuf : gate.entered();
            // [明文显示] 直接展示已输入的数字，未输入位用 _ 占位（如 "12__"）
            std::string shown = curBuf + std::string(PasswordGate::kLen - curBuf.size(), '_');
            cv::putText(canvas, "PIN: " + shown, cv::Point(12, canvas.rows - 12),
                        cv::FONT_HERSHEY_SIMPLEX, 0.65, cv::Scalar(255, 255, 255), 2);
        }

        int key = -1;
        if (!noGui) {
            cv::imshow(winMain, canvas);
            key = cv::waitKey(30);
        }



        // 键盘快捷键
        auto toggleVoiceKey = [&]() {
            voice.toggle();
            std::cout << "[VOICE] " << (voice.enabled() ? "ON" : "OFF") << "\n";
        };
        if (tracker.isCalibrating()) {
            if (key == 27) { tracker.cancelCalibration(); lastCalibStepKey = -1; }
            if (key == 'v' || key == 'V') toggleVoiceKey();
        } else {
            // [交互改进] 回车/空格 = 手动"确认"（闭眼=回车的键盘兜底，戴眼镜检不到眼时可用）
            if (blinkConfirm && !longGazeBlock && preset > 0 &&
                (key == 13 || key == 10 || key == ' ')) {
                commitDigit(preset);
                blinkToast = 45;
                for (int i = 0; i < 3; i++)
                    for (int j = 0; j < 3; j++) grid.progress[i][j] = 0;
                std::cout << "[ENTER] confirmed " << preset << " (manual fallback for blink)\n";
            }
            // 改密码向导进行中：Esc 取消，数字键进向导
            if (changeStep != 0) {
                if (key == 27) { changeStep = 0; chgBuf.clear(); chgMsg = "CHANGE CANCELLED"; chgToast = 60; }
                else if (key >= '0' && key <= '9') feedChangeDigit((char)key);
            } else {
                if (key == 27 || key == 'q' || key == 'Q') break;
                if (key == 'k' || key == 'K') tracker.startCalibration();
                if (key == 'x' || key == 'X') { tracker.clearCalibration(); std::remove(calibPath.c_str()); }
                if (key == 'v' || key == 'V') toggleVoiceKey();
                if (key == 'r' || key == 'R') gate.resetAttempts();
                if (key == 'm' || key == 'M') { passwordMode = !passwordMode; gate.clear(); }
                if (key == 'h' || key == 'H') tracker.setControlMode(nextCtrl(tracker.controlMode()));
                if (key == 'c' || key == 'C') tracker.recenterCalibration();
                if (key == 'p' || key == 'P') tracker.setPoseEnabled(!tracker.poseEnabled());
                // [交互改进] B 键切换眨眼确认模式（开=眨眼=回车，关=原版盯够自动输入）
                if (key == 'b' || key == 'B') {
                    blinkConfirm = !blinkConfirm;
                    longGazeBlock = false;
                    for (int i = 0; i < 3; i++)
                        for (int j = 0; j < 3; j++) grid.progress[i][j] = 0;
                    std::cout << "[MODE] blink-confirm=" << (blinkConfirm ? "ON (blink=enter)" : "OFF (auto-dwell)") << "\n";
                }
                // [改密码功能] 密码模式下按 N 启动改密码向导（需未锁定）
                if ((key == 'n' || key == 'N') && passwordMode && gate.state() != 3) {
                    changeStep = 1; chgBuf.clear(); chgOld.clear(); chgNew.clear(); chgMsg = ""; chgToast = 0;
                    std::cout << "[PASSWORD] change PIN: enter OLD 4-digit PIN\n";
                }
                if (passwordMode && key >= '0' && key <= '9') {
                    gate.inputDigit((char)key);
                    std::cout << "[KEY] " << (char)key << "  password=" << gate.entered() << "\n";
                }
            }
        }
    }

    std::cout << "[INFO] processed " << frameNo << " frames\n";
    return 0;
}
