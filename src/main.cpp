// EyeGazePassword - C++ 课设主程序（改进版）
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <fstream>
#include <sstream>
#include <vector>
#include <algorithm>
#include "GazeTracker.h"
#include "PasswordGate.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

static bool g_menuQuit = false;
static int  g_menuCmd = 0;
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT = 1001,
    IDM_RESET = 1002,
    IDM_MODE = 1003,
    IDM_ABOUT = 1004,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:  g_menuQuit = true; break;
        case IDM_RESET: g_menuCmd = 1;    break;
        case IDM_MODE:  g_menuCmd = 2;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 0.6~1 秒即选中。\n"
                L"M 切换 视线/密码 模式；R 清空；C 修改密码；ESC/Q 退出。",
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

    HMENU hBar = CreateMenu();
    HMENU hFile = CreatePopupMenu();
    HMENU hMode = CreatePopupMenu();
    HMENU hHelp = CreatePopupMenu();

    AppendMenuW(hFile, MF_STRING, IDM_EXIT, L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE, L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码(&R)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT, L"关于(&A)...");

    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hHelp, L"帮助(&H)");

    SetMenu(hWnd, hBar);
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif

// ---------------- 配置 ----------------
struct AppConfig {
    float deadZone = 0.22f;
    float idleZone = 0.0f;
    int dwellFrames = 18;
    int majorityWindow = 5;
    int majorityMinHits = 3;
    int rollbackFrames = 0;
    double leaveClearSeconds = 5.0;
};

static std::string trimStr(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static AppConfig loadConfig(const std::string& path)
{
    AppConfig cfg;
    std::ifstream fin(path);
    if (!fin.is_open()) {
        const char* alts[] = { "../data/config.ini", "../../data/config.ini", "data/config.ini" };
        for (auto p : alts) {
            fin.clear();
            fin.open(p);
            if (fin.is_open()) break;
        }
    }
    if (!fin.is_open()) return cfg;

    std::string line;
    while (std::getline(fin, line)) {
        line = trimStr(line);
        if (line.empty() || line[0] == '#' || line[0] == '[') continue;
        auto pos = line.find('=');
        if (pos == std::string::npos) continue;
        std::string k = trimStr(line.substr(0, pos));
        std::string v = trimStr(line.substr(pos + 1));
        try {
            if (k == "dead_zone") cfg.deadZone = std::stof(v);
            else if (k == "idle_zone") cfg.idleZone = std::stof(v);
            else if (k == "dwell_frames") cfg.dwellFrames = std::stoi(v);
            else if (k == "majority_window") cfg.majorityWindow = std::stoi(v);
            else if (k == "majority_min_hits") cfg.majorityMinHits = std::stoi(v);
            else if (k == "rollback_frames") cfg.rollbackFrames = std::stoi(v);
            else if (k == "leave_clear_seconds") cfg.leaveClearSeconds = std::stod(v);
        }
        catch (...) {}
    }
    if (cfg.majorityWindow < 1) cfg.majorityWindow = 1;
    if (cfg.majorityMinHits < 1) cfg.majorityMinHits = 1;
    if (cfg.majorityMinHits > cfg.majorityWindow) cfg.majorityMinHits = cfg.majorityWindow;
    return cfg;
}

// ---------------- UI 辅助 ----------------
static void putTextFit(cv::Mat& img, const std::string& text, cv::Point org,
    int fontFace, double fontScale, cv::Scalar color, int thickness)
{
    int baseline = 0;
    cv::Size sz = cv::getTextSize(text, fontFace, fontScale, thickness, &baseline);
    int maxW = img.cols - org.x - 8;
    if (maxW > 20 && sz.width > maxW) {
        double s = (double)maxW / (double)sz.width;
        fontScale *= s;
        if (fontScale < 0.28) fontScale = 0.28;
        thickness = std::max(1, (int)std::round(thickness * std::min(1.0, s + 0.15)));
    }
    cv::putText(img, text, org, fontFace, fontScale, color, thickness, cv::LINE_AA);
}

static void drawRoundedPanel(cv::Mat& img, const cv::Rect& r,
    cv::Scalar fill, double alpha, cv::Scalar border)
{
    cv::Rect safe = r & cv::Rect(0, 0, img.cols, img.rows);
    if (safe.width <= 1 || safe.height <= 1) return;
    cv::Mat roi = img(safe);
    cv::Mat lay(roi.size(), CV_8UC3, fill);
    cv::addWeighted(lay, alpha, roi, 1.0 - alpha, 0, roi);
    cv::rectangle(img, safe, border, 1, cv::LINE_AA);
}

// 启动说明页：返回 true 表示直接进入密码模式
static bool showSplashScreen(const std::string& winName)
{
    cv::Mat splash(720, 1120, CV_8UC3, cv::Scalar(24, 26, 32));

    // 顶部装饰色条
    cv::rectangle(splash, cv::Rect(0, 0, splash.cols, 8), cv::Scalar(0, 200, 255), cv::FILLED);
    cv::rectangle(splash, cv::Rect(0, splash.rows - 8, splash.cols, 8), cv::Scalar(0, 200, 255), cv::FILLED);

    auto put = [&](const std::string& s, int x, int y, double scale, cv::Scalar color, int th = 2) {
        cv::putText(splash, s, cv::Point(x, y),
            cv::FONT_HERSHEY_SIMPLEX, scale, color, th, cv::LINE_AA);
        };

    put("EyeGazePassword  (^_^)", 60, 86, 1.15, cv::Scalar(0, 255, 255));
    put("Gaze Controlled Password System  |  C++ / OpenCV", 62, 128, 0.56, cv::Scalar(200, 200, 200), 1);

    // 左侧步骤卡片
    drawRoundedPanel(splash, cv::Rect(50, 160, 650, 420),
        cv::Scalar(40, 44, 54), 0.9, cv::Scalar(90, 100, 120));
    put("HOW TO USE  (o_o)", 72, 200, 0.72, cv::Scalar(0, 255, 0));
    put("[1] Camera opens after you press a key.", 72, 242, 0.52, cv::Scalar(235, 235, 235), 1);
    put("[2] Sit centered, face well-lit, 1/4~1/3 of frame.", 72, 282, 0.52, cv::Scalar(235, 235, 235), 1);
    put("[3] Look at the 3x3 grid numbers on the screen.", 72, 322, 0.52, cv::Scalar(235, 235, 235), 1);
    put("[4] Stare at a number ~0.6-1.0s to select it.", 72, 362, 0.52, cv::Scalar(235, 235, 235), 1);
    put("[5] Press M to switch GAZE DEMO / PASSWORD.", 72, 402, 0.52, cv::Scalar(235, 235, 235), 1);
    put("[6] Demo password:  1 -> 2 -> 3 -> 4", 72, 442, 0.52, cv::Scalar(0, 255, 255), 1);
    put("[7] R: clear PIN   C: change PIN   ESC/Q: quit", 72, 482, 0.52, cv::Scalar(235, 235, 235), 1);
    put("Tip: Blink does NOT reset progress. Changing target DOES.", 72, 530, 0.46, cv::Scalar(170, 215, 255), 1);
    put("Keyboard 1-9 also works in PASSWORD mode for comparison.", 72, 562, 0.46, cv::Scalar(170, 215, 255), 1);

    // 右侧九宫格示意卡片
    drawRoundedPanel(splash, cv::Rect(740, 160, 320, 420),
        cv::Scalar(40, 44, 54), 0.9, cv::Scalar(90, 100, 120));
    put("GRID MAP", 770, 200, 0.68, cv::Scalar(0, 255, 0));
    int gx = 800, gy = 230, cs = 78;
    const char* nums[3][3] = { {"1","2","3"}, {"4","5","6"}, {"7","8","9"} };
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            cv::Rect cell(gx + c * cs, gy + r * cs, cs, cs);
            bool center = (r == 1 && c == 1);
            cv::rectangle(splash, cell,
                center ? cv::Scalar(0, 220, 0) : cv::Scalar(160, 160, 160), 2);
            int baseline = 0;
            cv::Size ts = cv::getTextSize(nums[r][c], cv::FONT_HERSHEY_SIMPLEX, 0.95, 2, &baseline);
            cv::putText(splash, nums[r][c],
                cv::Point(cell.x + (cs - ts.width) / 2,
                    cell.y + (cs + ts.height) / 2),
                cv::FONT_HERSHEY_SIMPLEX, 0.95,
                center ? cv::Scalar(0, 255, 0) : cv::Scalar(230, 230, 230),
                2, cv::LINE_AA);
        }
    }
    put("Looking at center = 5", 770, 500, 0.46, cv::Scalar(200, 200, 200), 1);
    put("Corners = 1 / 3 / 7 / 9", 770, 530, 0.46, cv::Scalar(200, 200, 200), 1);

    // 底部交互选择
    drawRoundedPanel(splash, cv::Rect(50, 605, 1010, 75),
        cv::Scalar(30, 60, 40), 0.9, cv::Scalar(0, 200, 100));
    put(">> Press [P] : start directly in PASSWORD mode", 75, 636, 0.56, cv::Scalar(0, 255, 150), 2);
    put(">> Press [SPACE / other key] : start in GAZE DEMO mode    |    [ESC] : quit", 75, 668, 0.50, cv::Scalar(230, 230, 230), 1);

    cv::namedWindow(winName, cv::WINDOW_NORMAL);
    cv::resizeWindow(winName, 1120, 720);
    cv::imshow(winName, splash);
    int k = cv::waitKey(0);

    if (k == 27 || k == 'q' || k == 'Q') return false; // 由调用处处理退出
    if (k == 'p' || k == 'P') return true;             // 直接密码模式
    return false;
}

// ---------------- 九宫格 ----------------
static const int kGridN = 3;
struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;
    int dwellFrames = 18;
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
    float deadX = 0.22f, float deadY = 0.16f, float idle = 0.0f)
{
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle) return false;
    c = gaze.x < -deadX ? 0 : (gaze.x > deadX ? 2 : 1);
    r = gaze.y < -deadY ? 0 : (gaze.y > deadY ? 2 : 1);
    return true;
}

static int drawGrid(cv::Mat& canvas, GridUI& g, int curR, int curC,
    bool aiming, int rollbackFrames)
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
                    for (int i = 0; i < 3; i++)
                        for (int j = 0; j < 3; j++) g.progress[i][j] = 0;
                }
            }
            else if (g.progress[r][c] > 0 && rollbackFrames > 0) {
                g.progress[r][c] = std::max(0, g.progress[r][c] - rollbackFrames);
            }

            cv::Rect cr = g.cells[r][c];
            cv::Mat roi = canvas(cr);
            cv::Mat lay(roi.size(), CV_8UC3,
                hot ? cv::Scalar(0, 150, 0) : cv::Scalar(40, 44, 52));
            cv::addWeighted(lay, hot ? 0.58 : 0.42, roi, hot ? 0.42 : 0.58, 0, roi);
            cv::rectangle(canvas, cr,
                hot ? cv::Scalar(0, 230, 0) : cv::Scalar(110, 110, 110),
                hot ? 3 : 1, cv::LINE_AA);

            if (hot || g.progress[r][c] > 0) {
                float p = (float)g.progress[r][c] / std::max(1, g.dwellFrames);
                int bw = std::max(2, (int)((cr.width - 8) * p));
                cv::rectangle(canvas, cv::Rect(cr.x + 4, cr.y + 4, bw, 7),
                    cv::Scalar(0, 255, 255), cv::FILLED);
            }

            int baseline = 0;
            cv::Size ts = cv::getTextSize(labels[r][c], cv::FONT_HERSHEY_SIMPLEX, 1.5, 3, &baseline);
            cv::Point org(cr.x + (cr.width - ts.width) / 2,
                cr.y + (cr.height + ts.height) / 2);
            cv::putText(canvas, labels[r][c], org, cv::FONT_HERSHEY_SIMPLEX, 1.5,
                hot ? cv::Scalar(0, 255, 0) : cv::Scalar(235, 235, 235),
                3, cv::LINE_AA);
        }
    }
    return picked;
}

static void drawOverlay(cv::Mat& frame, const TrackResult& tr)
{
    if (!tr.faceFound) return;

    cv::rectangle(frame, tr.faceBox, cv::Scalar(0, 255, 255), 2);
    for (auto& e : tr.eyes) {
        cv::rectangle(frame, e.box, cv::Scalar(255, 0, 0), 1);
        if (e.hasPupil)
            cv::circle(frame, e.pupil, 3, cv::Scalar(0, 0, 255), cv::FILLED);
    }
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2, cv::LINE_AA);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2, cv::LINE_AA);
}

static void drawHelpPanel(cv::Mat& canvas, bool passwordMode)
{
    const int pad = 10;
    const double fontScale = 0.46;
    const int lineH = 24;
    const int font = cv::FONT_HERSHEY_SIMPLEX;

    std::vector<std::string> lines = {
        "QUICK GUIDE  (^_^)",
        "[M] Switch Gaze / Pwd",
        "[R] Clear PIN",
        "[C] Change PIN (popup)",
        "[1-9] Keyboard input",
        "[ESC/Q] Quit",
        passwordMode ? ">> PASSWORD MODE" : ">> GAZE DEMO MODE"
    };

    int maxW = 0;
    for (auto& s : lines) {
        int baseline = 0;
        cv::Size sz = cv::getTextSize(s, font, fontScale, 1, &baseline);
        maxW = std::max(maxW, sz.width);
    }
    int panelW = maxW + pad * 2;
    int panelH = (int)lines.size() * lineH + pad * 2;

    int x = canvas.cols - panelW - 12;
    int y = 100;
    if (x < 10) x = 10;
    if (y + panelH > canvas.rows - 120) y = std::max(10, canvas.rows - 120 - panelH);

    cv::Rect box(x, y, panelW, panelH);
    drawRoundedPanel(canvas, box, cv::Scalar(20, 24, 32), 0.62, cv::Scalar(150, 160, 180));

    for (size_t i = 0; i < lines.size(); ++i) {
        cv::Scalar color = cv::Scalar(225, 225, 225);
        if (i == 0) color = cv::Scalar(0, 255, 255);
        if (i == lines.size() - 1)
            color = passwordMode ? cv::Scalar(0, 255, 120) : cv::Scalar(255, 200, 0);
        cv::putText(canvas, lines[i],
            cv::Point(x + pad, y + pad + (int)(i + 1) * lineH - 6),
            font, fontScale, color, 1, cv::LINE_AA);
    }
}

// 修改密码弹窗（非阻塞状态机绘制）
static void drawChangePwdModal(cv::Mat& canvas, const std::string& draft)
{
    int w = 460, h = 190;
    int x = (canvas.cols - w) / 2;
    int y = (canvas.rows - h) / 2;
    cv::Rect box(x, y, w, h);
    drawRoundedPanel(canvas, box, cv::Scalar(18, 22, 30), 0.88, cv::Scalar(0, 220, 120));

    cv::putText(canvas, "CHANGE PASSWORD  (o_o)", cv::Point(x + 18, y + 38),
        cv::FONT_HERSHEY_SIMPLEX, 0.62, cv::Scalar(0, 255, 160), 2, cv::LINE_AA);
    cv::putText(canvas, "Type 4 digits (0-9) | ENTER confirm | ESC cancel",
        cv::Point(x + 18, y + 70),
        cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(210, 210, 210), 1, cv::LINE_AA);

    // 四个方框槽位
    for (int i = 0; i < 4; ++i) {
        cv::Rect slot(x + 120 + i * 55, y + 90, 42, 50);
        cv::rectangle(canvas, slot, cv::Scalar(180, 190, 210), 2, cv::LINE_AA);
        std::string ch = (i < (int)draft.size()) ? std::string(1, draft[i]) : "_";
        int baseline = 0;
        cv::Size ts = cv::getTextSize(ch, cv::FONT_HERSHEY_SIMPLEX, 0.95, 2, &baseline);
        cv::putText(canvas, ch,
            cv::Point(slot.x + (slot.width - ts.width) / 2,
                slot.y + (slot.height + ts.height) / 2),
            cv::FONT_HERSHEY_SIMPLEX, 0.95, cv::Scalar(0, 255, 255), 2, cv::LINE_AA);
    }

    cv::putText(canvas, "New PIN: " + draft,
        cv::Point(x + 18, y + 172),
        cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(180, 220, 255), 1, cv::LINE_AA);
}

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
    int maxFrames = -1;
    bool noGui = false;
    bool loop = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc) { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc) { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--no-gui") { noGui = true; }
        else if (a == "--loop") { loop = true; }
    }

    AppConfig cfg = loadConfig("data/config.ini");

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades. Put xml files under data/haarcascades\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    cv::VideoCapture cap;
    if (!videoPath.empty()) {
        cap.open(videoPath);
    }
    else {
        if (!camSpecified) camIndex = autoPickCamera();
        cap.open(camIndex);
    }
    if (!cap.isOpened()) {
        std::cerr << "[ERROR] cannot open camera/video. Try: --camera 1 or --video test.mp4\n";
        return 1;
    }

    if (videoPath.empty()) {
        cap.set(cv::CAP_PROP_FRAME_WIDTH, 1280);
        cap.set(cv::CAP_PROP_FRAME_HEIGHT, 720);
    }

    std::cout << "[INFO] using " << (videoPath.empty() ? "camera " : "video ")
        << (videoPath.empty() ? std::to_string(camIndex) : videoPath) << "\n";

    const std::string winMain = "EyeGazePassword";
    bool passwordMode = false;

    if (!noGui) {
        bool startPwd = showSplashScreen(winMain);
        // 如果用户在说明页按 ESC，直接退出
        // showSplashScreen 内部已 waitKey，这里通过简单判断：若直接关闭窗口则无法区分，
        // 所以采用返回值：true=密码，false=演示；ESC 退出由窗口关闭处理
        passwordMode = startPwd;
        cv::destroyWindow(winMain);

        cv::namedWindow(winMain, cv::WINDOW_NORMAL);
#ifdef _WIN32
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        cv::resizeWindow(winMain, std::max(900, sw * 85 / 100),
            std::max(650, sh * 85 / 100));
        installMenu(winMain);
#else
        cv::resizeWindow(winMain, 1280, 800);
#endif
    }

    GridUI grid;
    grid.dwellFrames = cfg.dwellFrames;
    PasswordGate gate;

    std::vector<int> voteHist;
    voteHist.reserve(cfg.majorityWindow);
    int lastStableCell = 0;
    int lastValidStable = 0;

    // 修改密码弹窗状态
    bool changingPwd = false;
    std::string pwdDraft;

    int processedFrames = 0;
    cv::Mat frame;
    while (true) {
        cap >> frame;
        if (frame.empty()) {
            if (!videoPath.empty() && loop) {
                cap.set(cv::CAP_PROP_POS_FRAMES, 0);
                continue;
            }
            break;
        }
        cv::flip(frame, frame, 1);

        TrackResult tr = tracker.process(frame);

        cv::Mat canvas = frame.clone();
        drawOverlay(canvas, tr);

        int topH = 86;
        int barH = 112;
        drawRoundedPanel(canvas, cv::Rect(0, 0, canvas.cols, topH),
            cv::Scalar(0, 0, 0), 0.45, cv::Scalar(60, 60, 60));
        drawRoundedPanel(canvas, cv::Rect(0, canvas.rows - barH, canvas.cols, barH),
            cv::Scalar(0, 0, 0), 0.55, cv::Scalar(60, 60, 60));

        int availH = std::max(120, canvas.rows - topH - barH);
        int gs = std::min(canvas.cols, availH) * 78 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2,
            topH + (availH - gs) / 2, gs, gs));

        bool hasPupil = false;
        int pupilCnt = 0;
        for (auto& e : tr.eyes) {
            if (e.hasPupil) { hasPupil = true; pupilCnt++; }
        }

        int curR = -1, curC = -1;
        bool aiming = tr.faceFound && hasPupil &&
            gazeToCell(tr.gaze, curR, curC, cfg.deadZone, 0.16f, cfg.idleZone);

        int cellNum = aiming ? (curR * 3 + curC + 1) : 0;

        // 眨眼/丢眼不把 0 塞进投票，避免冲掉稳定格
        if (hasPupil && tr.faceFound) {
            voteHist.push_back(cellNum);
            if ((int)voteHist.size() > cfg.majorityWindow)
                voteHist.erase(voteHist.begin());
        }

        int counts[10] = { 0 };
        for (int v : voteHist)
            if (v >= 1 && v <= 9) counts[v]++;
        int bestCell = 0, bestCnt = 0;
        for (int n = 1; n <= 9; ++n) {
            if (counts[n] > bestCnt) { bestCnt = counts[n]; bestCell = n; }
        }

        int stableCell = (bestCnt >= cfg.majorityMinHits) ? bestCell : 0;

        if (stableCell > 0) lastValidStable = stableCell;
        else if (!hasPupil || !tr.faceFound) stableCell = lastValidStable;

        bool stable = (stableCell > 0) && hasPupil && tr.faceFound;

        if (stableCell > 0 && stableCell != lastStableCell) {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    grid.progress[i][j] = 0;
            lastStableCell = stableCell;
        }

        int smoothR = stable ? (stableCell - 1) / 3 : -1;
        int smoothC = stable ? (stableCell - 1) % 3 : -1;

        // 顶部状态胶囊文字
        {
            std::string line1 = tr.faceFound
                ? ("FACE [OK]  EYES=" + std::to_string(tr.eyes.size()) +
                    "  PUPIL=" + std::to_string(pupilCnt))
                : "FACE [X]  No face detected";
            char dbg[180];
            snprintf(dbg, sizeof(dbg),
                "gaze=(%.2f,%.2f) cell=(%d,%d) stable=%d%s",
                tr.gaze.x, tr.gaze.y, curR, curC, stableCell,
                stable ? " aiming" : "");

            putTextFit(canvas, line1, cv::Point(12, 28),
                cv::FONT_HERSHEY_SIMPLEX, 0.60,
                (tr.faceFound && pupilCnt >= 2) ? cv::Scalar(0, 255, 0)
                : cv::Scalar(0, 165, 255), 2);
            putTextFit(canvas, dbg, cv::Point(12, 64),
                cv::FONT_HERSHEY_SIMPLEX, 0.52, cv::Scalar(255, 255, 0), 1);
        }

        int picked = drawGrid(canvas, grid, smoothR, smoothC, stable && !changingPwd,
            cfg.rollbackFrames);
        drawHelpPanel(canvas, passwordMode);

        // 离开超时清空 PIN
        static double awayStartTime = 0;
        double currentTime = cv::getTickCount() / cv::getTickFrequency();
        if (!changingPwd && picked == 0 && !gate.entered().empty()) {
            if (awayStartTime == 0) {
                awayStartTime = currentTime;
            }
            else if (currentTime - awayStartTime > cfg.leaveClearSeconds) {
                gate.clear();
                std::cout << "[Interaction] Looked away too long! Password cleared.\n";
                awayStartTime = 0;
            }
        }
        else {
            awayStartTime = 0;
        }

        if (!changingPwd && picked > 0) {
            if (passwordMode) {
                if (!gate.isLocked()) {
                    gate.inputDigit((char)('0' + picked));
                    std::cout << "[KEY] " << picked << "  password=" << gate.entered() << "\n";
                }
                else {
                    std::cout << "[LOCKED] Gaze input ignored.\n";
                }
            }
            else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        // 底部状态栏
        std::string modeStr = passwordMode ? "[PWD MODE] (demo pw=1234)" : "[GAZE DEMO]";
        std::string stateStr;
        int remain = 0;
        if (gate.isLocked(&remain)) stateStr = "[!] LOCKED " + std::to_string(remain) + "s";
        else if (gate.state() == 1) stateStr = "[OK] ACCESS GRANTED";
        else if (gate.state() == 2) stateStr = "[X] WRONG PASSWORD";

        std::string hintStr = passwordMode
            ? "Look at 1-2-3-4 (~0.6-1s each) | R: Clear | M: Back to GAZE | C: Change PIN"
            : "Aim at a number ~0.6-1s | Press M to enter PASSWORD mode | C: Change PIN";

        std::string mask;
        for (int i = 0; i < PasswordGate::kLen; ++i) {
            if (i < (int)gate.entered().size()) mask += "* ";
            else mask += "_ ";
        }

        putTextFit(canvas, hintStr, cv::Point(12, canvas.rows - barH + 26),
            cv::FONT_HERSHEY_SIMPLEX, 0.54, cv::Scalar(0, 255, 255), 1);

        cv::Scalar modeColor = passwordMode ? cv::Scalar(0, 255, 120) : cv::Scalar(255, 190, 0);
        putTextFit(canvas, modeStr + (stateStr.empty() ? "" : "  " + stateStr),
            cv::Point(12, canvas.rows - barH + 62),
            cv::FONT_HERSHEY_SIMPLEX, 0.68, modeColor, 2);

        putTextFit(canvas, "PIN: [ " + mask + "]",
            cv::Point(12, canvas.rows - 16),
            cv::FONT_HERSHEY_SIMPLEX, 0.82, cv::Scalar(0, 255, 255), 2);

        // 修改密码非阻塞弹窗
        if (changingPwd) {
            drawChangePwdModal(canvas, pwdDraft);
        }

        processedFrames++;
        if (maxFrames > 0 && processedFrames >= maxFrames) break;

        if (!noGui) {
            cv::imshow(winMain, canvas);
            int key = cv::waitKey(30);

            // 弹窗优先处理
            if (changingPwd) {
                if (key >= '0' && key <= '9') {
                    if (pwdDraft.size() < 4) pwdDraft.push_back((char)key);
                }
                else if (key == 8) { // Backspace
                    if (!pwdDraft.empty()) pwdDraft.pop_back();
                }
                else if (key == 13 || key == 10) { // Enter
                    if (pwdDraft.size() == 4) {
                        gate.changePassword(pwdDraft);
                        changingPwd = false;
                        pwdDraft.clear();
                    }
                }
                else if (key == 27) { // ESC cancel
                    changingPwd = false;
                    pwdDraft.clear();
                }
                continue;
            }

            if (key == 'c' || key == 'C') {
                if (gate.isLocked()) {
                    std::cout << "[WARN] Password locked, cannot change now.\n";
                }
                else {
                    changingPwd = true;
                    pwdDraft.clear();
                }
                continue;
            }

#ifdef _WIN32
            if (g_menuQuit) break;
            if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
#endif

            if (key == 27 || key == 'q' || key == 'Q') break;
            if (key == 'r' || key == 'R') gate.clear();
            if (key == 'm' || key == 'M') {
                passwordMode = !passwordMode;
                gate.clear();
            }
            if (passwordMode && key >= '1' && key <= '9') {
                if (!gate.isLocked()) {
                    gate.inputDigit((char)key);
                    std::cout << "[KEY-kbd] " << (char)key
                        << "  password=" << gate.entered() << "\n";
                }
                else {
                    std::cout << "[LOCKED] Keyboard input ignored.\n";
                }
            }
        }
    }
    return 0;
}