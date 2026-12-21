// main.cpp
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <algorithm>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "Config.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

static bool g_menuQuit = false;
static int  g_menuCmd = 0;
static WNDPROC g_origWndProc = nullptr;

enum MenuId { IDM_EXIT = 1001, IDM_RESET = 1002, IDM_MODE = 1003, IDM_CALIB = 1005 };

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:  g_menuQuit = true; break;
        case IDM_RESET: g_menuCmd = 1;    break;
        case IDM_MODE:  g_menuCmd = 2;    break;
        case IDM_CALIB: g_menuCmd = 3;    break;
        }
        return 0;
    }
    return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
}

static void installMenu(const std::string& title) {
    HWND hWnd = FindWindowW(NULL, std::wstring(title.begin(), title.end()).c_str());
    if (!hWnd) return;
    HMENU hBar = CreateMenu(), hFile = CreatePopupMenu(), hMode = CreatePopupMenu();
    AppendMenuW(hFile, MF_STRING, IDM_EXIT, L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE, L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码(&R)");
    AppendMenuW(hMode, MF_STRING, IDM_CALIB, L"一键校准(&C)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    SetMenu(hWnd, hBar);
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif

static const int kGridN = 3;
struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;
    int dwellFrames = 25;
    int cancelWindow = 15;
    int progress[3][3] = {};
    int pending[3][3] = {};
};

static void layoutGrid(GridUI& g, const cv::Rect& area) {
    g.area = area;
    int w = area.width / kGridN, h = area.height / kGridN;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            g.cells[r][c] = cv::Rect(area.x + c * w, area.y + r * h, w, h);
}

static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c, float dead, float idle) {
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle) return false;
    c = gaze.x < -dead ? 0 : (gaze.x > dead ? 2 : 1);
    r = gaze.y < -dead ? 0 : (gaze.y > dead ? 2 : 1);
    return true;
}

static int drawGrid(cv::Mat& canvas, GridUI& g, int curR, int curC, bool aiming) {
    static const char* labels[3][3] = { {"1","2","3"}, {"4","5","6"}, {"7","8","9"} };
    int picked = 0;

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            bool hot = aiming && r == curR && c == curC;

            // 最简逻辑：盯满时间直接选中！
            if (hot) {
                g.progress[r][c]++;
                if (g.progress[r][c] >= g.dwellFrames) {
                    picked = r * 3 + c + 1;
                    // 选中后，清空所有格子的进度
                    for (int i = 0; i < 3; i++) {
                        for (int j = 0; j < 3; j++) {
                            g.progress[i][j] = 0;
                        }
                    }
                }
            }
            else {
                // 视线移开，进度清零
                g.progress[r][c] = 0;
            }

            // --- 以下全是 UI 绘制，不用改 ---
            cv::Rect cr = g.cells[r][c];
            cv::Mat roi = canvas(cr);
            cv::Mat lay(roi.size(), CV_8UC3, hot ? cv::Scalar(0, 150, 0) : cv::Scalar(50, 50, 50));
            cv::addWeighted(lay, hot ? 0.55 : 0.40, roi, hot ? 0.45 : 0.60, 0, roi);
            cv::rectangle(canvas, cr, hot ? cv::Scalar(0, 220, 0) : cv::Scalar(90, 90, 90), 2);

            if (hot) {
                float p = (float)g.progress[r][c] / g.dwellFrames;
                cv::rectangle(canvas, cv::Rect(cr.x + 2, cr.y + 2, (int)((cr.width - 4) * p), 6), cv::Scalar(0, 255, 255), cv::FILLED);
            }

            int baseline = 0;
            cv::Size ts = cv::getTextSize(labels[r][c], cv::FONT_HERSHEY_SIMPLEX, 1.6, 3, &baseline);
            cv::Point org(cr.x + (cr.width - ts.width) / 2, cr.y + (cr.height + ts.height) / 2);
            cv::putText(canvas, labels[r][c], org, cv::FONT_HERSHEY_SIMPLEX, 1.6,
                hot ? cv::Scalar(0, 255, 0) : cv::Scalar(230, 230, 230), 3, cv::LINE_AA);
        }
    }
    return picked;
}

static void drawOverlay(cv::Mat& frame, const TrackResult& tr) {
    if (!tr.faceFound) return;
    cv::rectangle(frame, tr.faceBox, cv::Scalar(0, 255, 255), 2);
    for (auto& e : tr.eyes) {
        cv::rectangle(frame, e.box, cv::Scalar(255, 0, 0), 1);
        if (e.hasPupil) cv::circle(frame, e.pupil, 3, cv::Scalar(0, 0, 255), cv::FILLED);
    }
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

static std::string findCascadeDir() {
    const char* candidates[] = { "data/haarcascades", "../data/haarcascades", "../../data/haarcascades" };
    for (auto p : candidates) {
        cv::FileStorage fs(std::string(p) + "/haarcascade_frontalface_alt2.xml", cv::FileStorage::READ);
        if (fs.isOpened()) return p;
    }
    return "";
}

int main(int argc, char** argv) {
    AppConfig cfg;
    if (!loadConfig("config.ini", cfg) && !loadConfig("../config.ini", cfg)) {
        std::cout << "[INFO] config.ini not found, using defaults\n";
    }

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades.\n";
        return 1;
    }

    cv::VideoCapture cap(0);
    if (!cap.isOpened()) return 1;

    cv::namedWindow("EyeGazePassword", cv::WINDOW_AUTOSIZE);
#ifdef _WIN32
    installMenu("EyeGazePassword");
#endif

    GridUI grid;
    grid.dwellFrames = cfg.dwellFrames;
    PasswordGate gate(cfg.defaultPin);
    bool passwordMode = false;

    int lockedR = -1, lockedC = -1, driftCounter = 0;
    cv::Mat frame;

    while (true) {
        cap >> frame;
        if (frame.empty()) break;
        cv::flip(frame, frame, 1);

        TrackResult tr = tracker.process(frame);
        drawOverlay(frame, tr);

        if (tr.isJustCalibrated) {
            cv::putText(frame, "CALIBRATED!", cv::Point(frame.cols / 2 - 100, 100),
                cv::FONT_HERSHEY_SIMPLEX, 1.2, cv::Scalar(0, 255, 255), 3);
        }

        cv::Mat canvas = frame.clone();
        int gs = std::min(canvas.cols, canvas.rows - 56) * 85 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2, (canvas.rows - 56 - gs) / 2, gs, gs));

        int rawR = -1, rawC = -1;
        bool aiming = tr.faceFound && gazeToCell(tr.gaze, rawR, rawC, cfg.dead, cfg.idle);

        if (aiming) {
            if (rawR == lockedR && rawC == lockedC) driftCounter = 0;
            else {
                driftCounter++;
                if (driftCounter > 6) { lockedR = rawR; lockedC = rawC; driftCounter = 0; }
            }
        }
        else {
            driftCounter++;
            if (driftCounter > 10) { lockedR = -1; lockedC = -1; driftCounter = 0; }
        }

        int picked = drawGrid(canvas, grid, lockedR, lockedC, lockedR != -1);

        if (picked > 0) {
            if (passwordMode) gate.inputDigit((char)('0' + picked));
        }

        std::string status = passwordMode ? "Mode: PASSWORD" : "Mode: GAZE DEMO";
        if (gate.state() == 1) status += "  >> ACCESS GRANTED";
        if (gate.state() == 2) status += "  >> WRONG PASSWORD";
        cv::putText(canvas, status, cv::Point(10, frame.rows - 40), cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(255, 255, 255), 2);

        std::string mask(gate.entered().size(), '*');
        mask += std::string(PasswordGate::kLen - gate.entered().size(), '_');
        cv::putText(canvas, "PIN: " + mask, cv::Point(10, frame.rows - 12), cv::FONT_HERSHEY_SIMPLEX, 0.9, cv::Scalar(0, 255, 255), 2);

        cv::imshow("EyeGazePassword", canvas);
        int key = cv::waitKey(30);

#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
        if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
        if (g_menuCmd == 3) { tracker.calibrate(); g_menuCmd = 0; }
#endif

        if (key == 27 || key == 'q') break;
        if (key == 'r' || key == 'R') gate.clear();
        if (key == 'c' || key == 'C') tracker.calibrate();
        if (key == 'm' || key == 'M') { passwordMode = !passwordMode; gate.clear(); }
        if (passwordMode && key >= '1' && key <= '9') gate.inputDigit((char)key);
    }
    return 0;
}