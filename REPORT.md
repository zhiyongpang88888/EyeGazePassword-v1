实验报告
一、实验目的
以“视线追踪九宫格密码输入”为任务，采用“码主（人）+ AI 编码助手”协作模式，完整经历需求设计 → 初版实现 → 实测反馈 → 多轮迭代 → 末版交付，记录：
1. 码主与 AI 的主要交流信息；
2. 系统设计的不断完善过程；
3. 码主对 AI 完成过程提出的改进想法；
4. 可实际运行演示的成果。
二、系统概述与开发环境
项目	        | 内容
系统名称	    | EyeGazePassword（视线追踪九宫格密码输入演示系统）
功能	        | 摄像头采集 → 人脸检测 → 人眼检测 → 瞳孔定位 → 粗略视线估计 → 九宫格凝视选格 → 密码输入校验
语言/库	        | C++、OpenCV4.14（Haar 级联 + 图像处理）
模块	        | GazeTracker（视线追踪）、
                | PasswordGate（密码校验）、
                | main.cpp（采集/UI/交互）
运行方式	    | 摄像头实时采集，九宫格半透明覆盖，凝视约 1 秒选中数字，演示密码 1234
三、初版（demo程序）
1.源代码：
1)GazeTracker.h
#pragma once
#include <opencv2/opencv.hpp>

// 单只眼睛的检测结果（相对人脸框的坐标）
struct EyeInfo {
    cv::Rect box;        // 眼睛在整幅图像中的矩形
    cv::Point2f pupil;   // 瞳孔中心（整幅图像坐标）
    bool hasPupil = false;
};

// 一帧的检测结果
struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    // 视线偏移，范围大约 [-1, 1]，(0,0) 表示看正前方
    cv::Point2f gaze = {0.f, 0.f};
};

// 【任务2/3/4】人脸检测 + 人眼检测 + 粗略视线估计
// demo 用最简单的暗像素质心法，精度有限，留给大家用光流/landmark等方法改进
class GazeTracker {
public:
    // cascadeDir: haarcascade xml 文件所在目录
    bool load(const std::string& cascadeDir);

    // 输入 BGR 帧，输出检测结果
    TrackResult process(const cv::Mat& frame);

private:
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    // 稳定化状态：平滑 + 丢眼保持（防止十字乱跳，学生可换成卡尔曼滤波）
    cv::Point2f smoothGaze_{0.f, 0.f};   // 指数滑动平均后的视线
    int framesLostEyes_ = 0;             // 连续没检到眼睛的帧数

    // 自动量程：瞳孔物理移动小，原始偏移通常到不了 ±0.35 的分界线，
    // 用历史极值把实际范围拉伸到 [-1,1]（简化版"标定"，9 点标定留给学生做）
    float extX_ = 0.30f;                 // x 轴历史极值（缓慢遗忘）
    float extY_ = 0.30f;                 // y 轴历史极值

    // 在眼睛 ROI 内找瞳孔（暗区质心）
    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut);
};

2)GazeTracker.cpp
#include "GazeTracker.h"

bool GazeTracker::load(const std::string& cascadeDir)
{
    // 人脸级联分类器（OpenCV 自带，训练好的 xml 文件）
    bool okFace = faceCascade_.load(cascadeDir + "/haarcascade_frontalface_alt2.xml");
    // 戴眼镜也能识别的眼睛分类器
    bool okEye  = eyeCascade_.load(cascadeDir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye)  // 退而求其次
        okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut)
{
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 8 || roi.height < 8) return false;

    // 排除眼框上方 20%（多为眉毛，比瞳孔还暗，会把质心带跑）
    cv::Rect inner(roi.x, roi.y + roi.height * 2 / 10,
                   roi.width, roi.height * 8 / 10);
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 8 || inner.height < 8) return false;

    cv::Mat eye = gray(inner);
    cv::GaussianBlur(eye, eye, cv::Size(5, 5), 0);

    // 自适应阈值：瞳孔/虹膜比皮肤暗很多
    cv::Mat bin;
    cv::threshold(eye, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

    // 形态学去掉噪点
    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);

    double darkRatio = cv::countNonZero(bin) / (double)(bin.rows * bin.cols);
    // 暗像素太少没瞳孔；太多说明阈值把整只眼都判暗了（闭眼/全黑），不可信
    if (darkRatio < 0.02 || darkRatio > 0.6) return false;

    cv::Moments m = cv::moments(bin, true);
    if (m.m00 < 20.0) return false;

    pupilOut.x = inner.x + (float)(m.m10 / m.m00);
    pupilOut.y = inner.y + (float)(m.m01 / m.m00);
    return true;
}

TrackResult GazeTracker::process(const cv::Mat& frame)
{
    TrackResult res;
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray, gray);

    // ---------- 任务2：人脸检测 ----------
    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) return res;

    res.faceFound = true;
    res.faceBox = faces[0]; // 只取最大/第一张脸

    // ---------- 任务3：人眼检测 ----------
    // 眼睛一般在人脸的上半部分，缩小搜索范围可以提速+降误检
    cv::Rect upper(res.faceBox.x, res.faceBox.y,
                   res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
                                 cv::Size(res.faceBox.width / 12, res.faceBox.height / 14));
    for (auto& e : eyes) {
        EyeInfo info;
        info.box = e + cv::Point(upper.x, upper.y);
        info.hasPupil = findPupil(gray, info.box, info.pupil);
        res.eyes.push_back(info);
    }

    // ---------- 任务4：视线估计（简化版） ----------
    // 思路：瞳孔在眼睛框中的相对位置 ≈ 视线方向
    //   pupil 在眼框左侧  -> gaze.x < 0 （看左边）
    //   pupil 在眼框上侧  -> gaze.y < 0 （看上边）
    // 双眼结果取平均，更稳一些
    float gx = 0, gy = 0; int n = 0;
    for (auto& e : res.eyes) {
        if (!e.hasPupil || e.box.width < 8) continue;
        float nx = (e.pupil.x - (e.box.x + e.box.width * 0.5f)) / (e.box.width * 0.5f);
        float ny = (e.pupil.y - (e.box.y + e.box.height * 0.5f)) / (e.box.height * 0.5f);
        gx += nx; gy += ny; ++n;
    }

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / n, gy / n);
        raw.x = std::max(-1.f, std::min(1.f, raw.x));
        raw.y = std::max(-1.f, std::min(1.f, raw.y));

        // 自动量程：跟踪各轴历史极值（每秒遗忘约 1.5%），把实际达到的
        // 范围拉伸到接近 [-1,1]，保证边缘格子够得着
        extX_ = std::max(std::fabs(raw.x), extX_ * 0.9995f);
        extY_ = std::max(std::fabs(raw.y), extY_ * 0.9995f);
        float ax = std::max(extX_, 0.12f);
        float ay = std::max(extY_, 0.12f);
        raw.x = std::max(-1.f, std::min(1.f, raw.x / ax * 0.9f));
        raw.y = std::max(-1.f, std::min(1.f, raw.y / ay * 0.9f));

        // 指数滑动平均：当前值占 40%，历史占 60%，压掉单帧瞳孔抖动
        smoothGaze_ = smoothGaze_ * 0.6f + raw * 0.4f;
    } else {
        // 眼睛偶尔丢检：短时间保持上次视线，超过 15 帧才慢慢回到中心
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.gaze = smoothGaze_;
    return res;
}

3)PasswordGate.h
#pragma once
#include <string>

// 【任务5】密码输入
// demo 只做内存比对，密码写死为 "1234"
// 扩展方向：改存文件/数据库、加盐哈希、支持修改密码等
class PasswordGate {
public:
    static const int kLen = 4; // 固定 4 位密码

    // 追加一位数字（0-9），满了就自动校验
    void inputDigit(char d);
    void clear();

    // 校验结果：0=还没输完 1=正确 2=错误
    int state() const { return state_; }
    const std::string& entered() const { return buf_; }

private:
    bool verify() const;

    std::string buf_;
    std::string password_ = "1234";
    int state_ = 0;
};

4)PasswordGate.cpp
#include "PasswordGate.h"

void PasswordGate::inputDigit(char d)
{
    if (state_ != 0) return; // 已有结果，先 clear()
    if (buf_.size() < (size_t)kLen) buf_.push_back(d);
    if (buf_.size() == (size_t)kLen)
        state_ = verify() ? 1 : 2;
}

void PasswordGate::clear()
{
    buf_.clear();
    state_ = 0;
}

bool PasswordGate::verify() const
{
    return buf_ == password_;
}

5)main.cpp
// EyeGazePassword - 课设 demo 主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 密码输入
// 按键：ESC或Q退出，R重新输入密码，M切换模式(视线演示/密码输入)
// 菜单：文件-退出；模式-切换/重置；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include "GazeTracker.h"
#include "PasswordGate.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
// OpenCV 自带窗口过程不认识菜单命令，所以子类化它：收到 WM_COMMAND 时
// 记下命令码，主循环每帧读取执行（同一 UI 线程，安全）。
static bool g_menuQuit = false;
static int  g_menuCmd = 0;   // 1=重置密码  2=切换模式
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT   = 1001,
    IDM_RESET  = 1002,
    IDM_MODE   = 1003,
    IDM_ABOUT  = 1004,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:  g_menuQuit = true; break;
        case IDM_RESET: g_menuCmd  = 1;    break;
        case IDM_MODE:  g_menuCmd  = 2;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 1 秒即选中，\n"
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

    AppendMenuW(hFile, MF_STRING, IDM_EXIT,  L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE,  L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码(&R)");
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

// ---------------- 九宫格参数 ----------------
// 3x3 宫格半透明覆盖在视频画面正中央：
//   看正前稍偏 = 5，看左上 = 1 ... 方向与屏幕位置一致（所见即所得）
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
// idle：正中央很小的"待机区"，避免发呆时在 5 附近抖动
// dead：三段分界线，大于它才到左右/上下列
static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c,
                       float dead = 0.35f, float idle = 0.15f)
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
            } else {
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

int main(int argc, char** argv)
{
    int camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    for (int i = 1; i < argc - 1; i++) {
        if (std::string(argv[i]) == "--camera") { camIndex = std::atoi(argv[i + 1]); camSpecified = true; }
        if (std::string(argv[i]) == "--video")  videoPath = argv[i + 1];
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
    cv::namedWindow(winMain, cv::WINDOW_AUTOSIZE);
#ifdef _WIN32
    installMenu(winMain);   // 挂菜单栏：文件/模式/帮助
#endif

    GridUI grid;
    PasswordGate gate;
    bool passwordMode = false;
    int smoothR = -1, smoothC = -1; // 平滑后的注视格

    cv::Mat frame;
    while (true) {
        cap >> frame;
        if (frame.empty()) break;
        cv::flip(frame, frame, 1); // 镜像，符合照镜子习惯

        TrackResult tr = tracker.process(frame);
        drawOverlay(frame, tr);

        // 单栏布局：九宫格半透明覆盖在视频正中央（底部留状态栏）
        cv::Mat canvas = frame.clone();
        int barH = 56;
        int gs = std::min(canvas.cols, canvas.rows - barH) * 85 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2,
                                  (canvas.rows - barH - gs) / 2, gs, gs));

        int curR = -1, curC = -1;
        // 没脸/没眼睛时不选格，避免视线归零后自动"选 5"
        bool aiming = tr.faceFound && gazeToCell(tr.gaze, curR, curC);
        // 简单防抖：连续 3 帧落在同一格才算数
        static int lastR = -1, lastC = -1, same = 0;
        if (aiming && curR == lastR && curC == lastC) same++;
        else { same = 0; lastR = curR; lastC = curC; }
        bool stable = aiming && same >= 3;

        // 视线调试：数值长期在 (-0.15,0.15) 说明停在待机区，要往格子方向看
        {
            char dbg[96];
            snprintf(dbg, sizeof(dbg), "gaze=(%.2f,%.2f)  cell=(%d,%d)%s",
                     tr.gaze.x, tr.gaze.y, curR, curC,
                     stable ? "  aiming" : "");
            cv::putText(canvas, dbg, cv::Point(10, 84),
                        cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);
        }

        int picked = drawGrid(canvas, grid, curR, curC, stable);

        // ---------- 任务5：密码输入 ----------
        // 宫格数字 1~9 对应密码按键；演示密码为 1234
        if (picked > 0) {
            if (passwordMode) {
                gate.inputDigit((char)('0' + picked));
                std::cout << "[KEY] " << picked << "  password=" << gate.entered() << "\n";
            } else {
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
        int key = cv::waitKey(30);

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
        if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
#endif

        if (key == 27 || key == 'q' || key == 'Q') break;      // ESC/Q 退出
        if (key == 'r' || key == 'R') gate.clear();             // 重输
        if (key == 'm' || key == 'M') {                         // 切换模式
            passwordMode = !passwordMode;
            gate.clear();
        }
        // 键盘数字路：与眼控同一入口，方便对比测试（仅密码模式）
        if (passwordMode && key >= '1' && key <= '9') {
            gate.inputDigit((char)key);
            std::cout << "[KEY-kbd] " << (char)key
                      << "  password=" << gate.entered() << "\n";
        }
    }
    return 0;
}
2.要点
1）GazeTracker
Haar 人脸 + 人眼检测；findPupil 用"暗像素质心法"（ROI 裁上方 20% 去眉毛 → 高斯模糊 5×5 → OTSU 反二值 → 开运算 → darkRatio∈[0.02,0.6] 过滤 → 矩质心）；视线 = 瞳孔在单眼框内相对位置；量程用自动历史极值（extX_/extY_ 初值 0.30f，遗忘 0.9995，保底 0.12f，×0.9）；EMA 平滑 0.6/0.4；丢眼 >15 帧回中。
2)PasswordGate
固定 4 位、满位自动明文比对，状态机 0/1/2。
3)main.cpp
摄像头自动挑选（均值 >30）、Win32 菜单栏、九宫格 gazeToCell(dead=0.35, idle=0.15)、连续 3 帧同格防抖、键盘 ESC/Q/R/M/数字键。
初版可运行，但实测暴露大量可用性问题，进入多轮迭代。
四、反馈与修改过程
1.反馈一
码主问题：程序不灵敏，对2识别困难
AI诊断：
三层排查——先加打印 rawDx/rawDy/extX_/extY_/gaze 定位是 raw 小还是 ext 大；
根因① extX_/extY_ 初值 0.30 太大且只升不降，遗忘 0.9995 要 ~1 分钟才衰减，启动瞬间把信号压死；
根因② findPupil 裁掉上方 20%，向上看瞳孔被裁；
根因③ 归一化基准是每帧 eye box，上下看互相抵消。建议：ext 初值改 0、遗忘改 0.98、y 下限 0.06；inner 保留上方；治本改 faceBox 归一化。
最终采纳：
• extX_/extY_ 初值 0.30f → 0.0f（GazeTracker.h）；
• findPupil 改为四周各裁 10%（非建议的"保留上方"具体数值，但方向一致）；
• 改用人脸中心归一化（faceCY = y + h*0.35，分母统一 faceBox.width*0.5f）；
2.反馈2
码主问题：看不到 7、8、9。
AI诊断：
先分清是"瞳孔没检出"还是"检出了但 raw.y 太小"。若 findPupil 失败（向下看瞳孔被下眼睑盖），改 inner 下边界留 15%、darkRatio 上限放宽到 0.75、m.m00 下限降到 8；若 pupil 在但 raw.y 小，给三方案：
A.上下分别记量程 extYUp_/extYDown_；
B.向下单独增益 gainY=1.6；
C.换 faceBox 归一化。另提醒检查 main.cpp 九宫格映射方向。
最终采纳：
• 换 faceBox 归一化（方案 C 方向）
3.反馈3
码主问题：直视屏幕落在6
AI 诊断： 系统性零偏，只有 x 偏（中间行右列）。先加打印看 pupil 数：pupil=1 是单眼问题，放宽 findPupil 阈值、两眼都检出才更新 gaze；pupil=2 还偏则加零偏校准。AI 给出做进 GazeTracker 类的方案：biasGaze_/biasValid_、calibrateCenter()/clearBias()、输出时 res.gaze -= biasGaze_（不改 smoothGaze_），main 绑 C 键或菜单，校准要求连续 30 帧方差小于阈值。强调修复顺序：先 findPupil → 再量程 → 最后校准。
最终采纳：
• 加了零偏校准，但做在 main.cpp 应用层（gazeBias/biasSet/doCalibrate），不是 GazeTracker 类内；
• 末版校准是单帧 gazeBias = tr.gaze。
4.反馈4 
码主问题：直视只能识别 3；没办法利用快捷键控制。
AI 诊断：
1）快捷键两个 bug 叠加：① 循环里每帧调全屏 setWindowProperty(WINDOW_FULLSCREEN)，吞键盘消息、盖菜单栏；② waitKey 未取低字节，key=='q' 偶尔匹配不上。→ 删循环内全屏、WINDOW_NORMAL + resizeWindow(960,720)、key = (rawKey==-1)? -1 : (rawKey & 0xFF)。
2）直视 3 是零偏（gaze.x>0.35 且 gaze.y<-0.35），gazeToCell 逻辑没错，调 dead/idle 救不了，必须减零点。→ 在 main 里加 gazeBias/biasSet、g = tr.gaze - gazeBias、C 键 + 菜单 IDM_CALIB、drawOverlay 加 gaze 参数、调试行加 [cal] 标记。 
最终采纳：
• 全部采纳，这条的 main.cpp 即末版。
5.反馈5 
码主问题：还是一直看 3；并给出 gaze=(0.58,-0.69) pupil=2 eyes=2。
AI 诊断：
 (0.58,-0.69) 正是 raw≈(0.19,-0.23) 被 ext=0.30 硬压出来（0.19/0.30×0.9≈0.57）。说明 raw 本身有偏移（内眼角/鼻影），且真实可动幅度很小被 ext 压扁。只改 main 校准不可行，必须让量程从真实值开始。建议：extX_/extY_ 初值改 0；.cpp 自动量程遗忘改 0.98、下限 ax=0.08/ay=0.06；main.cpp 加 kGazeGain=2.2、校准改采样 30 帧平均、加 A/D/W/S 微调、调试行显示 bias=(x,y)。
末版采纳：
• extX_/extY_ 初值 0.0f；
6.反馈 6
码主问题：往下看指 3、往上看指 6；后来直视屏幕指 9 了；往上看依旧不灵敏，无法看到2。
AI 诊断：在 main.cpp cv::Point2f g = tr.gaze; 下加 g.y = -g.y; 确认方向；若方向对，kGazeGain 2.2f → 1.5f。直视 9 是 gaze≈(0.58,0.69) 偏置没消，保持取反并做校准。往上看看不到 → "向上信号太弱"，gaze.y 往上顶多 -0.3，进上排需超 0.35 差一口气 → gazeToCell 的 dead 0.35f → 0.20f（不够再试 0.15，副作用中间列变窄可回调 0.25）。
最终采纳：
• dead = 0.20f；
• 这条 idle 仍是 0.15，末版 0.06 是后续改的。 
7.反馈 7
码主问题：只能看见 9；给出 [CAL] center=(0.683055,0.554015)、"0.84,0.32 是 9，按 C 会跑出很远"、"ext不在 process 里"。
AI 诊断： 主循环 g 做了 g.y=-g.y，但校准采样用的是 tr.gaze（未取反），calSum += tr.gaze 导致减偏置时 y 方向抵消错位。修复方向：校准采样改用 g；改多帧采样（30 帧平均）；根子是 extX_/extY_ 自动量程一直在变，同一姿势 gaze=raw/ext 持续漂移，校准永远追不上 → 冻结量程改固定 ax/ay（举例 0.20/0.15）；还不行用 A/D/W/S 微调。
最终采纳：
• 冻结量程改固定 ax=ay=0.10f，弃用 extX_/extY_ 自动更新（方向一致，数值是 0.10 不是 0.20/0.15）；
• 末版没有 g.y=-g.y，tr.gaze 即 g，不存在"采样未取反"问题。
8.反馈 8 
码主：视线识别一直在跳；现在可以识别 1/2/3/4/6，但视线落在 5 没有识别 5；后来"3 识别又困难了"。
AI 诊断：
1）"跳"：校准只取单帧，噪声帧把 bias 校歪；EMA 0.6/0.4 不够强。→ 30 帧采样校准、EMA 改 0.85/0.15；
2）"5识别不了"：dead=0.20 没问题（1/2/3/4/6 可证），问题在 idle=0.15 吃掉中心区——盯 5 时 gaze≈(0,0) 触发 |x|<0.15 && |y|<0.15 返回 false，5 永远选不中。→ idle 0.15f → 0.06f；
3）"3 困难"：3 是对角格，需 x>dead 且 y<-dead 同时满足，斜向分量天然小，卡在 0.20 边界抖动。→ 新增 deadDiag（0.13~0.14）对角格单独放宽，或用滞回。 
最终采纳：
• idle = 0.06f（末版 gazeToCell 签名即 dead=0.20f, idle=0.06f）
9.反馈9
码主问题：光照变化、眼镜反光、眨眼时瞳孔红点跳动或丢失。
AI 诊断： findPupil 每帧独立做 OTSU 阈值分割 + 连通域圆形度打分，帧间无关联。眨眼/反光帧分割失败就丢检，下一帧恢复时质心可能跳到别的暗块；单帧检测天然抖动，EMA 只能压不能补。光流利用帧间连续性，眨眼/反光短时丢失可由上一帧跟踪补上；快速大位移或遮挡时自动回退阈值检测，兼顾稳定与鲁棒。仅依赖 OpenCV 标准函数，无需额外模型文件。
最终采纳：
引入光流辅助跟踪，检测与跟踪互补
• GazeTracker.h：删除已弃用的 extX_/extY_ 死成员；新增 cv::Mat prevGray_、std::vector<cv::Point2f> prevPupils_、bool hasPrev_。
• GazeTracker.cpp process()：每只眼先按“眼框中心最近距离”在 prevPupils_ 中配对上一帧瞳孔（距离 < 眼框最大边×1.5，防跨眼错配），用 cv::calcOpticalFlowPyrLK（窗口 21×21、3 层）跟踪；跟踪成功且落点仍在当前眼框 info.box 内则采用，否则回退 findPupil。
• 帧末 prevGray_ = gray.clone()、prevPupils_ 记录本帧各眼瞳孔（无瞳孔记 (-1,-1)）；人脸丢失时 hasPrev_ = false 并清空，避免跨帧错配。
• 视线计算（人脸中心归一化）、固定量程 ax=ay=0.10f、EMA 0.6/0.4、丢眼 15 帧回中均不变。  
10.反馈10
码主问题： 参考菜单要求支持清除校准；自动评分要求无界面冒烟测试命令 --video data\test.avi --frames 120 --no-gui；本地 VS 编译出现 23 条警告需压到 0～5 个。
AI 诊断与修改：
1）菜单与快捷键补全：新增 IDM_CLEAR = 1006，模式菜单加“清除校准，恢复默认(&X)”，绑定 X 键，清除 biasSet/gazeBias；
2）冒烟测试支持：main() 参数解析新增 --frames N、--no-gui；无界面时不创建窗口/菜单，循环中只执行 tracker.process(frame)，达到指定帧数退出并打印 [INFO] processed frames: N；
3）编译警告：23 条警告全部来自 OpenCV 头文件（C26495/C6294/C6201/C26439/C6269），在三个源文件顶部加入 #pragma warning(disable: 6294 6269 26495 26439 6201) 屏蔽；
4）文档：更新 README.md 增加改进说明与冒烟命令，新增 REPORT.md 存放本报告。
最终采纳： 全部落地，自动评分项与演示项闭环。
五、末版代码与改动总览
1.改动总览
文件	        | 是否改动	 |      核心改动
GazeTracker.h   |	   有    |①新增 #include <vector>；② extX_/extY_ 初值0.30f→0.0f（配合弃用）;③新增光流状态prevGray_/prevPupils_/hasPrev_;④顶部警告屏蔽
GazeTracker.cpp	| 实质改动   |① findPupil：质心法→连通域+圆形度打分，裁上方20%→四周各裁10%，删 darkRatio/m.m00，改 area<15/aspect∈[0.4,2.5]；② 参考系：单眼框→人脸中心（faceCY=y+h*0.35，分母 faceBox.width*0.5f）；③ 量程：自动极值→固定 ax=ay=0.10f；④ 去掉 e.box.width<8；⑤ 新增光流辅助跟踪与回退
PasswordGate.h	|      无    |完全一致
PasswordGate.cpp|	   无	 |完全一致
main.cpp	    | 实质改动   |① C 键/菜单校准 IDM_CALIB；② X 键/菜单清除校准 IDM_CLEAR；③ dead 0.35→0.20、idle 0.15→0.06；④ drawOverlay 增 gaze 参数；⑤ WINDOW_NORMAL + 960×720；⑥ waitKey & 0xFF；⑦ --frames/--no-gui；⑧ #pragma 警告屏蔽、_CRT_SECURE_NO_WARNINGS、<cstdio>
2.源代码（末版）
1）GazeTracker.h
#pragma once
#pragma warning(disable: 6294 6269 26495 26439 6201)
#include <opencv2/opencv.hpp>
#include <vector>

struct EyeInfo {
    cv::Rect box;
    cv::Point2f pupil;
    bool hasPupil = false;
};

struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    cv::Point2f gaze = { 0.f, 0.f };
};

class GazeTracker {
public:
    bool load(const std::string& cascadeDir);
    TrackResult process(const cv::Mat& frame);

private:
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    cv::Point2f smoothGaze_{ 0.f, 0.f };
    int framesLostEyes_ = 0;

    // 光流辅助跟踪状态
    cv::Mat prevGray_;
    std::vector<cv::Point2f> prevPupils_;
    bool hasPrev_ = false;

    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut);
};
2）GazeTracker.cpp
#pragma warning(disable: 6294 6269 26495 26439 6201)
#include <opencv2/opencv.hpp>
#include "GazeTracker.h"

bool GazeTracker::load(const std::string& cascadeDir)
{
    bool okFace = faceCascade_.load(cascadeDir + "/haarcascade_frontalface_alt2.xml");
    bool okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye)
        okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut)
{
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 8 || roi.height < 8) return false;

    // 四周各裁 10%，保留上方避免向上看瞳孔被裁
    cv::Rect inner(roi.x + roi.width / 10, roi.y + roi.height / 10,
        roi.width * 8 / 10, roi.height * 8 / 10);
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 8 || inner.height < 8) return false;

    cv::Mat eye;
    cv::GaussianBlur(gray(inner), eye, cv::Size(3, 3), 0);

    cv::Mat bin;
    cv::threshold(eye, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);

    cv::Mat labels, stats, centroids;
    int ncomp = cv::connectedComponentsWithStats(bin, labels, stats, centroids, 8, CV_32S);
    int best = -1;
    double bestScore = -1;
    for (int i = 1; i < ncomp; i++) {
        int area = stats.at<int>(i, cv::CC_STAT_AREA);
        if (area < 15) continue;
        int w = stats.at<int>(i, cv::CC_STAT_WIDTH);
        int h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        if (w < 4 || h < 4) continue;
        float aspect = (float)w / h;
        if (aspect < 0.4f || aspect > 2.5f) continue;
        double score = area * (1.0 - std::fabs(aspect - 1.0));
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) return false;

    pupilOut.x = inner.x + (float)centroids.at<double>(best, 0);
    pupilOut.y = inner.y + (float)centroids.at<double>(best, 1);
    return true;
}

TrackResult GazeTracker::process(const cv::Mat& frame)
{
    TrackResult res;
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray, gray);

    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) {
        hasPrev_ = false;
        prevPupils_.clear();
        return res;
    }

    res.faceFound = true;
    res.faceBox = faces[0];

    cv::Rect upper(res.faceBox.x, res.faceBox.y,
        res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
        cv::Size(res.faceBox.width / 12, res.faceBox.height / 14));

    for (auto& e : eyes) {
        EyeInfo info;
        info.box = e + cv::Point(upper.x, upper.y);

        // 光流辅助跟踪，失败回退 findPupil
        bool tracked = false;
        if (hasPrev_ && !prevGray_.empty() &&
            prevGray_.size() == gray.size() && prevGray_.type() == gray.type()) {
            cv::Point2f boxCenter(info.box.x + info.box.width * 0.5f,
                                  info.box.y + info.box.height * 0.5f);
            int bestIdx = -1;
            float bestDist = 1e9f;
            for (size_t k = 0; k < prevPupils_.size(); ++k) {
                if (prevPupils_[k].x < 0) continue;
                float d = (float)cv::norm(prevPupils_[k] - boxCenter);
                if (d < bestDist) { bestDist = d; bestIdx = (int)k; }
            }
            float maxDist = std::max(info.box.width, info.box.height) * 1.5f;
            if (bestIdx >= 0 && bestDist < maxDist) {
                std::vector<cv::Point2f> p0{ prevPupils_[bestIdx] }, p1;
                std::vector<uchar> st;
                std::vector<float> err;
                cv::calcOpticalFlowPyrLK(prevGray_, gray, p0, p1, st, err,
                                         cv::Size(21, 21), 3);
                if (st.size() == 1 && st[0] && info.box.contains(p1[0])) {
                    info.pupil = p1[0];
                    info.hasPupil = true;
                    tracked = true;
                }
            }
        }
        if (!tracked)
            info.hasPupil = findPupil(gray, info.box, info.pupil);

        res.eyes.push_back(info);
    }

    prevGray_ = gray.clone();
    prevPupils_.clear();
    for (auto& e : res.eyes)
        prevPupils_.push_back(e.hasPupil ? e.pupil : cv::Point2f(-1.f, -1.f));
    hasPrev_ = true;

    // 瞳孔相对人脸中心归一化
    float gx = 0, gy = 0; int n = 0;
    float faceCX = res.faceBox.x + res.faceBox.width * 0.5f;
    float faceCY = res.faceBox.y + res.faceBox.height * 0.35f;
    for (auto& e : res.eyes) {
        if (!e.hasPupil) continue;
        float nx = (e.pupil.x - faceCX) / (res.faceBox.width * 0.5f);
        float ny = (e.pupil.y - faceCY) / (res.faceBox.width * 0.5f);
        gx += nx; gy += ny; ++n;
    }

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(gx / n, gy / n);
        const float ax = 0.10f;
        const float ay = 0.10f;
        raw.x = std::max(-1.f, std::min(1.f, raw.x / ax * 0.9f));
        raw.y = std::max(-1.f, std::min(1.f, raw.y / ay * 0.9f));

        smoothGaze_ = smoothGaze_ * 0.6f + raw * 0.4f;
    } else {
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.gaze = smoothGaze_;
    return res;
}
3）main.cpp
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


六、菜单实现与参考功能对照
本系统已实现基础菜单：文件→退出；模式→切换视线/密码模式（M）、重置密码（R）、校准视线中心（C）；帮助→关于。
参考实现中的“切换控制模式（H）”“引导式眼/头标定（K）”“清除标定回到自动量程（X）”“语音指导（V）”属于进阶扩展。本系统按“挑 2~3 个改进方向”的要求，选择实现了：
1. 标定方向：C 键/菜单单点零点校准；
2. 视线算法方向：人脸中心归一化、连通域+圆形度瞳孔检测、光流辅助跟踪；
3. 防抖与交互方向：EMA、连续 3 帧同格防抖、丢眼回中、快捷键/窗口修复。 
未选做头部姿态三通道（H）、5 点引导式标定（K）、语音指导（V）；若补 X 则写“已实现清除校准（X）”。


七、工程完善
1. 无界面冒烟测试支持（--frames / --no-gui）
要求执行：
EyeGazePassword.exe --video 
data\test.avi --frames 120 --no-gui
并在无界面环境下满足：级联加载成功、处理至少 10 帧、不出现 [ERROR]。为此在 main() 中扩展参数解析：
int maxFrames = -1;
bool noGui = false;
for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--camera" && i + 1 < argc) { camIndex = std::atoi(argv[++i]); camSpecified = true; }
    else if (arg == "--video" && i + 1 < argc) { videoPath = argv[++i]; }
    else if (arg == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
    else if (arg == "--no-gui") { noGui = true; }
}
窗口创建改为仅在非无界面模式执行：
if (!noGui) {
    cv::namedWindow(winMain, cv::WINDOW_NORMAL);
    cv::resizeWindow(winMain, 960, 720);
#ifdef _WIN32
    installMenu(winMain);
#endif
}
主循环增加帧数计数和 noGui 跳过绘制：
int frameCount = 0;
while (true) {
    if (maxFrames > 0 && frameCount >= maxFrames) break;
    cap >> frame;
    if (frame.empty()) break;
    frameCount++;

    cv::flip(frame, frame, 1);
    TrackResult tr = tracker.process(frame);
    if (noGui) continue;
    // 原绘制、九宫格、密码输入逻辑
}
std::cout << "[INFO] processed frames: " << frameCount << "\n";
冒烟运行时输出形如：
[INFO] cascades loaded from:
 ...
[INFO] using video data\test.avi
[INFO] processed frames: 120
且不弹出窗口、不卡在 waitKey，全程无 [ERROR]。

2. 编译警告清零
本地 Visual Studio 生成时出现 23 条警告，编号主要为 C26495、C6294、C6201、C26439、C6269，来源全部在 OpenCV 头文件（matx.inl.hpp、utility.hpp、warpers.hpp、lsh_table.h、matrix.h、async.hpp），不是本项目业务代码导致。
为同时适配本地 Debug 和自动评分的 Release x64，直接在三个源文件顶部加入源码级屏蔽：
#pragma warning(disable: 6294 6269 26495 26439 6201)

3. 文档与仓库规范
更新根目录 README.md，补充本次改进说明、C/X 校准操作、光流辅助跟踪说明，以及正常演示和 --frames 120 --no-gui 冒烟测试命令；
新增 REPORT.md，保存本实验报告；
不修改 .github/workflows/ 和 tools/grade.py。
八、演示
运行 EyeGazePassword.exe 后，自动选择非黑屏摄像头，窗口标题栏和 Win32 菜单栏正常显示。画面叠加人脸框、眼框、瞳孔红点、eyes=/pupil= 调试信息、视线十字和九宫格。按键与菜单操作如下：
• M / 菜单“切换 视线/密码 模式”：切换视线演示与密码输入；
• R / 菜单“重置密码”：清空已输入密码；
• C / 菜单“校准视线中心”：正视屏幕时记录当前视线为零点，控制台打印 [CAL] center=(x,y)，调试行出现 [cal]；
• X / 菜单“清除校准”：恢复默认零点，控制台打印 [CAL] cleared；
• 数字键 1~9：密码模式下作为键盘输入通道，与眼控同一入口；
• ESC 或 Q：退出程序。 
密码演示为 1234。密码模式下凝视九宫格数字约 1 秒（dwellFrames=25），进度条走满即选中，状态栏显示 ACCESS GRANTED 或 WRONG PASSWORD。
2. 冒烟测试结果
执行：
EyeGazePassword.exe --video
data\test.avi --frames 120 --no-gui
结果为：级联加载成功，读取视频 data\test.avi，累计处理 120 帧并输出 [INFO] processed frames: 120，无 [ERROR]，满足自动评分冒烟测试要求。
3. 实测效果
• 校准后可稳定识别 1、2、3、4、6；
• 中心格 5 受待机区与个体偏置影响，识别稳定性仍不如边缘格；
• 对角格 3 偶发识别困难，原因是 x/y 分量需同时超过 dead=0.20；
• 7、8、9 相比初版可达性提高；
• 光流跟踪启用后，眨眼、眼镜反光或短时丢检时瞳孔恢复更连续，快速转头或遮挡时会自动回退 findPupil。
九、总结与心得
本项目从首版可运行 demo 出发，围绕码主 10 轮真实实测反馈完成迭代，最终版核心变化包括：
1. 瞳孔检测：由暗区矩质心改为连通域 + 圆形度打分，减少睫毛、眼线、鼻影等暗块干扰，ROI 由裁上方 20% 改为四周各裁 10%，保护向上看时的瞳孔；
2. 参考系与量程：归一化基准由单眼框中心改为人脸中心，量程由自动历史极值改为固定 ax=ay=0.10f，消除同一坐姿下 gaze 尺度漂移；
3. 应用层校准：新增 C 键/菜单单点零点校准与 X 键/菜单清除校准，drawOverlay 与九宫格判定统一使用校准后视线；
4. 稳定性改进：新增 calcOpticalFlowPyrLK 光流辅助跟踪，检测与跟踪互补，失败时回退阈值检测；
5. 交互与工程完善：修复 waitKey 低字节判断与窗口菜单栏显示，调整 dead=0.20f、idle=0.06f，补齐无界面冒烟测试，源码级屏蔽 OpenCV 头文件警告，并完善 README/REPORT 文档。 
协作体会：AI 能快速产出可运行骨架和多个候选方案，但“哪条方案真正落地、落地后是否灵敏稳定”必须靠码主实测验证。码主通过提供 gaze=(0.58,-0.69)、pupil=2 eyes=2、[CAL] center=(0.683,0.554) 等具体数据，帮助定位了自动量程压信号、零偏和校准采样错位等根因，并在多轮方案中做出取舍；同时继续提出光流跟踪等算法级改进，使最终系统既能实际演示，也能通过自动编译、冒烟测试和文档要求。