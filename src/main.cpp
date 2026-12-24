// EyeGazePassword - 课设 demo 主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 头+眼融合控制 / 密码输入
// 按键：ESC退出(设置中ESC=取消)，Q退出，R重新输入，M切换模式，S设置新密码，
//       H切换控制模式(融合/眼睛/头部)，C重置头部中立位，P开关头部转角项，F开关卡尔曼防抖
// 眼控输入：凝视数字选中后，需再「眨眼一次」确认才输入该位；连续输错 3 次锁定 30 秒。
// 菜单：文件-退出；模式-切换/重置/控制模式；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <chrono>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
// OpenCV 自带窗口过程不认识菜单命令，所以子类化它：收到 WM_COMMAND 时
// 记下命令码，主循环每帧读取执行（同一 UI 线程，安全）。
static bool g_menuQuit = false;
static int  g_menuCmd = 0;   // 1=重置输入  2=切换密码模式  3=切换控制模式  4=重置头部中立位  8=设置新密码
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT     = 1001,
    IDM_RESET    = 1002,
    IDM_MODE     = 1003,
    IDM_ABOUT    = 1004,
    IDM_CONTROL  = 1005,
    IDM_RECENTER = 1006,
    IDM_CALIB    = 1007,
    IDM_CLEARCAL = 1008,
    IDM_VOICE    = 1009,
    IDM_SETPWD   = 1010,
    IDM_KF       = 1011,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:     g_menuQuit = true; break;
        case IDM_RESET:    g_menuCmd  = 1;    break;
        case IDM_MODE:     g_menuCmd  = 2;    break;
        case IDM_CONTROL:  g_menuCmd  = 3;    break;
        case IDM_RECENTER: g_menuCmd  = 4;    break;
        case IDM_CALIB:    g_menuCmd  = 5;    break;
        case IDM_CLEARCAL: g_menuCmd  = 6;    break;
        case IDM_VOICE:    g_menuCmd  = 7;    break;
        case IDM_SETPWD:   g_menuCmd  = 8;    break;
        case IDM_KF:       g_menuCmd  = 9;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 1 秒选中后，再「眨眼一次」确认才输入该位（闭眼=回车）；\n"
                L"3 秒内不眨眼或视线移开都会自动取消本次待确认。\n"
                L"视线默认采用 EMA 指数平滑防抖，F 键可开启卡尔曼滤波对比；\n"
                L"连续输错 3 次将锁定 30 秒并弹出提示。\n"
                L"K 键开始引导式标定：先眼 5 点，再头 5 点；全程有语音提示，结果自动保存。\n"
                L"C 键重取零位，X 键清除标定回到自动量程，V 键开关语音指导。\n"
                L"默认是「头+眼融合」控制：转头/移头和转眼都能选格；\n"
                L"H 键切换 融合 / 只用眼睛 / 只用头部。\n"
                L"S 键或菜单「设置新密码」：用键盘输入 4 位数字两次确认，成功后自动进入密码输入界面。\n"
                L"验证密码时请用眼睛注视九宫格数字（眼控）+ 眨眼确认，键盘数字此时不生效。\n"
                L"密码保存在 data\\password.txt，下次启动自动读取；没有该文件时启动会先要求设置。",
                L"关于", MB_OK | MB_ICONINFORMATION);
            break;
        }
        return 0;
    }
    return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
}

static void installMenu(const std::string& title)
{
    HWND hWnd = FindWindowW(NULL, std::wstring(title.begin(), title.end()).c_str());
    if (!hWnd) return;

    HMENU hBar   = CreateMenu();
    HMENU hFile  = CreatePopupMenu();   // 文件
    HMENU hMode  = CreatePopupMenu();   // 模式
    HMENU hHelp  = CreatePopupMenu();   // 帮助

    AppendMenuW(hFile, MF_STRING, IDM_EXIT,     L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE,     L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_CONTROL,  L"切换控制模式 融合/眼睛/头部(&H)");
    AppendMenuW(hMode, MF_STRING, IDM_RECENTER, L"重置零位/中立位(&C)");
    AppendMenuW(hMode, MF_STRING, IDM_CALIB,    L"开始眼/头引导式标定(&K)");
    AppendMenuW(hMode, MF_STRING, IDM_CLEARCAL, L"清除标定，回到自动量程(&X)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET,    L"重置密码(&R)");
    AppendMenuW(hMode, MF_STRING, IDM_SETPWD,   L"设置新密码(&S)");
    AppendMenuW(hMode, MF_STRING, IDM_KF,       L"卡尔曼防抖开关(&F)");
    AppendMenuW(hHelp, MF_STRING, IDM_VOICE,    L"语音指导开关(&V)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT,    L"关于(&A)...");

    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hHelp, L"帮助(&H)");

    SetMenu(hWnd, hBar);
    // 子类化：替换窗口过程，接管菜单命令，其余消息仍交回 OpenCV
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif // _WIN32

// ---------------- 九宫格参数 ----------------
// 3x3 宫格半透明覆盖在视频画面正中央：
//   看正前稍偏 = 5，看左上 = 1 ... 方向与屏幕位置一致（所见即所得）
static const int kGridN = 3;
static constexpr double kPendingTimeoutMs = 3000.0; // 待确认超过 3 秒不眨眼就自动取消
struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;          // 整个宫格区域
    int dwellFrames = 12;   // 凝视多少帧算"选中"（约 0.5~1 秒，取决于摄像头帧率）
    int progress[3][3] = {}; // 每格已凝视帧数
    int pending = 0;        // 已凝视选中、等待眨眼确认的数字（1~9），0=无
    double pendingStart = 0.0;     // 进入待确认的时间戳（tick）
    double pendingRemainMs = 0.0;  // 剩余确认时间（供状态栏显示）
    int pendingCooldown = 0;       // 超时取消后的短暂冷却，避免立即重复进入待确认
    int lockedCell = 0;     // 已输入格，视线须先离开才允许再次选中（防重复）
};

static void layoutGrid(GridUI& g, const cv::Rect& area)
{
    g.area = area;
    int w = area.width / kGridN, h = area.height / kGridN;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            g.cells[r][c] = cv::Rect(area.x + c * w, area.y + r * h, w, h);
}

// 由视线偏移 (-1..1) 推出宫格行列
// idle：正中央很小的"待机区"，避免发呆时在 5 附近抖动
// dead：三段分界线，大于它才到左右/上下列
static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c,
                       float dead = 0.25f, float idle = 0.15f)
{
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle) return false;
    c = gaze.x < -dead ? 0 : (gaze.x > dead ? 2 : 1);
    r = gaze.y < -dead ? 0 : (gaze.y > dead ? 2 : 1);
    return true;
}

// 画宫格（半透明覆盖在视频上）；返回本帧"眨眼确认后输入"的数字（1~9），0 表示没有。
// 交互改成两步：凝视满 dwellFrames → 进入 pending（蓝色高亮等待眨眼）→ 检测到眨眼才输入。
// 取消条件：① 视线稳定移到别的格子；② 超过 kPendingTimeoutMs 未眨眼（超时取消）。
// 已输入格需视线离开才能再选（防重复）。
static int drawGrid(cv::Mat& canvas, GridUI& g, int curR, int curC, bool aiming, bool blink)
{
    static const char* labels[3][3] = { {"1","2","3"}, {"4","5","6"}, {"7","8","9"} };
    int numNow = (aiming && curR >= 0 && curC >= 0) ? (curR * 3 + curC + 1) : 0;

    if (!aiming) g.lockedCell = 0;
    else if (g.lockedCell && numNow != g.lockedCell) g.lockedCell = 0;

    int picked = 0;
    g.pendingRemainMs = 0.0;
    if (g.pending > 0) {
        double elapsedMs = (cv::getTickCount() - g.pendingStart) * 1000.0 / cv::getTickFrequency();
        g.pendingRemainMs = std::max(0.0, kPendingTimeoutMs - elapsedMs);
        if (elapsedMs >= kPendingTimeoutMs) {
            g.pending = 0;
            g.pendingRemainMs = 0.0;
            g.pendingCooldown = 15;      // 约 1 秒冷却，给用户移开视线的时间
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) g.progress[i][j] = 0;
            std::cout << "[GAZE] pending timeout (3s), cancelled\n";
        } else if (aiming && numNow != g.pending) {
            g.pending = 0;               // 视线移到别的格子 → 取消待确认
            g.pendingRemainMs = 0.0;
            std::cout << "[GAZE] pending cancelled (gaze moved)\n";
        } else if (blink) {
            picked = g.pending;          // 闭眼→睁眼：确认这一位
            g.lockedCell = g.pending;
            g.pending = 0;
            g.pendingRemainMs = 0.0;
        }
    }

    // 没有待确认项时，正常累计凝视进度
    if (g.pending == 0) {
        if (g.pendingCooldown > 0) --g.pendingCooldown;
        else for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                bool hot = aiming && r == curR && c == curC;
                int num = r * 3 + c + 1;
                if (hot && num != g.lockedCell) {
                    g.progress[r][c]++;
                    if (g.progress[r][c] >= g.dwellFrames) {
                        g.pending = num;   // 凝视达标，等待眨眼确认（不直接输入）
                        g.pendingStart = (double)cv::getTickCount();
                        g.pendingRemainMs = kPendingTimeoutMs;
                        for (int i = 0; i < 3; i++)
                            for (int j = 0; j < 3; j++) g.progress[i][j] = 0;
                        break;
                    }
                } else {
                    g.progress[r][c] = 0;
                }
            }
            if (g.pending > 0) break;
        }
    }

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            int num = r * 3 + c + 1;
            bool hot = aiming && r == curR && c == curC;
            bool waiting = (g.pending == num);
            cv::Rect cr = g.cells[r][c];

            // 半透明底色：waiting=蓝色(待眨眼)，hot=绿色(凝视中)，其余=灰
            cv::Mat roi = canvas(cr);
            cv::Scalar tint = waiting ? cv::Scalar(255, 160, 0)
                            : (hot ? cv::Scalar(0, 150, 0) : cv::Scalar(50, 50, 50));
            double alpha = (waiting || hot) ? 0.55 : 0.40;
            cv::Mat lay(roi.size(), CV_8UC3, tint);
            cv::addWeighted(lay, alpha, roi, 1.0 - alpha, 0, roi);
            cv::rectangle(canvas, cr,
                          waiting ? cv::Scalar(255, 200, 0)
                                  : (hot ? cv::Scalar(0, 220, 0) : cv::Scalar(90, 90, 90)),
                          waiting ? 3 : 2);

            // 进度条：凝视中走黄条；待眨眼时整条蓝条常亮
            if (hot) {
                float p = (float)g.progress[r][c] / g.dwellFrames;
                cv::rectangle(canvas,
                    cv::Rect(cr.x + 2, cr.y + 2, (int)((cr.width - 4) * p), 6),
                    cv::Scalar(0, 255, 255), cv::FILLED);
            }
            if (waiting) {
                // 橙底 + 黄色倒计时条，剩余时间一目了然
                cv::rectangle(canvas,
                    cv::Rect(cr.x + 2, cr.y + 2, cr.width - 4, 6),
                    cv::Scalar(255, 180, 0), cv::FILLED);
                float remain = (float)(g.pendingRemainMs / kPendingTimeoutMs);
                cv::rectangle(canvas,
                    cv::Rect(cr.x + 2, cr.y + 2,
                             (int)((cr.width - 4) * std::max(0.f, std::min(1.f, remain))), 6),
                    cv::Scalar(0, 255, 255), cv::FILLED);
            }
            int baseline = 0;
            cv::Size ts = cv::getTextSize(labels[r][c], cv::FONT_HERSHEY_SIMPLEX, 1.6, 3, &baseline);
            cv::Point org(cr.x + (cr.width - ts.width) / 2,
                          cr.y + (cr.height + ts.height) / 2);
            cv::putText(canvas, labels[r][c], org, cv::FONT_HERSHEY_SIMPLEX, 1.6,
                        waiting ? cv::Scalar(0, 220, 255)
                                : (hot ? cv::Scalar(0, 255, 0) : cv::Scalar(230, 230, 230)),
                        3, cv::LINE_AA);
            if (waiting) {
                char blinkTip[32];
                snprintf(blinkTip, sizeof(blinkTip), "BLINK %.1fs", g.pendingRemainMs / 1000.0);
                cv::putText(canvas, blinkTip, cv::Point(cr.x + 8, cr.y + cr.height - 10),
                            cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(255, 220, 0), 2, cv::LINE_AA);
            }
        }
    }
    return picked;
}

// 控制模式显示名 / 循环切换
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

// 在摄像头上画检测框、视线十字，以及头/眼/融合三个方向向量
// （向量从脸框中心出发：绿=眼睛，橙=头部，品红=融合结果）
static void drawOverlay(cv::Mat& frame, const TrackResult& tr)
{
    if (!tr.faceFound) {
        cv::putText(frame, "No face", cv::Point(10, 30),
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
    // 调试信息：期望 eyes=2 pupil=2，不足时说明眼睛没检到/瞳孔没找到
    cv::putText(frame, "eyes=" + std::to_string(tr.eyes.size()) +
                       "  pupil=" + std::to_string(pupils),
                cv::Point(10, 58), cv::FONT_HERSHEY_SIMPLEX, 0.6,
                pupils >= 2 ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255), 2);

    // 头 / 眼 / 融合 三个方向向量（脸框中心为原点）
    cv::Point fc(tr.faceBox.x + tr.faceBox.width / 2,
                 tr.faceBox.y + tr.faceBox.height / 2);
    auto arrow = [&](const cv::Point2f& g, const cv::Scalar& c, int thick) {
        cv::Point tip = fc + cv::Point((int)(g.x * 0.45f * tr.faceBox.width),
                                       (int)(g.y * 0.45f * tr.faceBox.height));
        cv::line(frame, fc, tip, c, thick, cv::LINE_AA);
        cv::circle(frame, tip, 4, c, cv::FILLED);
    };
    arrow(tr.gazeEye,  cv::Scalar(0, 255, 0), 2);     // 绿：眼睛
    arrow(tr.gazeHead, cv::Scalar(0, 165, 255), 2);   // 橙：头部
    arrow(tr.gaze,     cv::Scalar(255, 0, 255), 1);   // 品红：融合

    // 用一个小十字显示当前控制量（画在画面中心附近）
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

// 标定状态简称（用于调试行）
static const char* calibStateName(const GazeTracker& t)
{
    if (t.hasEyeCalibration() && t.hasHeadCalibration()) return "EYE+HEAD";
    if (t.hasEyeCalibration()) return "EYE";
    if (t.hasHeadCalibration()) return "HEAD";
    return "AUTO";
}

// 标定覆盖层：目标格、注视圆点、采集进度与提示
static void drawCalibration(cv::Mat& canvas, const GridUI& grid, const GazeTracker& t)
{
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

    cv::putText(canvas, msg, cv::Point(10, canvas.rows - 40),
                cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 255), 2, cv::LINE_AA);
    cv::putText(canvas, "ESC = cancel calibration", cv::Point(10, canvas.rows - 12),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(220, 220, 220), 1, cv::LINE_AA);
}

// 语音提示：每一步的注视方向；中文优先，无中文语音时说英文
static void speakCalibStep(VoiceGuide& voice, const GazeTracker& t)
{
    int step = t.calibStep() + 1;
    if (!t.calibHeadPhase()) {
        switch (step) {
        case 1: voice.say(L"眼动标定，第一点。请保持头部不动，注视屏幕中央的圆点。",
                          L"Eye calibration, point one. Keep your head still and look at the center dot."); break;
        case 2: voice.say(L"第二点，请向左看。", L"Point two, look left."); break;
        case 3: voice.say(L"第三点，请向右看。", L"Point three, look right."); break;
        case 4: voice.say(L"第四点，请向上看。", L"Point four, look up."); break;
        case 5: voice.say(L"第五点，请向下看。", L"Point five, look down."); break;
        default: break;
        }
    } else {
        switch (step) {
        case 1: voice.say(L"眼动标定完成。现在做头部标定，请用头部跟随圆点，眼睛继续看着圆点。第一点，回到中央。",
                          L"Eye calibration complete. Head calibration: follow the dot with your head. Point one, back to the center."); break;
        case 2: voice.say(L"第二点，头部向左转。", L"Point two, turn your head left."); break;
        case 3: voice.say(L"第三点，头部向右转。", L"Point three, turn your head right."); break;
        case 4: voice.say(L"第四点，头向上抬。", L"Point four, tilt your head up."); break;
        case 5: voice.say(L"第五点，头向下低。", L"Point five, tilt your head down."); break;
        default: break;
        }
    }
}

// 找级联分类器目录：优先程序目录 data/haarcascades，其次环境变量 OPENCV_DIR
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
    const char* opencvDir = getenv("OPENCV_DIR");
    if (opencvDir)
        return std::string(opencvDir) + "/etc/haarcascades";
    return "";
}

// 没指定 --camera 时，逐个试摄像头，挑第一个"画面不黑"的
// （笔记本 0 号常是红外/虚拟摄像头，取到的帧接近全黑）
static int autoPickCamera()
{
    for (int i = 0; i < 4; i++) {
        cv::VideoCapture c(i);
        if (!c.isOpened()) continue;
        cv::Mat f;
        for (int k = 0; k < 10; k++) c >> f;   // 丢掉前几帧再判断
        if (f.empty()) continue;
        cv::Scalar m = cv::mean(f);
        double avg = (m[0] + m[1] + m[2]) / 3.0;
        std::cout << "[INFO] camera " << i << " mean=" << avg
                  << (avg > 30 ? "  <- use" : "  (dark, skip)") << "\n";
        if (avg > 30) return i;
    }
    std::cout << "[WARN] no bright camera found, fallback to 0\n";
    return 0;
}

int main(int argc, char** argv)
{
    int camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    int maxFrames = 0;          // 0 = 不限制；便于离线视频快速验证
    bool autoCalib = false;     // --calibrate：启动即进入引导式标定
    bool loopVideo = false;     // --loop：循环播放视频，便于无摄像头验证标定
    bool noGui = false;         // --no-gui：不创建窗口/不渲染（CI 冒烟测试、纯算法验证用）
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc)      { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc)  { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--calibrate")              { autoCalib = true; }
        else if (a == "--loop")                   { loopVideo = true; }
        else if (a == "--no-gui")                 { noGui = true; }
    }

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades. Put xml files under data/haarcascades\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    // 引导式标定：优先加载已有标定文件，没有则使用自动量程
    std::string calibPath = "data/calibration.yml";
    bool calibLoaded = false;
    const char* calibCandidates[] = {
        "data/calibration.yml",
        "../data/calibration.yml",
        "../../data/calibration.yml",
    };
    for (auto p : calibCandidates) {
        std::ifstream f(p);
        if (!f.good()) continue;   // 先判断文件是否存在，避免 OpenCV 刷一堆打开失败日志
        if (tracker.loadCalibration(p)) { calibPath = p; calibLoaded = true; break; }
    }
    if (calibLoaded) {
        const CalibData& cd = tracker.calibration();
        std::cout << "[CALIB] loaded " << calibPath
                  << " (eye=" << (cd.eyeValid ? "on" : "off")
                  << ", head=" << (cd.headValid ? "on" : "off") << ")\n";
    } else {
        std::cout << "[CALIB] no calibration.yml yet; using auto-range. Press K to calibrate.\n";
    }

    // ---------- 任务1：摄像头采集 ----------
    cv::VideoCapture cap;
    if (!videoPath.empty()) {
        cap.open(videoPath);
    } else {
        if (!camSpecified) camIndex = autoPickCamera();   // 自动挑正常摄像头
        cap.open(camIndex);
    }
    if (!cap.isOpened()) {
        std::cerr << "[ERROR] cannot open camera/video. Try: --camera 1  or  --video test.mp4\n";
        return 1;
    }
    std::cout << "[INFO] using " << (videoPath.empty() ? "camera " : "video ")
              << (videoPath.empty() ? std::to_string(camIndex) : videoPath) << "\n";

    const std::string winMain = "EyeGazePassword";
    if (!noGui) {
        cv::namedWindow(winMain, cv::WINDOW_AUTOSIZE);
#ifdef _WIN32
        installMenu(winMain);   // 挂菜单栏：文件/模式/帮助
#endif
    }

    // 语音指导：延迟到首帧检测完成后再初始化，避免影响 OpenCV 并行后端
    VoiceGuide voice;
    bool voiceInited = false;

    if (autoCalib) {
        tracker.startCalibration();
        std::cout << "[CALIB] auto-start via --calibrate\n";
    }

    GridUI grid;
    PasswordGate gate;

    // 错误次数锁定：连续输错 3 次锁定 30 秒，期间禁止任何密码输入（含重设）
    const int kMaxFail = 3;
    const int kLockSeconds = 30;
    int failCount = 0;
    std::chrono::steady_clock::time_point lockUntil = std::chrono::steady_clock::now();
    auto isLocked = [&]() { return std::chrono::steady_clock::now() < lockUntil; };

    // 密码界面子流程：ENTER=输入验证 / SET_FIRST=设置第1遍 / SET_CONFIRM=确认第2遍
    enum PwdSub { PWD_ENTER = 0, PWD_SET_FIRST = 1, PWD_SET_CONFIRM = 2 };
    PwdSub pwdSub = PWD_ENTER;
    std::string setupFirst;   // 设置时第 1 遍输入，用于和第 2 遍比对
    std::string setupBuf;     // 设置流程当前正在输入的一遍
    // 密码文件与标定文件同目录，避免工作目录差异导致找不到
    const std::string pwdPath = calibPath.substr(0, calibPath.find_last_of("/\\") + 1) + "password.txt";

    // 启动行为：有已保存密码就直接进输入界面，否则先进入“设置新密码”流程
    bool passwordMode = true;
    {
        std::ifstream pf(pwdPath.c_str());
        std::string saved;
        if (pf.good() && std::getline(pf, saved)) {
            while (!saved.empty() && (saved.back() == '\r' || saved.back() == '\n'))
                saved.pop_back();   // 去掉 Windows 文本模式写入的 \r
        }
        if (saved.size() == (size_t)PasswordGate::kLen) {
            gate.setPassword(saved);
            pwdSub = PWD_ENTER;
            std::cout << "[PWD] loaded saved password from " << pwdPath << "\n";
        } else {
            pwdSub = PWD_SET_FIRST;
            std::cout << "[PWD] no saved password; SET a new 4-digit PIN with KEYBOARD\n";
        }
    }

    int calibCooldown = 0;   // 标定结束后短暂禁止选格，避免残留视线误选
    int calibToast = 0;      // “标定完成”提示持续时间（帧）

    // 向当前密码流程输入一位数字。
    // fromGaze=true 表示眼控选中，false 表示键盘输入。
    // 规则：设置阶段只接受键盘（手动），验证阶段只接受眼控。
    auto feedDigit = [&](char d, bool fromGaze) {
        if (pwdSub == PWD_ENTER) {
            if (!fromGaze) {   // 验证阶段不收键盘输入
                std::cout << "[KEY] ignored (验证阶段请用眼控输入)\n";
                return;
            }
            if (isLocked()) {
                std::cout << "[PWD] ignored (locked)\n";
                return;
            }
            gate.inputDigit(d);
            std::cout << "[GAZE-KEY] " << d << "  password=" << gate.entered() << "\n";
            if (gate.state() == 1) {
                failCount = 0;
                std::cout << "[PWD] ACCESS GRANTED\n";
                voice.say(L"密码正确，验证通过。", L"Access granted.");
            } else if (gate.state() == 2) {
                ++failCount;
                std::cout << "[PWD] WRONG PASSWORD (" << failCount << "/" << kMaxFail << ")\n";
                if (failCount >= kMaxFail) {
                    lockUntil = std::chrono::steady_clock::now() +
                                std::chrono::seconds(kLockSeconds);
                    gate.clear();
                    grid.pending = 0;
                    std::cout << "[PWD] LOCKED for " << kLockSeconds << " seconds\n" << std::flush;
                    voice.say(L"密码连续输错三次，系统已锁定三十秒。",
                              L"Three failed attempts. System locked for thirty seconds.");
#ifdef _WIN32
                    MessageBoxW(NULL,
                        L"密码连续输错 3 次，系统已锁定 30 秒！\n\n"
                        L"请等待锁定倒计时结束后，再用眼控重新输入密码。",
                        L"密码错误次数过多 - 系统锁定", MB_OK | MB_ICONWARNING);
#endif
                } else {
                    voice.say(L"密码错误，请按 R 键重新输入。",
                              L"Wrong password. Press R to try again.");
                }
            }
            return;
        }
        // 设置密码流程：只接受键盘（手动输入），眼控选中不参与设置
        if (fromGaze) {
            std::cout << "[GAZE] ignored (设置阶段请用键盘手动输入)\n";
            return;
        }
        // 两遍都先用独立缓冲收集，满 4 位再判定
        if (setupBuf.size() < (size_t)PasswordGate::kLen) setupBuf.push_back(d);
        if (setupBuf.size() < (size_t)PasswordGate::kLen) return;   // 还没输满 4 位

        if (pwdSub == PWD_SET_FIRST) {
            setupFirst = setupBuf;
            setupBuf.clear();
            pwdSub = PWD_SET_CONFIRM;
            std::cout << "[SET] first PIN=" << setupFirst << "; please CONFIRM with KEYBOARD (enter again)\n";
            voice.say(L"请用键盘再输入一次刚才的密码以确认。", L"Please type the same PIN again with the keyboard to confirm.");
        } else {  // PWD_SET_CONFIRM
            if (setupBuf == setupFirst) {
                gate.setPassword(setupBuf);   // 写入内存密码
                {   // 落盘保存，下次启动直接沿用
                    std::ofstream pf(pwdPath.c_str());
                    if (pf.good()) { pf << setupBuf << "\n"; std::cout << "[SET] saved to " << pwdPath << "\n"; }
                    else std::cout << "[SET] WARNING: cannot save " << pwdPath << "\n";
                }
                setupBuf.clear();
                setupFirst.clear();
                gate.clear();
                grid.pending = 0;
                failCount = 0;
                pwdSub = PWD_ENTER;           // 设置完成 → 跳转到输入密码界面
                passwordMode = true;
                std::cout << "[SET] password changed; jump to PASSWORD entry (use EYE GAZE + BLINK)\n";
                voice.say(L"密码设置成功，现在请用眼睛注视数字并眨眼确认。", L"Password set. Now look at the digits and blink to confirm.");
            } else {
                std::cout << "[SET] mismatch (" << setupFirst << " vs " << setupBuf
                          << "); restart from first entry\n";
                setupBuf.clear();
                setupFirst.clear();
                pwdSub = PWD_SET_FIRST;
                voice.say(L"两次输入不一致，请重新设置。", L"PINs do not match. Please set again.");
            }
        }
    };

    cv::Mat frame;
    int frameNo = 0;
    while (true) {
        cap >> frame;
        if (frame.empty()) {
            if (loopVideo && !videoPath.empty()) {   // 离线验证：视频循环播放
                cap.open(videoPath);
                if (!cap.isOpened()) break;
                continue;
            }
            break;
        }
        if (maxFrames > 0 && frameNo >= maxFrames) break;
        ++frameNo;
        cv::flip(frame, frame, 1); // 镜像，符合照镜子习惯

        TrackResult tr = tracker.process(frame);

        // 首帧检测已完成（OpenCV 并行后端已初始化），此时再初始化 SAPI
        // （--no-gui 的 CI 冒烟测试不初始化语音，避免无人值守时播报）
        if (!noGui && !voiceInited) {
            voiceInited = true;
            bool voiceOk = voice.init();
            if (voiceOk) {
                std::cout << "[VOICE] SAPI ready (" << (voice.chineseVoice() ? "Chinese" : "English fallback")
                          << "); V toggles voice\n" << std::flush;
                if (!autoCalib && voice.enabled())
                    voice.say(L"语音指导已就绪。按 K 开始标定。", L"Voice guide ready. Press K to calibrate.");
            } else {
                std::cout << "[VOICE] SAPI unavailable; voice guide disabled\n" << std::flush;
            }
        }

        // 标定完成：打印中心/量程并落盘
        if (tracker.consumeCalibFinished()) {
            const CalibData& cd = tracker.calibration();
            std::cout << "[CALIB] finished: eye "
                      << (tracker.calibLastEyeOk() ? "OK" : "failed/kept")
                      << ", head " << (tracker.calibLastHeadOk() ? "OK" : "failed/kept") << "\n";
            if (cd.eyeValid) {
                std::cout << "  eye  center=(" << cd.eyeCenter.x << ", " << cd.eyeCenter.y
                          << ") scale=(" << cd.eyeScale.x << ", " << cd.eyeScale.y << ")\n";
            }
            if (cd.headValid) {
                std::cout << "  head center=(" << cd.headCenter.x << ", " << cd.headCenter.y
                          << ") scale=(" << cd.headScale.x << ", " << cd.headScale.y << ")\n";
            }
            if (tracker.calibrationValid()) {
                if (tracker.saveCalibration(calibPath))
                    std::cout << "[CALIB] saved " << calibPath << "\n";
                else
                    std::cout << "[CALIB] WARNING: cannot save " << calibPath << "\n";
            } else {
                std::cout << "[CALIB] no valid calibration; still using auto-range\n";
            }
            std::cout.flush();

            if (tracker.calibLastEyeOk() && tracker.calibLastHeadOk())
                voice.say(L"标定完成，眼动和头部标定均成功。请回到正前方。",
                          L"Calibration complete. Eye and head succeeded. Please return to the center.");
            else if (tracker.calibLastEyeOk())
                voice.say(L"标定完成，眼动成功，头部未成功。可以按 K 重做。",
                          L"Calibration complete. Eye succeeded, head failed. Press K to retry.");
            else if (tracker.calibLastHeadOk())
                voice.say(L"标定完成，头部成功，眼动未成功。可以按 K 重做。",
                          L"Calibration complete. Head succeeded, eye failed. Press K to retry.");
            else
                voice.say(L"标定失败，请调整坐姿和光线后按 K 重试。",
                          L"Calibration failed. Adjust your position and lighting, then press K to retry.");

            calibCooldown = 40;
            calibToast = 75;
        }

        // 标定分步日志：方便无界面/远程调试时确认当前阶段
        static int lastCalibStepKey = -1;
        if (tracker.isCalibrating()) {
            int k = (tracker.calibHeadPhase() ? 100 : 0) + tracker.calibStep();
            if (k != lastCalibStepKey) {
                lastCalibStepKey = k;
                std::cout << "[CALIB] " << (tracker.calibHeadPhase() ? "HEAD " : "EYE ")
                          << (tracker.calibStep() + 1) << "/" << tracker.calibTotal()
                          << (tracker.calibPreparing() ? "  (get ready)" : "") << "\n"
                          << std::flush;
                speakCalibStep(voice, tracker);
            }
        } else {
            lastCalibStepKey = -1;
        }

        drawOverlay(frame, tr);

        // 单栏布局：九宫格半透明覆盖在视频正中央（底部留状态栏）
        cv::Mat canvas = frame.clone();
        int barH = 56;
        int gs = std::min(canvas.cols, canvas.rows - barH) * 85 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2,
                                  (canvas.rows - barH - gs) / 2, gs, gs));

        if (calibCooldown > 0) --calibCooldown;

        // 错误锁定状态与解锁边界
        bool locked = isLocked();
        static bool wasLocked = false;
        if (locked && !wasLocked) grid.pending = 0;
        if (!locked && wasLocked) {
            failCount = 0;
            gate.clear();
            grid.pending = 0;
            std::cout << "[PWD] unlocked; please enter PIN with eye gaze + blink\n";
            voice.say(L"锁定已解除，请重新用眼控输入密码。", L"Lock released. Please enter your PIN again.");
        }
        wasLocked = locked;

        int curR = -1, curC = -1;
        // 标定中/冷却期/锁定期不选格；没脸时不选格，避免视线归零后自动"选 5"
        // 设置密码阶段禁用眼控选格：设置请用键盘手动输入，验证才用眼控
        bool aiming = !tracker.isCalibrating() && calibCooldown <= 0 && !locked
                   && tr.faceFound && pwdSub == PWD_ENTER
                   && gazeToCell(tr.gaze, curR, curC);
        // 简单防抖：连续 3 帧落在同一格才算数
        static int lastR = -1, lastC = -1, same = 0;
        if (aiming && curR == lastR && curC == lastC) same++;
        else { same = 0; lastR = curR; lastC = curC; }
        bool stable = aiming && same >= 3;

        // 调试：眼/头/融合三路数值。head 长期为 0 说明没检到脸或转角项被关掉；
        // ctl 长期在 (-0.15,0.15) 说明还停在待机区，要往格子方向看（或动动头）
        {
            char dbg[160];
            snprintf(dbg, sizeof(dbg), "eye=(%.2f,%.2f)  head=(%.2f,%.2f)  ctl=(%.2f,%.2f)%s",
                     tr.gazeEye.x, tr.gazeEye.y, tr.gazeHead.x, tr.gazeHead.y,
                     tr.gaze.x, tr.gaze.y, stable ? "  aiming" : "");
            cv::putText(canvas, dbg, cv::Point(10, 84),
                        cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);
            snprintf(dbg, sizeof(dbg), "cell=(%d,%d)  Ctrl:%s  KF:%s  pose:%s  eye:%s dark=%.2f%s",
                     curR, curC, ctrlName(tracker.controlMode()),
                     tracker.kalmanEnabled() ? "on" : "off",
                     tracker.poseEnabled() ? (tr.poseFresh ? "on" : "hold") : "off",
                     tr.eyeClosed ? "CLOSED" : "open", tr.eyeDarkRatio,
                     tr.blink ? "  BLINK!" : "");
            cv::putText(canvas, dbg, cv::Point(10, 106),
                        cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);

            // 原始值与标定状态：调眼/头标定时看这一行
            snprintf(dbg, sizeof(dbg), "rawEye=(%.2f,%.2f) rawHead=(%.2f,%.2f) calib=%s voice=%s%s",
                     tr.rawEye.x, tr.rawEye.y, tr.rawHead.x, tr.rawHead.y,
                     calibStateName(tracker), voice.enabled() ? "ON" : "OFF",
                     tracker.isCalibrating() ? "  CALIBRATING" : "");
            cv::putText(canvas, dbg, cv::Point(10, 128),
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            const CalibData& cd = tracker.calibration();
            if (cd.eyeValid || cd.headValid) {
                snprintf(dbg, sizeof(dbg), "eScale=(%.2f,%.2f)  hScale=(%.2f,%.2f)",
                         cd.eyeScale.x, cd.eyeScale.y, cd.headScale.x, cd.headScale.y);
                cv::putText(canvas, dbg, cv::Point(10, 148),
                            cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            }
        }

        int picked = drawGrid(canvas, grid, curR, curC, stable,
                              tr.blink && !locked && !tracker.isCalibrating());
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);

        // ---------- 任务5：密码输入 ----------
        // 宫格数字 1~9 对应密码按键；演示密码为 1234
        if (picked > 0 && !tracker.isCalibrating()) {
            if (passwordMode) {
                feedDigit((char)('0' + picked), true);   // 眼控输入（仅验证阶段生效）
            } else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        // 锁定期间在画面中央叠加醒目提示（同时有 Win32 弹窗和状态栏倒计时）
        if (locked) {
            int remain = (int)std::chrono::duration_cast<std::chrono::seconds>(
                lockUntil - std::chrono::steady_clock::now()).count();
            if (remain < 0) remain = 0;
            cv::Rect box(canvas.cols / 2 - 230, canvas.rows / 2 - 60, 460, 120);
            cv::rectangle(canvas, box, cv::Scalar(0, 0, 200), cv::FILLED);
            cv::rectangle(canvas, box, cv::Scalar(0, 120, 255), 3);
            cv::putText(canvas, "SYSTEM LOCKED", cv::Point(box.x + 50, box.y + 45),
                        cv::FONT_HERSHEY_SIMPLEX, 1.2, cv::Scalar(255, 255, 255), 2);
            cv::putText(canvas, "Wrong PIN x3 - wait " + std::to_string(remain) + "s",
                        cv::Point(box.x + 55, box.y + 90),
                        cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 255), 2);
        }

        // 底部状态栏（标定中由 drawCalibration 负责提示）
        if (!tracker.isCalibrating()) {
            if (calibToast > 0 && !locked) {
                cv::putText(canvas, "CALIBRATION FINISHED - see console",
                            cv::Point(10, frame.rows - 40),
                            cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 0), 2);
                --calibToast;
            } else {
                std::string status;
                cv::Scalar statusColor(255, 255, 255);
                if (locked) {
                    int remain = (int)std::chrono::duration_cast<std::chrono::seconds>(
                        lockUntil - std::chrono::steady_clock::now()).count();
                    if (remain < 0) remain = 0;
                    status = "LOCKED (" + std::to_string(remain) + "s left) - " +
                             std::to_string(kMaxFail) + " wrong attempts";
                    statusColor = cv::Scalar(0, 100, 255);
                } else if (grid.pending > 0) {
                    char pendTip[96];
                    snprintf(pendTip, sizeof(pendTip), "BLINK TO CONFIRM %d  (%.1fs left)%s",
                             grid.pending, grid.pendingRemainMs / 1000.0,
                             tr.eyeClosed ? "  ... eyes CLOSED!" : "  (close & open)");
                    status = pendTip;
                    statusColor = cv::Scalar(0, 220, 255);
                } else if (pwdSub == PWD_SET_FIRST)
                    status = "SET PASSWORD (KEYBOARD): type 4 digits (1/2)";
                else if (pwdSub == PWD_SET_CONFIRM)
                    status = "CONFIRM PASSWORD (KEYBOARD): type 4 digits (2/2)";
                else if (passwordMode) {
                    status = "Mode: PASSWORD - gaze a digit, then BLINK to confirm";
                    if (gate.state() == 1) { status += "  >> ACCESS GRANTED"; statusColor = cv::Scalar(0, 255, 0); }
                    if (gate.state() == 2) { status += "  >> WRONG PASSWORD (" +
                                             std::to_string(failCount) + "/" + std::to_string(kMaxFail) + ") - press R";
                                             statusColor = cv::Scalar(0, 100, 255); }
                } else
                    status = "Mode: GAZE DEMO";
                cv::putText(canvas, status, cv::Point(10, frame.rows - 40),
                            cv::FONT_HERSHEY_SIMPLEX, 0.7, statusColor, 2);

                // 已输入的数字用 * 显示；设置阶段显示 setupBuf，输入阶段显示 gate
                const std::string& shown = (pwdSub == PWD_ENTER) ? gate.entered() : setupBuf;
                std::string mask(shown.size(), '*');
                mask += std::string(PasswordGate::kLen - shown.size(), '_');
                cv::putText(canvas, "PIN: " + mask, cv::Point(10, frame.rows - 12),
                            cv::FONT_HERSHEY_SIMPLEX, 0.9, cv::Scalar(0, 255, 255), 2);
            }
        }

        int key = -1;
        if (!noGui) {
            cv::imshow(winMain, canvas);
            key = cv::waitKey(30);
        }

        auto toggleVoice = [&]() {
            voice.toggle();
            std::cout << "[VOICE] " << (voice.enabled() ? "ON" : "OFF") << "\n";
            if (voice.enabled())
                voice.say(L"语音指导已开启。", L"Voice guide on.");
        };

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (locked) {
            g_menuCmd = 0;   // 锁定期禁止所有菜单操作，防止通过"设置新密码"绕过锁定
        } else {
            if (g_menuCmd == 7) { toggleVoice(); g_menuCmd = 0; }
            if (g_menuCmd == 5) {                                // 开始引导式标定
                if (!tracker.isCalibrating()) {
                    tracker.startCalibration();
                    std::cout << "[CALIB] started: 5 eye points, then 5 head points\n";
                }
                g_menuCmd = 0;
            }
            if (g_menuCmd == 6) {                                // 清除标定
                tracker.clearCalibration();
                std::remove(calibPath.c_str());
                std::cout << "[CALIB] cleared; using auto-range\n";
                voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
                g_menuCmd = 0;
            }
            if (!tracker.isCalibrating()) {
                if (g_menuCmd == 1) { gate.clear(); grid.pending = 0; setupBuf.clear(); setupFirst.clear(); g_menuCmd = 0; }
                if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); grid.pending = 0; g_menuCmd = 0; }
                if (g_menuCmd == 8) {                            // 设置新密码：从第 1 遍开始
                    pwdSub = PWD_SET_FIRST;
                    gate.clear(); grid.pending = 0; setupBuf.clear(); setupFirst.clear();
                    passwordMode = true;
                    std::cout << "[SET] SET NEW PASSWORD (KEYBOARD): type 4 digits (1/2)\n";
                    voice.say(L"请用键盘设置新密码，输入四位数字。", L"Type a new four-digit PIN with the keyboard.");
                    g_menuCmd = 0;
                }
                if (g_menuCmd == 3) {                            // 切换控制模式
                    tracker.setControlMode(nextCtrl(tracker.controlMode()));
                    std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
                    g_menuCmd = 0;
                }
                if (g_menuCmd == 4) {                            // 重取零位/中立位
                    tracker.recenterCalibration();
                    if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                    std::cout << "[CALIB] zero recentered\n";
                    voice.say(L"已重新取零位。", L"Zero position recentered.");
                    g_menuCmd = 0;
                }
                if (g_menuCmd == 9) {                            // 卡尔曼防抖开关
                    tracker.setKalmanEnabled(!tracker.kalmanEnabled());
                    std::cout << "[KF] kalman filter "
                              << (tracker.kalmanEnabled() ? "ON" : "OFF") << "\n";
                    g_menuCmd = 0;
                }
            } else {
                g_menuCmd = 0;   // 标定中忽略其它菜单命令
            }
        }
#endif

        if (locked) {
            // 锁定期只允许退出和静音，屏蔽 R/S/M/数字键，防止绕过锁定
            if (key == 27 || key == 'q' || key == 'Q') break;
            if (key == 'v' || key == 'V') toggleVoice();
        } else if (tracker.isCalibrating()) {
            if (key == 27) {                                     // 标定中 ESC 只取消标定
                tracker.cancelCalibration();
                std::cout << "[CALIB] cancelled\n";
                voice.say(L"已取消标定。", L"Calibration cancelled.");
            }
            if (key == 'v' || key == 'V') toggleVoice();         // 标定中也可静音
            // 标定中忽略其它按键，避免误操作
        } else {
            if (key == 27 || key == 'q' || key == 'Q') break;    // ESC/Q 退出

            if (key == 'k' || key == 'K') {                      // 开始引导式标定
                tracker.startCalibration();
                std::cout << "[CALIB] started: 5 eye points, then 5 head points\n";
                std::cout << "[CALIB] EYE phase: keep head still, look at the dot\n";
            }
            if (key == 'x' || key == 'X') {                      // 清除标定
                tracker.clearCalibration();
                std::remove(calibPath.c_str());
                std::cout << "[CALIB] cleared; using auto-range\n";
                voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
            }
            if (key == 'v' || key == 'V') toggleVoice();         // 语音指导开关
            if (key == 'r' || key == 'R') {                      // 重输/重设
                gate.clear(); grid.pending = 0; setupBuf.clear(); setupFirst.clear();
                pwdSub = (passwordMode && pwdSub != PWD_ENTER) ? PWD_SET_FIRST : PWD_ENTER;
            }
            if (key == 's' || key == 'S') {                      // 设置新密码：从第 1 遍开始
                pwdSub = PWD_SET_FIRST;
                gate.clear(); grid.pending = 0; setupBuf.clear(); setupFirst.clear();
                passwordMode = true;
                std::cout << "[SET] SET NEW PASSWORD (KEYBOARD): type 4 digits (1/2)\n";
                voice.say(L"请用键盘设置新密码，输入四位数字。", L"Type a new four-digit PIN with the keyboard.");
            }
            if (key == 'm' || key == 'M') {                      // 切换 视线/密码 模式
                passwordMode = !passwordMode;
                gate.clear(); grid.pending = 0;
            }
            if (key == 'h' || key == 'H') {                      // 切换控制模式：融合/眼睛/头部
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
            }
            if (key == 'c' || key == 'C') {                      // 重取零位
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
            }
            if (key == 'p' || key == 'P') {                      // 头部转角项开关（调符号用）
                tracker.setPoseEnabled(!tracker.poseEnabled());
                std::cout << "[HEAD] pose term " << (tracker.poseEnabled() ? "ON" : "OFF") << "\n";
            }
            if (key == 'f' || key == 'F') {                      // 卡尔曼防抖开关（对比手感）
                tracker.setKalmanEnabled(!tracker.kalmanEnabled());
                std::cout << "[KF] kalman filter "
                          << (tracker.kalmanEnabled() ? "ON" : "OFF") << "\n";
            }
            // 键盘数字路：仅设置阶段用于手动输入密码（验证阶段请用眼控）
            if (passwordMode && key >= '1' && key <= '9') {
                feedDigit((char)key, false);
            }
        }
    }
    std::cout << "[INFO] processed " << frameNo << " frames\n";
    return 0;
}
