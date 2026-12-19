// EyeGazePassword - 课设主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 头+眼融合控制 / 密码输入
// 扩展：9 点眼网格标定（K）、交互防抖（F 切 EMA/One-Euro/Kalman，B 开关眨眼确认）、
//       安卓远程桥（默认 GUI 启动时监听 8765 端口，--no-net 可关闭）
// 按键：ESC或Q退出，R重新输入密码，M切换模式，H切换控制模式(融合/眼睛/头部)，
//       C重置头部中立位，P开关头部转角项，F切换防抖滤波，B开关眨眼确认，V语音开关
// 菜单：文件-退出；模式-切换/重置/控制模式/标定/防抖；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <vector>
#include "GazeTracker.h"
#include "InteractionFilter.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"
#include "NetBridge.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
// OpenCV 自带窗口过程不认识菜单命令，所以子类化它：收到 WM_COMMAND 时
// 记下命令码，主循环每帧读取执行（同一 UI 线程，安全）。
static bool g_menuQuit = false;
static int  g_menuCmd = 0;   // 1=重置密码  2=切换密码模式  3=切换控制模式  4=重置头部中立位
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
    IDM_FILTER   = 1010,
    IDM_BLINK    = 1011,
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
        case IDM_FILTER:   g_menuCmd  = 8;    break;
        case IDM_BLINK:    g_menuCmd  = 9;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 1 秒即选中。\n"
                L"K 键开始引导式标定：先 9 点眼标定（3x3 全格），再 5 点头标定；\n"
                L"眼通道用 9 点网格双线性反查表映射，结果自动保存。\n"
                L"F 键切换防抖滤波：EMA / One-Euro / Kalman；\n"
                L"B 键开关眨眼确认：驻留过半后眨眼立即选中。\n"
                L"C 键重取零位，X 键清除标定回到自动量程，V 键开关语音指导。\n"
                L"默认是「头+眼融合」控制；H 键切换 融合 / 只用眼睛 / 只用头部。\n"
                L"演示密码 1234（M 键或菜单切换密码模式）。",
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
    AppendMenuW(hMode, MF_STRING, IDM_CALIB,    L"开始眼 9 点/头 5 点引导式标定(&K)");
    AppendMenuW(hMode, MF_STRING, IDM_CLEARCAL, L"清除标定，回到自动量程(&X)");
    AppendMenuW(hMode, MF_STRING, IDM_FILTER,   L"切换防抖滤波 EMA/One-Euro/Kalman(&F)");
    AppendMenuW(hMode, MF_STRING, IDM_BLINK,    L"眨眼确认开关(&B)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET,    L"重置密码(&R)");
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
struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;          // 整个宫格区域
};

static void layoutGrid(GridUI& g, const cv::Rect& area)
{
    g.area = area;
    int w = area.width / kGridN, h = area.height / kGridN;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            g.cells[r][c] = cv::Rect(area.x + c * w, area.y + r * h, w, h);
}

// 视线 -> 格子 + 驻留/眨眼防抖统一由 DwellSelector（InteractionFilter.*）负责

// 画宫格（半透明覆盖在视频上）；驻留进度由 DwellSelector 统一维护
static void drawGrid(cv::Mat& canvas, GridUI& g, const DwellSelector& dwell)
{
    static const char* labels[3][3] = { {"1","2","3"}, {"4","5","6"}, {"7","8","9"} };
    const int curR = dwell.currentR();
    const int curC = dwell.currentC();
    const bool aiming = dwell.stable();
    const int* prog = dwell.progressGrid();

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            bool hot = aiming && r == curR && c == curC;
            int pcount = prog[r * 3 + c];

            // 半透明底色：人脸和检测框仍透得出来
            cv::Rect cr = g.cells[r][c];
            cv::Mat roi = canvas(cr);
            cv::Mat lay(roi.size(), CV_8UC3,
                        hot ? cv::Scalar(0, 150, 0) : cv::Scalar(50, 50, 50));
            cv::addWeighted(lay, hot ? 0.55 : 0.40, roi, hot ? 0.45 : 0.60, 0, roi);
            cv::rectangle(canvas, cr, hot ? cv::Scalar(0, 220, 0) : cv::Scalar(90, 90, 90), 2);

            // 凝视进度条
            if (hot && pcount > 0) {
                float p = (float)pcount / (float)dwell.dwellFrames();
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

static GazeSmoother::Mode nextFilter(GazeSmoother::Mode m)
{
    return (GazeSmoother::Mode)(((int)m + 1) % 3);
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
        case 1: voice.say(L"眼动标定，第一点，左上角。请保持头部不动，只看圆点。",
                          L"Eye calibration 1 of 9, top left. Keep your head still and look at the dot."); break;
        case 2: voice.say(L"第二点，正上方。", L"Point two, top center."); break;
        case 3: voice.say(L"第三点，右上角。", L"Point three, top right."); break;
        case 4: voice.say(L"第四点，正左方。", L"Point four, middle left."); break;
        case 5: voice.say(L"第五点，正中。", L"Point five, center."); break;
        case 6: voice.say(L"第六点，正右方。", L"Point six, middle right."); break;
        case 7: voice.say(L"第七点，左下角。", L"Point seven, bottom left."); break;
        case 8: voice.say(L"第八点，正下方。", L"Point eight, bottom center."); break;
        case 9: voice.say(L"第九点，右下角。眼动标定即将完成。", L"Point nine, bottom right."); break;
        default: break;
        }
    } else {
        switch (step) {
        case 1: voice.say(L"眼动标定完成。现在做头部标定，请用头部跟随圆点。第一点，回到中央。",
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

// ---------------- 交互防抖自检（--selftest，不需要摄像头） ----------------
// 用合成视线序列验证 DwellSelector 的关键行为，便于答辩/报告里做可复现的验收。
static int runInteractionSelfTest()
{
    int fails = 0;
    auto check = [&](bool ok, const char* name) {
        std::printf("[SELFTEST] %-28s %s\n", name, ok ? "PASS" : "FAIL");
        if (!ok) ++fails;
    };

    DwellSelector d;
    d.setFilterMode(GazeSmoother::Mode::EMA);   // 自检用确定性最强的 EMA
    d.setDwellFrames(10);
    d.reset();
    auto step = [&](cv::Point2f g, bool face, int pupils, bool allow = true) {
        return d.update(g, face, pupils, allow, 1.0 / 30.0);
    };

    // 1) 稳定驻留后选中右下角（x>0,y>0 -> 行列 2,2 -> 数字 9）
    int picked = 0;
    for (int i = 0; i < 40 && picked == 0; ++i) {
        InteractionOutput o = step(cv::Point2f(0.6f, 0.6f), true, 2);
        picked = o.picked;
    }
    check(picked == 9, "dwell selects cell 9");

    // 2) 迟滞：已在右下列时，x/y 回落到 0.32（>exit 0.28）不应跳回中间列
    d.reset();
    for (int i = 0; i < 5; ++i) step(cv::Point2f(0.6f, 0.6f), true, 2);
    step(cv::Point2f(0.32f, 0.32f), true, 2);
    check(d.currentR() == 2 && d.currentC() == 2, "hysteresis holds side cell");

    // 3) 回落足够多（0.20 < exit 0.28）才回到中间格（5）
    for (int i = 0; i < 5; ++i) step(cv::Point2f(0.20f, 0.20f), true, 2);
    check(d.currentR() == 1 && d.currentC() == 1, "hysteresis returns to center");

    // 4) 离开格子后驻留清零（滤波器有滞后，多喂几帧回到待机区）
    d.reset();
    for (int i = 0; i < 7; ++i) step(cv::Point2f(0.6f, 0.6f), true, 2);
    for (int i = 0; i < 8; ++i) step(cv::Point2f(0.f, 0.f), true, 2);
    check(d.progressAt(2, 2) == 0, "leave cell resets dwell");

    // 5) 眨眼确认：驻留过半后闭眼再睁开，立即选中
    d.reset();
    for (int i = 0; i < 7; ++i) step(cv::Point2f(0.6f, 0.6f), true, 2);
    for (int i = 0; i < 3; ++i) step(cv::Point2f(0.6f, 0.6f), true, 0);  // 闭眼
    InteractionOutput reopen = step(cv::Point2f(0.6f, 0.6f), true, 2);   // 睁眼
    check(reopen.blink && reopen.picked == 9, "blink confirms selection");

    // 6) 丢脸后驻留清零
    d.reset();
    for (int i = 0; i < 6; ++i) step(cv::Point2f(0.6f, 0.6f), true, 2);
    step(cv::Point2f(0.6f, 0.6f), false, 0);
    check(d.currentR() == -1 && d.progressAt(2, 2) == 0, "face lost resets dwell");

    // 7) 标定中禁止选格
    d.reset();
    for (int i = 0; i < 40; ++i) step(cv::Point2f(0.6f, 0.6f), true, 2, false);
    check(d.progressAt(2, 2) == 0, "calibration blocks selection");

    // 8) 9 点网格的 FileStorage 读写格式能完整往返（标定保存/加载的基础）
    {
        std::vector<cv::Point2f> gp;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                gp.push_back(cv::Point2f(-0.4f + 0.4f * c, -0.3f + 0.3f * r));
        const std::string p = "selftest_grid.yml";
        bool ok = false;
        {
            cv::FileStorage fs(p, cv::FileStorage::WRITE);
            if (fs.isOpened()) fs << "eyeGrid" << gp;
        }
        {
            cv::FileStorage fs(p, cv::FileStorage::READ);
            if (fs.isOpened()) {
                std::vector<cv::Point2f> rd;
                fs["eyeGrid"] >> rd;
                ok = rd.size() == gp.size() &&
                     std::fabs(rd[4].x - gp[4].x) < 1e-4f &&
                     std::fabs(rd[4].y - gp[4].y) < 1e-4f;
            }
        }
        std::remove(p.c_str());
        check(ok, "grid yaml roundtrip");
    }

    // 9) 三种滤波输出都应是有限值且在 [-1,1] 内
    {
        const GazeSmoother::Mode modes[3] = {
            GazeSmoother::Mode::EMA, GazeSmoother::Mode::OneEuro, GazeSmoother::Mode::Kalman
        };
        bool ok = true;
        for (int m = 0; m < 3; ++m) {
            GazeSmoother s;
            s.setMode(modes[m]);
            cv::Point2f y(0.f, 0.f);
            for (int i = 0; i < 10; ++i)
                y = s.update(cv::Point2f(0.6f, -0.4f), 1.0 / 30.0);
            if (!std::isfinite(y.x) || !std::isfinite(y.y) ||
                std::fabs(y.x) > 1.f || std::fabs(y.y) > 1.f)
                ok = false;
        }
        check(ok, "filters finite and bounded");
    }

    std::printf("[SELFTEST] %s (%d failure%s)\n",
                fails == 0 ? "ALL PASS" : "FAILED", fails, fails == 1 ? "" : "s");
    return fails == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    int camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    int maxFrames = 0;          // 0 = 不限制；便于离线视频快速验证
    bool autoCalib = false;     // --calibrate：启动即进入引导式标定
    bool loopVideo = false;     // --loop：循环播放视频，便于无摄像头验证标定
    bool noGui = false;         // --no-gui：不创建窗口/不渲染界面（CI 冒烟测试、纯算法验证用）
    bool noNet = false;         // --no-net：关闭安卓远程桥
    int netPort = -1;           // --net <port>：指定端口（0=系统分配）
    bool netSpecified = false;
    std::string filterArg;      // --filter ema|oneeuro|kalman
    bool selfTest = false;      // --selftest：无界面验证交互防抖
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc)      { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc)  { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--calibrate")              { autoCalib = true; }
        else if (a == "--loop")                   { loopVideo = true; }
        else if (a == "--no-gui")                 { noGui = true; }
        else if (a == "--no-net")                 { noNet = true; }
        else if (a == "--net" && i + 1 < argc)    { netPort = std::atoi(argv[++i]); netSpecified = true; }
        else if (a == "--filter" && i + 1 < argc) { filterArg = argv[++i]; }
        else if (a == "--selftest")               { selfTest = true; }
    }

    if (selfTest) return runInteractionSelfTest();

    // 图形界面启动时默认开启手机远程桥；--no-gui 时默认关闭，避免自动化测试占用端口。
    if (noNet) netPort = -1;
    else if (!netSpecified && !noGui) netPort = 8765;

    GazeSmoother::Mode filterMode = GazeSmoother::Mode::OneEuro;
    if (filterArg == "ema") filterMode = GazeSmoother::Mode::EMA;
    else if (filterArg == "kalman") filterMode = GazeSmoother::Mode::Kalman;
    else if (filterArg == "oneeuro" || filterArg == "euro") filterMode = GazeSmoother::Mode::OneEuro;

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades. Put xml files under data/haarcascades\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    // 引导式标定：优先加载已有标定文件，没有则使用自动量程。
    // 标定文件默认放在级联目录的上一级（即 data/calibration.yml），
    // 这样从 VS 的 x64\Debug 工作目录运行也能正确保存。
    std::string dataDir = cascadeDir;
    size_t lastSlash = dataDir.find_last_of("/\\");
    if (lastSlash != std::string::npos) dataDir = dataDir.substr(0, lastSlash);
    std::string calibPath = dataDir + "/calibration.yml";
    bool calibLoaded = false;
    const std::string calibCandidates[] = {
        calibPath,
        "data/calibration.yml",
        "../data/calibration.yml",
        "../../data/calibration.yml",
    };
    for (const auto& p : calibCandidates) {
        std::ifstream f(p);
        if (!f.good()) continue;   // 先判断文件是否存在，避免 OpenCV 刷一堆打开失败日志
        if (tracker.loadCalibration(p)) { calibPath = p; calibLoaded = true; break; }
    }
    if (calibLoaded) {
        const CalibData& cd = tracker.calibration();
        std::cout << "[CALIB] loaded " << calibPath
                  << " (eye=" << (cd.eyeValid ? "on" : "off")
                  << ", head=" << (cd.headValid ? "on" : "off")
                  << ", eyeGrid=" << (cd.eyeGridValid ? "on" : "off") << ")\n";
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

    // 手机远程桥：GUI 默认端口 8765；失败只打印 [NET] 提示，不影响主程序运行
    NetBridge net;
    if (netPort >= 0) net.start(netPort);

    // 语音指导：延迟到首帧检测完成后再初始化，避免影响 OpenCV 并行后端
    VoiceGuide voice;
    bool voiceInited = false;

    if (autoCalib) {
        tracker.startCalibration();
        std::cout << "[CALIB] auto-start via --calibrate\n";
    }

    GridUI grid;
    PasswordGate gate;
    DwellSelector dwellSel;
    dwellSel.setFilterMode(filterMode);
    dwellSel.setDwellFrames(25);   // 约 1 秒（30fps）
    std::cout << "[FILTER] " << GazeSmoother::modeName(dwellSel.filterMode())
              << "  (F to cycle, B toggles blink-confirm)\n";
    bool passwordMode = false;
    int calibCooldown = 0;   // 标定结束后短暂禁止选格，避免残留视线误选
    int calibToast = 0;      // “标定完成”提示持续时间（帧）
    double fpsEst = 0.0;

    int64_t lastTick = cv::getTickCount();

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
        // （--no-gui 的自动化测试不初始化语音，避免无人值守时播报）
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
                          << ") scale=(" << cd.eyeScale.x << ", " << cd.eyeScale.y << ")";
                if (cd.eyeGridValid)
                    std::cout << "  [9-point grid, quality=" << cd.eyeRms << "]";
                std::cout << "\n";
                if (!cd.eyeGridValid)
                    std::cout << "  eye: 9-point grid rejected (noisy/twisted); using linear center/scale\n";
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
            dwellSel.reset();   // 清掉标定期间的驻留进度，避免残留误选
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

        // 用真实帧间隔驱动滤波器（视频播放/不同相机帧率都能自适应）
        int64_t nowTick = cv::getTickCount();
        double rawDt = (double)(nowTick - lastTick) / cv::getTickFrequency();
        lastTick = nowTick;
        double dt = rawDt;
        if (dt <= 0.0 || dt > 0.5) dt = 1.0 / 30.0;
        if (rawDt > 1e-4 && rawDt < 2.0) {
            double instFps = 1.0 / rawDt;
            fpsEst = (fpsEst <= 0.0) ? instFps : fpsEst * 0.9 + instFps * 0.1;
        }

        int pupilCount = 0;
        for (auto& e : tr.eyes) if (e.hasPupil) ++pupilCount;

        // 防抖交互：平滑 + 迟滞 + 稳定门 + 驻留 + 眨眼确认
        bool allowAiming = !tracker.isCalibrating() && calibCooldown <= 0;
        InteractionOutput io = dwellSel.update(tr.gaze, tr.faceFound, pupilCount,
                                               allowAiming, dt);
        int picked = io.picked;
        if (io.blink && picked > 0)
            std::cout << "[BLINK] confirm " << picked << "\n";

        // 调试：眼/头/融合三路数值。head 长期为 0 说明没检到脸或转角项被关掉；
        // ctl 长期在 (-0.15,0.15) 说明还停在待机区，要往格子方向看（或动动头）
        {
            char dbg[200];
            snprintf(dbg, sizeof(dbg),
                     "eye=(%.2f,%.2f)  head=(%.2f,%.2f)  ctl=(%.2f,%.2f) -> (%.2f,%.2f)%s",
                     tr.gazeEye.x, tr.gazeEye.y, tr.gazeHead.x, tr.gazeHead.y,
                     tr.gaze.x, tr.gaze.y, io.gaze.x, io.gaze.y,
                     io.stable ? "  LOCK" : "");
            cv::putText(canvas, dbg, cv::Point(10, 84),
                        cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);
            snprintf(dbg, sizeof(dbg), "cell=(%d,%d)  Ctrl:%s  pose:%s  filt:%s  blink:%s",
                     io.r, io.c, ctrlName(tracker.controlMode()),
                     tracker.poseEnabled() ? (tr.poseFresh ? "on" : "hold") : "off",
                     GazeSmoother::modeName(dwellSel.filterMode()),
                     dwellSel.blinkEnabled() ? (io.blink ? "HIT" : "on") : "off");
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
                if (cd.eyeGridValid)
                    snprintf(dbg, sizeof(dbg), "eScale=(%.2f,%.2f)  hScale=(%.2f,%.2f)  gridRms=%.2f",
                             cd.eyeScale.x, cd.eyeScale.y, cd.headScale.x, cd.headScale.y,
                             cd.eyeRms);
                else
                    snprintf(dbg, sizeof(dbg), "eScale=(%.2f,%.2f)  hScale=(%.2f,%.2f)",
                             cd.eyeScale.x, cd.eyeScale.y, cd.headScale.x, cd.headScale.y);
                cv::putText(canvas, dbg, cv::Point(10, 148),
                            cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            }
        }

        drawGrid(canvas, grid, dwellSel);
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);

        // ---------- 任务5：密码输入 ----------
        // 宫格数字 1~9 对应密码按键；演示密码为 1234
        if (picked > 0 && !tracker.isCalibrating()) {
            if (passwordMode) {
                gate.inputDigit((char)('0' + picked));
                std::cout << "[KEY] " << picked << "  password=" << gate.entered() << "\n";
            } else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        // 底部状态栏（标定中由 drawCalibration 负责提示）
        if (!tracker.isCalibrating()) {
            if (calibToast > 0) {
                cv::putText(canvas, "CALIBRATION FINISHED - see console",
                            cv::Point(10, frame.rows - 40),
                            cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 0), 2);
                --calibToast;
            } else {
                std::string status = passwordMode ? "Mode: PASSWORD (demo pw = 1234)" : "Mode: GAZE DEMO";
                if (gate.state() == 1) status += "  >> ACCESS GRANTED";
                if (gate.state() == 2) status += "  >> WRONG PASSWORD";
                cv::putText(canvas, status, cv::Point(10, frame.rows - 40),
                            cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(255, 255, 255), 2);

                // 已输入的密码用 * 显示
                std::string mask(gate.entered().size(), '*');
                mask += std::string(PasswordGate::kLen - gate.entered().size(), '_');
                cv::putText(canvas, "PIN: " + mask, cv::Point(10, frame.rows - 12),
                            cv::FONT_HERSHEY_SIMPLEX, 0.9, cv::Scalar(0, 255, 255), 2);
            }
        }

        // 手机端若正在请求画面，则按需把当前画布编码成 JPEG（无人请求时零开销）
        net.serviceFrame(canvas);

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

        auto cycleFilter = [&]() {
            dwellSel.setFilterMode(nextFilter(dwellSel.filterMode()));
            std::cout << "[FILTER] " << GazeSmoother::modeName(dwellSel.filterMode()) << "\n";
        };
        auto toggleBlink = [&]() {
            dwellSel.setBlinkEnabled(!dwellSel.blinkEnabled());
            std::cout << "[BLINK] confirm " << (dwellSel.blinkEnabled() ? "ON" : "OFF") << "\n";
        };

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 7) { toggleVoice(); g_menuCmd = 0; }
        if (g_menuCmd == 5) {                                    // 开始引导式标定
            if (!tracker.isCalibrating()) {
                tracker.startCalibration();
                std::cout << "[CALIB] started: 9 eye points, then 5 head points\n";
            }
            g_menuCmd = 0;
        }
        if (g_menuCmd == 6) {                                    // 清除标定
            tracker.clearCalibration();
            std::remove(calibPath.c_str());
            std::cout << "[CALIB] cleared; using auto-range\n";
            voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
            g_menuCmd = 0;
        }
        if (!tracker.isCalibrating()) {
            if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 3) {                                // 切换控制模式
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
                g_menuCmd = 0;
            }
            if (g_menuCmd == 4) {                                // 重取零位/中立位
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
                g_menuCmd = 0;
            }
            if (g_menuCmd == 8) { cycleFilter(); g_menuCmd = 0; }
            if (g_menuCmd == 9) { toggleBlink(); g_menuCmd = 0; }
        } else {
            g_menuCmd = 0;   // 标定中忽略其它菜单命令
        }
#endif

        if (tracker.isCalibrating()) {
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
                std::cout << "[CALIB] started: 9 eye points, then 5 head points\n";
                std::cout << "[CALIB] EYE phase: keep head still, look at the dot\n";
            }
            if (key == 'x' || key == 'X') {                      // 清除标定
                tracker.clearCalibration();
                std::remove(calibPath.c_str());
                std::cout << "[CALIB] cleared; using auto-range\n";
                voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
            }
            if (key == 'v' || key == 'V') toggleVoice();         // 语音指导开关
            if (key == 'r' || key == 'R') gate.clear();          // 重输
            if (key == 'm' || key == 'M') {                      // 切换 视线/密码 模式
                passwordMode = !passwordMode;
                gate.clear();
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
            if (key == 'f' || key == 'F') cycleFilter();         // 防抖滤波 EMA/One-Euro/Kalman
            if (key == 'b' || key == 'B') toggleBlink();         // 眨眼确认开关
            // 键盘数字路：与眼控同一入口，方便对比测试（仅密码模式）
            if (passwordMode && key >= '1' && key <= '9') {
                gate.inputDigit((char)key);
                std::cout << "[KEY-kbd] " << (char)key
                          << "  password=" << gate.entered() << "\n";
            }
        }

        // ---------- 手机远程指令（由 NetBridge 后台线程入队，主循环统一执行） ----------
        for (const std::string& c : net.takeCommands()) {
            if (c == "mode") {
                passwordMode = !passwordMode;
                gate.clear();
                std::cout << "[NET] mode -> " << (passwordMode ? "PASSWORD" : "GAZE DEMO") << "\n";
            } else if (c == "reset") {
                gate.clear();
                std::cout << "[NET] password reset\n";
            } else if (c == "calib") {
                if (!tracker.isCalibrating()) {
                    tracker.startCalibration();
                    dwellSel.reset();
                    calibToast = 0;
                    std::cout << "[NET] calibration started (9 eye + 5 head)\n";
                }
            } else if (c == "calib_cancel") {
                if (tracker.isCalibrating()) {
                    tracker.cancelCalibration();
                    dwellSel.reset();
                    std::cout << "[NET] calibration cancelled\n";
                }
            } else if (c == "calib_clear") {
                tracker.clearCalibration();
                std::remove(calibPath.c_str());
                dwellSel.reset();
                calibToast = 0;
                std::cout << "[NET] calibration cleared; using auto-range\n";
            } else if (c == "recenter") {
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                dwellSel.reset();
                std::cout << "[NET] zero recentered\n";
            } else if (c == "filter") {
                cycleFilter();
            } else if (c == "blink") {
                toggleBlink();
            } else if (c == "control") {
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[NET] control -> " << ctrlName(tracker.controlMode()) << "\n";
            } else if (c == "voice") {
                toggleVoice();
            } else if (c.size() == 6 && c.compare(0, 5, "digit") == 0 && c[5] >= '1' && c[5] <= '9') {
                char d = c[5];
                if (passwordMode) {
                    gate.inputDigit(d);
                    std::cout << "[KEY-net] " << d << "  password=" << gate.entered() << "\n";
                } else {
                    std::cout << "[NET] digit " << d << " ignored (switch to password mode first)\n";
                }
            }
        }

        // 发布给手机端的状态快照
        if (net.running()) {
            NetStatus ns;
            ns.frameNo = frameNo;
            ns.fps = fpsEst > 0.0 ? fpsEst : 30.0;
            ns.faceFound = tr.faceFound;
            ns.eyes = (int)tr.eyes.size();
            ns.pupils = pupilCount;
            ns.gaze = io.gaze;
            ns.rawCtl = tr.gaze;
            ns.cellR = io.r;
            ns.cellC = io.c;
            ns.stable = io.stable;
            ns.progress = io.progress;
            ns.dwellFrames = dwellSel.dwellFrames();
            ns.passwordMode = passwordMode;
            std::string pinMask(gate.entered().size(), '*');
            pinMask += std::string((size_t)PasswordGate::kLen - gate.entered().size(), '_');
            ns.pinMask = pinMask;
            ns.pwState = gate.state();
            ns.blinkEnabled = dwellSel.blinkEnabled();
            ns.blinkEvent = io.blink;
            ns.filter = GazeSmoother::modeName(dwellSel.filterMode());
            ns.control = ctrlName(tracker.controlMode());
            ns.calibState = calibStateName(tracker);
            ns.calibrating = tracker.isCalibrating();
            ns.calibHeadPhase = tracker.calibHeadPhase();
            ns.calibPreparing = tracker.calibPreparing();
            ns.calibStep = tracker.calibStep();
            ns.calibTotal = tracker.calibTotal();
            ns.calibProgress = tracker.calibProgress();
            const CalibData& cd = tracker.calibration();
            ns.calibRms = cd.eyeRms;
            ns.eyeGridValid = cd.eyeGridValid;
            net.publishStatus(ns);
        }
    }
    std::cout << "[INFO] processed " << frameNo << " frames\n";
    return 0;
}
