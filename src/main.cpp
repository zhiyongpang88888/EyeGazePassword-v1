#define _CRT_SECURE_NO_WARNINGS
#pragma warning(disable: 6294 6269 26495 26439 6201)
#include <opencv2/opencv.hpp>
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 密码输入
// 按键：ESC或Q退出，R重新输入密码，M切换模式(视线演示/密码输入)，C校准视线中心
// 菜单：文件-退出；模式-切换/重置/校准；帮助-关于
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include "GazeTracker.h"
#include "PasswordGate.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
static bool g_menuQuit = false;
static int  g_menuCmd = 0;   // 1=重置密码  2=切换模式  3=校准视线中心
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_CLEAR = 1006,  //新增：清除校准/零点
    IDM_EXIT = 1001,
    IDM_RESET = 1002,
    IDM_MODE = 1003,
    IDM_ABOUT = 1004,
    IDM_CALIB = 1005,   // 新增：校准视线中心
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_CLEAR:g_menuCmd = 4;     break;   //新增
        case IDM_EXIT:  g_menuQuit = true; break;
        case IDM_RESET: g_menuCmd = 1;    break;
        case IDM_MODE:  g_menuCmd = 2;    break;
        case IDM_CALIB: g_menuCmd = 3;    break;   // 新增
        case IDM_ABOUT:
            MessageBoxW(hWnd, L"EyeGazePassword - 注视九宫格数字约1秒即选中，演示密码1234", L"关于", MB_OK);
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

    HMENU hBar = CreateMenu();
    HMENU hFile = CreatePopupMenu();   // 文件
    HMENU hMode = CreatePopupMenu();   // 模式
    HMENU hHelp = CreatePopupMenu();   // 帮助

    AppendMenuW(hFile, MF_STRING, IDM_EXIT, L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE, L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码(&R)");
    AppendMenuW(hMode, MF_STRING, IDM_CALIB, L"校准视线中心(&C)");   // 新增
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT, L"关于(&A)...");
    AppendMenuW(hMode, MF_STRING, IDM_CLEAR, L"清除校准，恢复默认(&X)");//新增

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
static const int kGridN = 3;
struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;          // 整个宫格区域
    int dwellFrames = 25;   // 凝视多少帧算"选中"（约 1 秒）
    int progress[3][3] = {}; // 每格已凝视帧数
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
static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c,
    float dead = 0.20f, float idle = 0.06f)
{
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle) return false;
    c = gaze.x < -dead ? 0 : (gaze.x > dead ? 2 : 1);
    r = gaze.y < -dead ? 0 : (gaze.y > dead ? 2 : 1);
    return true;
}

// 画宫格（半透明覆盖在视频上）；返回本帧"选中"的数字（1~9），0 表示没有
static int drawGrid(cv::Mat& canvas, GridUI& g, int curR, int curC, bool aiming)
{
    static const char* labels[3][3] = { {"1","2","3"}, {"4","5","6"}, {"7","8","9"} };
    int picked = 0;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            bool hot = aiming && r == curR && c == curC;
            if (hot) {
                g.progress[r][c]++;
                if (g.progress[r][c] >= g.dwellFrames) {
                    picked = r * 3 + c + 1;
                    g.progress[r][c] = 0;
                    for (int i = 0; i < 3; i++)
                        for (int j = 0; j < 3; j++) g.progress[i][j] = 0;
                }
            }
            else {
                g.progress[r][c] = 0;
            }

            // 半透明底色：人脸和检测框仍透得出来
            cv::Rect cr = g.cells[r][c];
            cv::Mat roi = canvas(cr);
            cv::Mat lay(roi.size(), CV_8UC3,
                hot ? cv::Scalar(0, 150, 0) : cv::Scalar(50, 50, 50));
            cv::addWeighted(lay, hot ? 0.55 : 0.40, roi, hot ? 0.45 : 0.60, 0, roi);
            cv::rectangle(canvas, cr, hot ? cv::Scalar(0, 220, 0) : cv::Scalar(90, 90, 90), 2);

            // 凝视进度条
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

// 在摄像头上画检测框和视线十字（gaze 传校准后的值，十字才和选格一致）
static void drawOverlay(cv::Mat& frame, const TrackResult& tr, const cv::Point2f& gaze)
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
    cv::putText(frame, "eyes=" + std::to_string(tr.eyes.size()) +
        "  pupil=" + std::to_string(pupils),
        cv::Point(10, 58), cv::FONT_HERSHEY_SIMPLEX, 0.6,
        pupils >= 2 ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255), 2);
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(gaze.x * 80), (int)(gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

// 找级联分类器目录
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
static int autoPickCamera()
{
    for (int i = 0; i < 4; i++) {
        cv::VideoCapture c(i);
        if (!c.isOpened()) continue;
        cv::Mat f;
        for (int k = 0; k < 10; k++) c >> f;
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
    int maxFrames = -1;      // --frames N，-1 表示不限
    bool noGui = false;      // --no-gui 无界面模式

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--camera" && i + 1 < argc) { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (arg == "--video" && i + 1 < argc) { videoPath = argv[++i]; }
        else if (arg == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (arg == "--no-gui") { noGui = true; }
    }
    GazeTracker tracker;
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
    }
    else {
        if (!camSpecified) camIndex = autoPickCamera();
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
        cv::resizeWindow(winMain, 960, 720);
#ifdef _WIN32
        installMenu(winMain);   // 挂菜单栏：文件/模式/帮助
#endif
    }

    GridUI grid;
    PasswordGate gate;
    bool passwordMode = false;
    int smoothR = -1, smoothC = -1; // 保留原变量

    // 新增：视线零偏校准
    cv::Point2f gazeBias(0.f, 0.f);
    bool biasSet = false;

    cv::Mat frame;
    int frameCount = 0;
    while (true) {
        if (maxFrames > 0 && frameCount >= maxFrames) break;
        cap >> frame;
        if (frame.empty()) break;
        frameCount++;

        cv::flip(frame, frame, 1); // 镜像，符合照镜子习惯

        TrackResult tr = tracker.process(frame);

        // 无界面冒烟测试：只跑算法，不画图、不弹窗、不等待
        if (noGui) {
            continue;
        }
        // 新增：应用零偏（直视时按 C 记录，之后所有判断都用 g）
        cv::Point2f g = tr.gaze;
        if (biasSet) g = g-gazeBias;

        drawOverlay(frame, tr, g);   // 改：传校准后的 gaze

        // 单栏布局：九宫格半透明覆盖在视频正中央（底部留状态栏）
        cv::Mat canvas = frame.clone();
        int barH = 56;
        int gs = std::min(canvas.cols, canvas.rows - barH) * 85 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2,
            (canvas.rows - barH - gs) / 2, gs, gs));

        int curR = -1, curC = -1;
        bool aiming = tr.faceFound && gazeToCell(g, curR, curC);   // 改：用 g
        // 简单防抖：连续 3 帧落在同一格才算数
        static int lastR = -1, lastC = -1, same = 0;
        if (aiming && curR == lastR && curC == lastC) same++;
        else { same = 0; lastR = curR; lastC = curC; }
        bool stable = aiming && same >= 3;

        // 视线调试：数值长期在 (-0.15,0.15) 说明停在待机区
        {
            char dbg[128];
            snprintf(dbg, sizeof(dbg), "gaze=(%.2f,%.2f)  cell=(%d,%d)%s%s",
                g.x, g.y, curR, curC,
                stable ? "  aiming" : "",
                biasSet ? "  [cal]" : "");
            cv::putText(canvas, dbg, cv::Point(10, 84),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);
        }

        int picked = drawGrid(canvas, grid, curR, curC, stable);

        // ---------- 任务5：密码输入 ----------
        if (picked > 0) {
            if (passwordMode) {
                gate.inputDigit((char)('0' + picked));
                std::cout << "[KEY] " << picked << "  password=" << gate.entered() << "\n";
            }
            else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        // 底部状态栏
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

        cv::imshow(winMain, canvas);
        // 改：waitKey 取低字节；删除循环内的全屏设置（会吞键盘、盖菜单）
        int rawKey = cv::waitKey(30);
        int key = (rawKey == -1) ? -1 : (rawKey & 0xFF);

        // 校准动作：按键和菜单共用
        auto doCalibrate = [&]() {
            if (!tr.faceFound) return;
            gazeBias = tr.gaze;
            biasSet = true;
            std::cout << "[CAL] center=(" << gazeBias.x << "," << gazeBias.y << ")\n";
            };

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
        if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
        if (g_menuCmd == 3) { doCalibrate(); g_menuCmd = 0; }
        // 菜单里的“清除校准”
        if (g_menuCmd == 4) {
            biasSet = false;
            gazeBias = cv::Point2f(0.f, 0.f);
            std::cout << "[CAL] cleared\n";
            g_menuCmd = 0;
        }
#endif

        if (key == 27 || key == 'q' || key == 'Q') break;      // ESC/Q 退出
        if (key == 'r' || key == 'R') gate.clear();             // 重输
        if (key == 'm' || key == 'M') {                         // 切换模式
            passwordMode = !passwordMode;
            gate.clear();
        }
        if (key == 'c' || key == 'C') doCalibrate();            // 新增：校准
        // 键盘 X 键清除校准
        if (key == 'x' || key == 'X') {
            biasSet = false;
            gazeBias = cv::Point2f(0.f, 0.f);
            std::cout << "[CAL] cleared\n";
        }
        // 键盘数字路：与眼控同一入口（仅密码模式）
        if (passwordMode && key >= '1' && key <= '9') {
            gate.inputDigit((char)key);
            std::cout << "[KEY-kbd] " << (char)key
                << "  password=" << gate.entered() << "\n";
        }
    }
    std::cout << "[INFO] processed frames: " << frameCount << "\n";
    return 0;
}







