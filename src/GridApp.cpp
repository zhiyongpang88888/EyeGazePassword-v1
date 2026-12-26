// EyeGazePassword - 课设 demo 主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 密码输入
// 按键：ESC或Q退出，R重新输入密码，M切换模式(视线演示/密码输入)
// 菜单：文件-退出；模式-切换/重置；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>
#include "GradientTracker.h"
#include "GazeSelector.h"
#include "GazeCalibrator.h"
#include "GazeAccuracyTest.h"
#include "PasswordGate.h"
#include "GridApp.h"
#include <cstdlib>

using grid::GazeTracker;
using grid::TrackResult;
using grid::EyeInfo;

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
// OpenCV 自带窗口过程不认识菜单命令，所以子类化它：收到 WM_COMMAND 时
// 记下命令码，主循环每帧读取执行（同一 UI 线程，安全）。
static bool g_menuQuit = false;
static int g_menuKey = 0;
static WNDPROC g_origWndProc = nullptr;
static HWND g_mainWindow = nullptr;

enum GridMenuId {
    IDM_EXIT   = 1001,
    IDM_RESET  = 1002,
    IDM_MODE   = 1003,
    IDM_ABOUT  = 1004,
    IDM_CALIBRATE = 1005,
    IDM_MEASURE = 1006,
    IDM_FULLSCREEN = 1007,
    IDM_DIRECTION_CHECK = 1008,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:  g_menuQuit = true; break;
        case IDM_RESET: g_menuKey = 'r';   break;
        case IDM_MODE:  g_menuKey = 'm';   break;
        case IDM_CALIBRATE: g_menuKey = 'c'; break;
        case IDM_MEASURE: g_menuKey = 't'; break;
        case IDM_FULLSCREEN: g_menuKey = 'f'; break;
        case IDM_DIRECTION_CHECK: g_menuKey = 'd'; break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 1 秒即选中，\n"
                L"C 键开始/取消九点标定，\n"
                L"T 键开始/取消测量，D 键开始三方向特征检查，F 键切换全屏。\n"
                L"M 键或菜单切换密码模式，演示密码 1234。",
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
    g_mainWindow = hWnd;

    // 这是快捷键界面。禁用本窗口及其绘图子窗口的输入法组合输入。
    ImmAssociateContext(hWnd, nullptr);
    ImmAssociateContextEx(hWnd, nullptr, IACE_CHILDREN);

    HMENU hBar   = CreateMenu();
    HMENU hFile  = CreatePopupMenu();   // 文件
    HMENU hMode  = CreatePopupMenu();   // 模式
    HMENU hHelp  = CreatePopupMenu();   // 帮助

    AppendMenuW(hFile, MF_STRING, IDM_EXIT,  L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE,  L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码(&R)");
    AppendMenuW(hMode, MF_STRING, IDM_CALIBRATE, L"开始/取消九点标定(&C)");
    AppendMenuW(hMode, MF_STRING, IDM_MEASURE, L"开始/取消九格测量(&T)");
    AppendMenuW(hMode, MF_STRING, IDM_FULLSCREEN, L"切换全屏(&F)");
    AppendMenuW(hMode, MF_STRING, IDM_DIRECTION_CHECK, L"三方向特征检查(&D)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT, L"关于(&A)...");

    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hHelp, L"帮助(&H)");

    SetMenu(hWnd, hBar);
    // 子类化：替换窗口过程，接管菜单命令，其余消息仍交回 OpenCV
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif // _WIN32

static void drawCenteredText(cv::Mat& canvas, const cv::Rect& area,
                             const std::string& text, const cv::Scalar& color)
{
    const int font = cv::FONT_HERSHEY_SIMPLEX;
    const int thickness = std::max(1, area.height / 16);
    int baseline = 0;
    const cv::Size fullSize = cv::getTextSize(text, font, 1.0, thickness, &baseline);
    const double scale = std::min(area.width * 0.92 / fullSize.width,
                                  area.height * 0.72 / (fullSize.height + baseline));
    const cv::Size size = cv::getTextSize(text, font, scale, thickness, &baseline);
    const cv::Point origin(area.x + (area.width - size.width) / 2,
                           area.y + (area.height + size.height - baseline) / 2);
    cv::putText(canvas, text, origin, font, scale, color, thickness, cv::LINE_AA);
}

static void drawProgress(cv::Mat& canvas, const cv::Rect& area, float progress,
                         const cv::Scalar& color)
{
    cv::rectangle(canvas, area, cv::Scalar(65, 65, 65), cv::FILLED);
    const int width = static_cast<int>(area.width * progress);
    if (width > 0)
        cv::rectangle(canvas, cv::Rect(area.x, area.y, width, area.height), color, cv::FILLED);
}

static void drawGrid(cv::Mat& canvas, const cv::Rect& area, const SelectionResult& selection,
                     int expectedCell, bool showCandidate)
{
    const cv::Scalar targetColor(85, 225, 255);
    const int gap = std::max(2, std::min(area.width, area.height) / 100);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            const int cell = r * 3 + c + 1;
            const bool hot = selection.cell == cell;
            const bool target = expectedCell == cell;
            const cv::Rect bounds(area.x + c * area.width / 3 + gap,
                                  area.y + r * area.height / 3 + gap,
                                  (c + 1) * area.width / 3 - c * area.width / 3 - 2 * gap,
                                  (r + 1) * area.height / 3 - r * area.height / 3 - 2 * gap);
            cv::Scalar numberColor(245, 245, 245);
            if (expectedCell != 0) {
                canvas(bounds).setTo(target ? targetColor : cv::Scalar(43, 40, 37));
                numberColor = target ? cv::Scalar(23, 24, 28) : cv::Scalar(145, 145, 145);
                // 测试/标定期间也实时显示"当前算法认为你在看的格子"（绿框 + 进度条）。
                // 可按 G 关闭（有用户反馈：测试时盯着绿框反而会干扰视线）。
                if (showCandidate && hot) {
                    cv::rectangle(canvas, bounds, cv::Scalar(50, 210, 50), 3);
                    if (selection.progress > 0.f)
                        drawProgress(canvas, cv::Rect(bounds.x, bounds.y, bounds.width, gap),
                                     selection.progress, cv::Scalar(50, 210, 50));
                }
            } else {
                cv::Mat roi = canvas(bounds);
                cv::Mat fill(roi.size(), CV_8UC3,
                             hot ? cv::Scalar(35, 110, 35) : cv::Scalar(30, 28, 26));
                cv::addWeighted(fill, 0.52, roi, 0.48, 0, roi);
                cv::rectangle(canvas, bounds, hot ? cv::Scalar(50, 210, 50)
                                                  : cv::Scalar(110, 110, 110), 2);
                if (hot && selection.progress > 0.f) {
                    drawProgress(canvas, cv::Rect(bounds.x, bounds.y, bounds.width, gap),
                                 selection.progress, targetColor);
                }
            }
            const int numberHeight = bounds.height / 2;
            drawCenteredText(canvas,
                cv::Rect(bounds.x, bounds.y + (bounds.height - numberHeight) / 2,
                         bounds.width, numberHeight), std::to_string(cell), numberColor);
        }
    }
}

static void drawDirectionCheck(cv::Mat& canvas, const cv::Rect& area, int target)
{
    const int active = target - 1;
    const int radius = std::max(12, std::min(area.width / 12, area.height / 5));
    const int y = area.y + area.height / 2;
    const char* labels[] = {"LOOK LEFT", "LOOK CENTER", "LOOK RIGHT"};
    for (int i = 0; i < 3; ++i) {
        const int x = area.x + area.width * (2 * i + 1) / 6;
        const cv::Scalar color = i == active ? cv::Scalar(85, 225, 255)
                                              : cv::Scalar(95, 95, 95);
        cv::circle(canvas, cv::Point(x, y), radius, color, i == active ? cv::FILLED : 3,
                   cv::LINE_AA);
        drawCenteredText(canvas, cv::Rect(x - area.width / 6, y + radius + 8,
                                          area.width / 3, std::max(20, radius)),
                         labels[i], cv::Scalar(235, 235, 235));
    }
}

// 在摄像头上画检测框和视线十字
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
    // 用一个小十字显示估计的视线方向（画在画面中心附近）
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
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

static std::string startDiagnostics(std::ofstream& output, const char* stage)
{
    const auto runTime = std::chrono::system_clock::now().time_since_epoch();
    const auto runId = std::chrono::duration_cast<std::chrono::microseconds>(runTime).count();
    const std::string prefix = std::string("data/gaze_") + stage + '_' + std::to_string(runId);
    const std::string path = prefix + "_frames.csv";
    output = std::ofstream(path);
    if (output) {
        output << "elapsed_ms,target_cell,face_found,eye_count,pupil_count,gaze_valid,"
                  "raw_gaze_x,raw_gaze_y,candidate_cell,selector_evaluated,selector_cell,"
                  "dwell_progress,selected_cell,calibration_sample_accepted,stage_progress,"
                  "raw_smooth_x,raw_smooth_y,face_x,face_y,face_w,face_h,"
                  "eyeL_x,eyeL_y,eyeL_w,eyeL_h,eyeL_has_pupil,eyeL_px,eyeL_py,"
                  "eyeR_x,eyeR_y,eyeR_w,eyeR_h,eyeR_has_pupil,eyeR_px,eyeR_py\n";
        output << std::fixed << std::setprecision(6);
        std::cout << "[INFO] gaze frame log: " << path << '\n';
    } else {
        std::cerr << "[WARN] cannot open gaze frame log: " << path << '\n';
    }
    return prefix;
}

static void recordDiagnostics(std::ofstream& output, GazeSelector::Clock::duration elapsed,
                              int targetCell, const TrackResult& tracking, int candidateCell,
                              const SelectionResult& selection, bool selectorEvaluated,
                              bool sampleAccepted, float stageProgress)
{
    if (!output) return;

    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    const auto pupilCount = std::count_if(tracking.eyes.begin(), tracking.eyes.end(),
                                         [](const EyeInfo& eye) { return eye.hasPupil; });
    output << milliseconds.count() << ',' << targetCell << ',' << tracking.faceFound << ','
           << tracking.eyes.size() << ',' << pupilCount << ',' << tracking.gazeValid << ',';
    if (tracking.gazeValid)
        output << tracking.rawGaze.x << ',' << tracking.rawGaze.y;
    else
        output << ',';
    output << ',' << candidateCell << ',' << selectorEvaluated << ',' << selection.cell << ','
           << selection.progress << ',' << (selection.selected ? selection.cell : 0) << ','
           << sampleAccepted << ',' << stageProgress;

    // ---- 追加的绝对坐标诊断列 ----
    // 用来区分"瞳孔本身没动"和"眼框跟着瞳孔跑"：只记归一化后的 raw 值是看不出来的。
    auto fmt = [](float v) {
        std::ostringstream s;
        s << std::fixed << std::setprecision(6) << v;
        return s.str();
    };
    std::vector<std::string> extra;
    auto push = [&](float v) { extra.push_back(fmt(v)); };
    if (tracking.gazeValid) {
        push(tracking.rawGazeSmooth.x);
        push(tracking.rawGazeSmooth.y);
    } else {
        extra.push_back("");
        extra.push_back("");
    }
    if (tracking.faceFound) {
        push((float)tracking.faceBox.x);
        push((float)tracking.faceBox.y);
        push((float)tracking.faceBox.width);
        push((float)tracking.faceBox.height);
    } else {
        for (int i = 0; i < 4; ++i) extra.push_back("");
    }
    const EyeInfo* leftEye = nullptr;
    const EyeInfo* rightEye = nullptr;
    if (tracking.faceFound) {
        const float faceCx = tracking.faceBox.x + tracking.faceBox.width * 0.5f;
        for (const auto& e : tracking.eyes) {
            const float cx = e.box.x + e.box.width * 0.5f;
            if (cx < faceCx) { if (!leftEye) leftEye = &e; }
            else { if (!rightEye) rightEye = &e; }
        }
    }
    auto pushEye = [&](const EyeInfo* e) {
        if (!e) {
            for (int i = 0; i < 7; ++i) extra.push_back("");
            return;
        }
        push((float)e->box.x);
        push((float)e->box.y);
        push((float)e->box.width);
        push((float)e->box.height);
        extra.push_back(e->hasPupil ? "1" : "0");
        if (e->hasPupil) {
            push(e->pupil.x);
            push(e->pupil.y);
        } else {
            extra.push_back("");
            extra.push_back("");
        }
    };
    pushEye(leftEye);
    pushEye(rightEye);
    for (const auto& field : extra) output << ',' << field;
    output << '\n';
}

int runGridApp(int argc, char** argv)
{
    int camIndex = 0;
    bool camSpecified = false;
    // 默认固定用图像右侧那只眼：单眼口径一致，避免左右眼混用带来的基线跳变。
    // 用 --eye left / --eye auto 可切回左侧或左右都参与平均。
    int forcedEye = 1, maxFrames = 0;
    bool six = false, noGui = false, loopVideo = false;
    std::string videoPath;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--six") six = true;
        else if (arg == "--no-gui") noGui = true;
        else if (arg == "--loop") loopVideo = true;
        else if (arg == "--grid") continue;
        else if (arg == "--camera" && i + 1 < argc) {
            camIndex = std::atoi(argv[++i]);
            camSpecified = true;
        } else if (arg == "--video" && i + 1 < argc) videoPath = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) {
            maxFrames = std::atoi(argv[++i]);
            if (maxFrames < 1) return 2;
        } else if (arg == "--eye" && i + 1 < argc) {
            const std::string side = argv[++i];
            if (side == "left") forcedEye = 0;
            else if (side == "right") forcedEye = 1;
            else if (side == "auto") forcedEye = -1;
            else { std::cerr << "[ERROR] --eye left|right|auto\\n"; return 2; }
        } else {
            std::cerr << "[ERROR] Invalid grid option: " << arg << "\\n";
            return 2;
        }
    }

    GazeTracker tracker;
    tracker.setForcedEyeSide(forcedEye);
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades. Put xml files under data/haarcascades\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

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
        cv::namedWindow(winMain, cv::WINDOW_NORMAL);
        cv::resizeWindow(winMain, 800, 520);
#ifdef _WIN32
        installMenu(winMain);   // 挂菜单栏：文件/模式/帮助
#endif

    }
    GazeSelector selector;
    GazeCalibrator calibrator(six);
    GazeAccuracyTest accuracyTest;
    const std::string calibrationPath = six ?
        "data/gaze_six_" + std::string(forcedEye == 0 ? "left" : forcedEye == 1 ? "right" : "auto") + ".txt"
        : "data/gaze_calibration_fixed.txt";
    std::string accuracyPath;
    std::ofstream diagnostics;
    auto diagnosticsStarted = GazeSelector::Clock::now();
    if (calibrator.load(calibrationPath))
        std::cout << "[INFO] gaze calibration loaded from: " << calibrationPath << "\n";
    PasswordGate gate;
    bool passwordMode = false;
    bool calibratedForMeasurement = false;
    auto startTest = [&]() {
        accuracyPath = startDiagnostics(diagnostics, six ? "six_test" : "test") + "_summary.csv";
        diagnosticsStarted = GazeSelector::Clock::now();
        accuracyTest.begin(diagnosticsStarted, six);
        selector.reset();
        passwordMode = false;
        gate.clear();
    };
    // 测试期间是否显示"候选格"绿框。按 G 可切换。
    bool showCandidateBox = true;
    // 测试前自动对中：按 T 后先看中央格约 1 秒，用这段采样的中值与第 5 格标定中心求平移偏移，
    // 再开始测试。解决标定→测试之间的整体平移（实测每次测试可差 5~10 px）。
    bool recentering = false;
    GazeSelector::Clock::time_point recenterStarted{};
    std::vector<cv::Point2f> recenterSamples;
    const std::chrono::milliseconds recenterSettle(300);    // 先留 0.3 s 让眼睛落位
    const std::chrono::milliseconds recenterDuration(1200); // 再采 1.2 s

    bool directionCheck = false;
    int directionTarget = 0;
    auto directionTargetShown = GazeSelector::Clock::now();
    const auto directionSettle = std::chrono::milliseconds(800);
    const auto directionSampleDuration = std::chrono::milliseconds(4000);
#ifdef _WIN32
    bool restoreMaximized = false;
#endif
    std::string sessionMessage;
    cv::Rect lastViewport;
    auto calibrationTargetShown = GazeSelector::Clock::now();
    const auto showTargetBeforeSampling = std::chrono::milliseconds(500);

    cv::Mat frame;
    cv::Mat canvas(720, 960, CV_8UC3, cv::Scalar(28, 24, 22));
    if (!noGui) cv::imshow(winMain, canvas);
    int frameCount = 0;
    while (maxFrames == 0 || frameCount < maxFrames) {
        if (!noGui && cv::getWindowProperty(winMain, cv::WND_PROP_VISIBLE) < 1) break;
        if (!cap.read(frame) || frame.empty()) {
            if (!loopVideo || videoPath.empty() || !cap.set(cv::CAP_PROP_POS_FRAMES, 0)
                || !cap.read(frame) || frame.empty()) break;
        }
        cv::flip(frame, frame, 1);
        TrackResult tr = tracker.process(frame);
        ++frameCount;
        if (noGui) {
            const auto t = GazeSelector::Clock::now();
            if (calibrator.isCalibrated())
                selector.updateCell(tr.gazeValid ? calibrator.mapToCell(tr.rawGazeSmooth) : 0, tr.gazeValid, t);
            else
                selector.update(tr.gaze, tr.gazeValid, t);
            continue;
        }
        const cv::Rect viewport = cv::getWindowImageRect(winMain);
        if (viewport != lastViewport) {
            if (calibrator.isCalibrating() || accuracyTest.isRunning() || directionCheck || recentering) {
                calibrator.cancel();
                accuracyTest = {};
                directionCheck = false;
                recentering = false;
                recenterSamples.clear();
                if (diagnostics.is_open()) diagnostics.close();
                sessionMessage = "Window changed. Restart the interrupted operation.";
                selector.reset();
            }
            calibratedForMeasurement = false;
            lastViewport = viewport;
        }
        canvas.create(std::max(144, viewport.height), std::max(160, viewport.width), CV_8UC3);
        canvas.setTo(cv::Scalar(28, 24, 22));
        const int headerHeight = canvas.rows * 14 / 100;
        const int footerHeight = canvas.rows * 12 / 100;
        const int margin = std::max(2, std::min(canvas.cols, canvas.rows) / 65);
        const int footerTop = canvas.rows - footerHeight;
        const cv::Rect gridArea(margin, headerHeight, canvas.cols - 2 * margin,
                                footerTop - headerHeight);

        const auto now = GazeSelector::Clock::now();

        // ---- 测试前自动对中：采约 1 秒眼睛数据，求中值，与第 5 格标定中心比较后设偏移 ----
        if (recentering) {
            if (tr.gazeValid && now - recenterStarted >= recenterSettle)
                recenterSamples.push_back(tr.rawGazeSmooth);
            if (now - recenterStarted >= recenterSettle + recenterDuration) {
                bool aligned = false;
                if (calibrator.isCalibrated() && recenterSamples.size() >= 5) {
                    std::vector<float> ys;
                    ys.reserve(recenterSamples.size());
                    for (const auto& p : recenterSamples)
                        ys.push_back(p.y);
                    std::sort(ys.begin(), ys.end());
                    const cv::Point2f c5 = calibrator.centerOf(5);
                    // 只修 y：x 是眼框归一化量，实测标定与测试基本一致，
                    // 而对中那一瞬的 x 读数容易受"刚按完 T 眼睛没落位"影响（有一次偏了 0.065，把列推歪了）。
                    const cv::Point2f offset(0.f, ys[ys.size() / 2] - c5.y);
                    calibrator.setOffset(offset);
                    aligned = true;
                    std::cout << "[ALIGN] offset=(0, " << offset.y
                              << ") from " << recenterSamples.size() << " samples\n";
                }
                recentering = false;
                recenterSamples.clear();
                if (aligned) {
                    startTest();
                } else {
                    sessionMessage = "Alignment failed (no gaze). Test not started.";
                }
            }
        }

        SelectionResult selection;
        const bool calibrating = calibrator.isCalibrating();
        const bool measuring = accuracyTest.isRunning();
        if (directionCheck && now - directionTargetShown >= directionSettle + directionSampleDuration) {
            ++directionTarget;
            if (directionTarget > 3) {
                directionCheck = false;
                directionTarget = 0;
                if (diagnostics.is_open()) diagnostics.close();
                sessionMessage = "Three-direction check complete. Review data/gaze_direction_check_*_frames.csv";
            } else {
                directionTargetShown = now;
            }
        }
        int expectedCell = 0;
        int candidateCell = 0;
        bool selectorEvaluated = false;
        const bool showPreview = !calibrating && !measuring && !directionCheck && !recentering;
        bool showProgress = false;
        float progress = 0.f;
        std::string title;
        std::string detail;
        if (recentering) {
            expectedCell = 5;
            title = "ALIGN - LOOK AT THE CENTER CELL";
            detail = tr.gazeValid ? "Hold steady - alignment in progress"
                                  : "Eyes lost - face the camera";
            showProgress = true;
            progress = std::min(1.f, std::max(0.f, static_cast<float>(
                std::chrono::duration<double>(now - recenterStarted).count() /
                std::chrono::duration<double>(recenterSettle + recenterDuration).count())));
        } else if (calibrating) {
            expectedCell = calibrator.targetCell();
            title = std::string(six ? "CAL 1-6 - LOOK AT " : "CALIBRATION - LOOK AT ") + std::to_string(expectedCell);
            detail = tr.gazeValid && sessionMessage.find("Unstable") == 0 ? sessionMessage :
                     tr.gazeValid ? "Keep looking at the yellow number"
                                  : "Eyes lost - face the camera";
            showProgress = true;
            progress = calibrator.progress();
        } else if (measuring) {
            if (accuracyTest.advanceIfExpired(now)) {
                selector.reset();
                if (accuracyTest.isComplete()) {
                    if (diagnostics.is_open()) diagnostics.close();
                    const bool saved = accuracyTest.saveCsv(accuracyPath);
                    sessionMessage = saved ? "Results saved to " + accuracyPath
                                           : "Could not save test results";
                    if (six && saved)
                        sessionMessage = "Hits " + std::to_string(accuracyTest.correctTrialCount()) +
                            "/6   Misses " + std::to_string(accuracyTest.missedTrialCount()) +
                            "   Wrong picks " + std::to_string(accuracyTest.wrongSelectionCount());
                    std::cout << "[TEST] " << sessionMessage << '\n';
                }
            } else {
                candidateCell = tr.gazeValid ? calibrator.mapToCell(tr.rawGazeSmooth) : 0;
                selection = selector.updateCell(candidateCell, tr.gazeValid, now);
                selectorEvaluated = true;
                accuracyTest.record(selection);
            }
            expectedCell = accuracyTest.expectedCell();

            if (expectedCell > 0) {
                title = std::string(six ? "TEST 1-6 - LOOK AT " : "TEST - LOOK AT ") + std::to_string(expectedCell);
                detail = "Keep looking until the yellow target changes";
                showProgress = true;
                progress = accuracyTest.trialProgress(now);
            }
        } else if (directionCheck) {
            const char* directionNames[] = {"LEFT", "CENTER", "RIGHT"};
            title = std::string("FEATURE CHECK ") + std::to_string(directionTarget) +
                    "/3 - LOOK " + directionNames[directionTarget - 1];
            detail = now - directionTargetShown < directionSettle
                ? "Hold your head still. Sampling starts shortly."
                : "Keep your head still and look at the highlighted target.";
            showProgress = true;
            const auto elapsed = now - directionTargetShown - directionSettle;
            progress = std::min(1.f, std::max(0.f, static_cast<float>(
                std::chrono::duration<double>(elapsed).count() /
                std::chrono::duration<double>(directionSampleDuration).count())));
        } else {
            selection = calibrator.isCalibrated()
                ? selector.updateCell(tr.gazeValid ? calibrator.mapToCell(tr.rawGazeSmooth) : 0,
                                      tr.gazeValid, now)
                : selector.update(tr.gaze, tr.gazeValid, now);
        }

        if (showPreview) {
            drawOverlay(frame, tr);
            const double scale = std::min(static_cast<double>(gridArea.width) / frame.cols,
                                          static_cast<double>(gridArea.height) / frame.rows);
            const int width = std::max(1, static_cast<int>(frame.cols * scale));
            const int height = std::max(1, static_cast<int>(frame.rows * scale));
            cv::Mat preview = canvas(cv::Rect(gridArea.x + (gridArea.width - width) / 2,
                                              gridArea.y + (gridArea.height - height) / 2,
                                              width, height));
            cv::resize(frame, preview, preview.size());
        }
        if (directionCheck) drawDirectionCheck(canvas, gridArea, directionTarget);
        else drawGrid(canvas, gridArea, selection, expectedCell, showCandidateBox);

        if (selection.selected && !measuring) {
            const int picked = selection.cell;
            if (passwordMode) {
                gate.inputDigit((char)('0' + picked));
                std::cout << "[KEY] " << picked << "  password=" << gate.entered() << "\n";
            } else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        if (title.empty()) {
            title = accuracyTest.isComplete() ? "TEST COMPLETE" :
                    (passwordMode ? "PASSWORD" : "GAZE DEMO");
            detail = sessionMessage;
            if (passwordMode) {
                std::string mask(gate.entered().size(), '*');
                mask += std::string(PasswordGate::kLen - gate.entered().size(), '_');
                detail = "PIN: " + mask;
                if (gate.state() == 1) detail += "  ACCESS GRANTED";
                if (gate.state() == 2) detail += "  WRONG PASSWORD";
            }
        }

        const cv::Scalar accent(85, 225, 255);
        const cv::Scalar white(245, 245, 245);
        drawCenteredText(canvas, cv::Rect(0, 0, canvas.cols, headerHeight - margin),
                         title, expectedCell > 0 ? accent : white);
        if (showProgress)
            drawProgress(canvas, cv::Rect(margin, headerHeight - margin,
                         canvas.cols - 2 * margin, std::max(1, margin / 2)), progress, accent);
        if (!detail.empty())
            drawCenteredText(canvas, cv::Rect(0, footerTop, canvas.cols, footerHeight / 2), detail, white);
        drawCenteredText(canvas, cv::Rect(0, footerTop + footerHeight / 2, canvas.cols, footerHeight / 2),
                             calibrating ? "C Cancel" : measuring ? "T Cancel" : directionCheck ? "D Cancel" :
                             "F Fullscreen   C Calibrate   T Test   D Direction Check   G Box   M Mode   Q Quit",
                         cv::Scalar(190, 190, 190));

        cv::imshow(winMain, canvas);
        int key = cv::waitKey(30);
        const bool calibrationSampleAccepted = calibrating && tr.gazeValid &&
            now - calibrationTargetShown >= showTargetBeforeSampling;
        const bool directionSampleAccepted = directionCheck && tr.gazeValid &&
            now - directionTargetShown >= directionSettle;
        if ((calibrating || measuring) && expectedCell != 0) {
            recordDiagnostics(diagnostics, now - diagnosticsStarted, expectedCell, tr,
                              candidateCell, selection, selectorEvaluated,
                              calibrationSampleAccepted, progress);
        } else if (directionCheck) {
            recordDiagnostics(diagnostics, now - diagnosticsStarted, directionTarget, tr,
                              0, SelectionResult{}, false, directionSampleAccepted, progress);
        }
        if (calibrationSampleAccepted) {
            if (calibrator.addSample(tr.rawGaze)) {
                if (diagnostics.is_open()) diagnostics.close();
                calibratedForMeasurement = true;
                sessionMessage = calibrator.save(calibrationPath)
                    ? "Calibration complete. Press T to test." :
                      "Calibration ready for this session. Could not save file.";
                selector.reset();
                if (six) {
                    if (sessionMessage.find("Could not save") != std::string::npos)
                        std::cerr << sessionMessage << std::endl;
                    startTest();
                }
            }
            if (calibrator.consumeRejectedCell()) {
                std::ostringstream msg;
                msg << "Unstable (" << std::fixed << std::setprecision(1)
                    << calibrator.lastCellSpreadY() << " px) - hold still, resampling this cell";
                sessionMessage = msg.str();
                calibrationTargetShown = GazeSelector::Clock::now();
            } else if (calibrator.targetCell() != expectedCell) {
                if (calibrator.isCalibrating()) sessionMessage.clear();
                calibrationTargetShown = GazeSelector::Clock::now();
            }
        }

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuKey != 0) {
            key = g_menuKey;
            g_menuKey = 0;
        }
#endif

        if (key == 27 && directionCheck) key = 'd';
        if (key == 27 && calibrator.isCalibrating()) key = 'c';
        if (key == 27 && accuracyTest.isRunning()) key = 't';
        if (key == 27 || key == 'q' || key == 'Q') break;
        if (key == 'f' || key == 'F') {
            const bool fullscreen = cv::getWindowProperty(winMain, cv::WND_PROP_FULLSCREEN)
                                    == cv::WINDOW_FULLSCREEN;
#ifdef _WIN32
            if (!fullscreen) {
                restoreMaximized = g_mainWindow && IsZoomed(g_mainWindow);
                if (restoreMaximized) ShowWindow(g_mainWindow, SW_RESTORE);
            }
#endif
            cv::setWindowProperty(winMain, cv::WND_PROP_FULLSCREEN,
                                  fullscreen ? cv::WINDOW_NORMAL : cv::WINDOW_FULLSCREEN);
#ifdef _WIN32
            if (fullscreen && restoreMaximized) ShowWindow(g_mainWindow, SW_MAXIMIZE);
#endif
        }
        if (key == 'r' || key == 'R') gate.clear();             // 重输
        if ((key == 'c' || key == 'C') && !accuracyTest.isRunning() && !directionCheck) {
            accuracyTest = {};
            recentering = false;
            recenterSamples.clear();
            if (calibrator.isCalibrating()) {
                calibrator.cancel();
                if (diagnostics.is_open()) diagnostics.close();
                sessionMessage = "Calibration canceled. Press C to restart.";
            } else {
                calibrator.begin();
                startDiagnostics(diagnostics, six ? "six_calibration" : "calibration");
                calibrationTargetShown = GazeSelector::Clock::now();
                diagnosticsStarted = calibrationTargetShown;
                sessionMessage.clear();
            }
            calibratedForMeasurement = false;
            selector.reset();
        }
        if ((key == 't' || key == 'T') && !calibrator.isCalibrating() && !directionCheck) {
            if (recentering) {
                recentering = false;
                recenterSamples.clear();
                sessionMessage = "Alignment canceled. Press T to restart.";
                selector.reset();
            } else if (accuracyTest.isRunning()) {
                accuracyTest = {};
                if (diagnostics.is_open()) diagnostics.close();
                sessionMessage = "Test canceled. Press T to restart.";
                selector.reset();
            } else if (six && calibrator.isCalibrated()) {
                startTest();
            } else if (calibratedForMeasurement || calibrator.isCalibrated()) {
                // 先对中（看中央格约 1 秒），再自动开始测试
                recentering = true;
                recenterStarted = GazeSelector::Clock::now();
                recenterSamples.clear();
                selector.reset();
                sessionMessage.clear();
            } else {
                sessionMessage = "No calibration yet. Press C to calibrate first.";
            }
        }
        if (key == 'g' || key == 'G') {                        // 切换测试期间的候选格绿框
            showCandidateBox = !showCandidateBox;
            sessionMessage = showCandidateBox ? "Candidate box ON" : "Candidate box OFF";
        }
        if (key == 'd' || key == 'D') {
            if (directionCheck) {
                directionCheck = false;
                directionTarget = 0;
                if (diagnostics.is_open()) diagnostics.close();
                sessionMessage = "Direction check canceled. Press D to restart.";
            } else if (!calibrator.isCalibrating() && !accuracyTest.isRunning() && !recentering) {
                directionCheck = true;
                directionTarget = 1;
                directionTargetShown = GazeSelector::Clock::now();
                diagnosticsStarted = directionTargetShown;
                startDiagnostics(diagnostics, "direction_check");
                sessionMessage.clear();
            }
        }
        if (key == 'm' || key == 'M') {                         // 切换模式
            passwordMode = !passwordMode;
            gate.clear();
            selector.reset();
        }
        // 键盘数字路：与眼控同一入口，方便对比测试（仅密码模式）
        if (passwordMode && key >= '1' && key <= '9') {
            gate.inputDigit((char)key);
            std::cout << "[KEY-kbd] " << (char)key
                      << "  password=" << gate.entered() << "\n";
        }
    }
    std::cout << "[INFO] processed " << frameCount << " frames\n";
    return frameCount > 0 ? 0 : 1;
}
