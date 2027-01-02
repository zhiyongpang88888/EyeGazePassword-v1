// EyeGazePassword - 课设 demo 主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 头+眼融合控制 / 密码输入
// 按键：ESC或Q退出，R重新输入密码，M切换模式，H切换控制模式(融合/眼睛/头部)，
//       C重置头部中立位，P开关头部转角项
// 菜单：文件-退出；模式-切换/重置/控制模式；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include <fstream>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"
#include "PupilLocator.h"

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
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 1 秒即选中。\n"
                L"K 键开始引导式标定：先眼 5 点，再头 5 点；全程有语音提示，结果自动保存。\n"
                L"C 键重取零位，X 键清除标定回到自动量程，V 键开关语音指导。\n"
                L"默认是「头+眼融合」控制：转头/移头和转眼都能选格；\n"
                L"H 键切换 融合 / 只用眼睛 / 只用头部。\n"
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
    AppendMenuW(hMode, MF_STRING, IDM_CALIB,    L"开始眼/头引导式标定(&K)");
    AppendMenuW(hMode, MF_STRING, IDM_CLEARCAL, L"清除标定，回到自动量程(&X)");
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

// 控制模式显示名 / 循环切换
static const char* ctrlName(ControlMode m)
{
    switch (m) {
    case ControlMode::EyeOnly:  return "EYE ONLY";
    case ControlMode::HeadOnly: return "HEAD ONLY";
    case ControlMode::Relative: return "RELATIVE";
    default:                    return "FUSED";
    }
}
static ControlMode nextCtrl(ControlMode m)
{
    return (ControlMode)(((int)m + 1) % 4);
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

// 合成一只眼睛（160x64），pc 为瞳孔中心真值；用于 --pupil-test 离线评测瞳孔定位。
static cv::Mat makeSyntheticEye(const cv::Point& pc, double noiseSigma, int seed)
{
    const int W = 160, H = 64;
    const int kIrisR = 17, kPupilR = 7;
    cv::Mat img(H, W, CV_8UC3, cv::Scalar(205, 195, 185));            // 皮肤
    cv::ellipse(img, cv::Point(W / 2, H / 2), cv::Size(68, 24), 0, 0, 360,
                cv::Scalar(240, 240, 245), cv::FILLED, cv::LINE_AA);  // 巩膜
    cv::circle(img, pc, kIrisR, cv::Scalar(120, 70, 40), cv::FILLED, cv::LINE_AA);  // 虹膜
    cv::circle(img, pc, kPupilR, cv::Scalar(25, 25, 25), cv::FILLED, cv::LINE_AA);  // 瞳孔
    cv::circle(img, cv::Point(pc.x - 3, pc.y - 3), 2, cv::Scalar(255, 255, 255),
               cv::FILLED, cv::LINE_AA);                              // 高光
    img(cv::Rect(0, 0, W, 10)) *= 0.55;                               // 上眼睑阴影
    for (int y = 10; y < 16; ++y)
        img(cv::Rect(0, y, W, 1)) *= 1.0 - 0.08 * (16 - y);
    if (noiseSigma > 0) {
        cv::Mat noise(img.size(), CV_8UC3);
        cv::RNG rng((uint64_t)seed * 2654435761u + 12345u);
        rng.fill(noise, cv::RNG::NORMAL, 0, noiseSigma);
        cv::add(img, noise, img);
    }
    return img;
}

// --pupil-test：用合成眼睛图评测 PupilLocator（Hough 圆）的定位误差。
// 5x5 瞳孔位置网格 × 3 档噪声（0/6/12 灰度级）× 每位置 3 次，完整共 225 例。
static int runPupilTest()
{
    PupilLocator locator;
    const int offs[5] = { -24, -12, 0, 12, 24 };
    const double noiseLevels[3] = { 0.0, 6.0, 12.0 };
    const int repeats = 3;
    // 不加噪声档位（25 个位置 x 3 次）即可体现精度；加噪声档位很慢（NL-means），
    // 仅在需要完整评测时由环境变量 PUPIL_TEST_FULL=1 打开
    const bool full = std::getenv("PUPIL_TEST_FULL") != nullptr;
    const int nNoise = full ? 3 : 1;
    double sumErr = 0, maxErr = 0;
    int nOk = 0, nTotal = 0, nHough = 0;
    for (int dy : offs) {
        for (int dx : offs) {
            cv::Point pc(160 / 2 + dx, 64 / 2 + dy);
            for (int n = 0; n < nNoise; ++n) {
                for (int k = 0; k < repeats; ++k) {
                    cv::Mat eye = makeSyntheticEye(pc, noiseLevels[n], dx * 31 + dy * 7 + k * 13);
                    PupilResult r = locator.locate(eye);
                    ++nTotal;
                    if (!r.found) continue;
                    ++nOk;
                    if (r.viaHough) ++nHough;
                    double e = std::hypot(r.center.x - pc.x, r.center.y - pc.y);
                    sumErr += e;
                    if (e > maxErr) maxErr = e;
                }
            }
        }
    }
    std::cout << "[PUPIL-TEST] method=Hough  cases=" << nTotal << "  found=" << nOk
              << "  avgErr=" << (nOk ? sumErr / nOk : 0.0) << " px"
              << "  maxErr=" << maxErr << " px  viaHough=" << nHough << "\n";
    return nOk == nTotal ? 0 : 1;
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
    bool pupilTest = false;     // --pupil-test：离线评测瞳孔定位后退出
    std::string controlMode;    // --control fused|eye|head|relative：启动时的控制模式
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc)      { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc)  { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--calibrate")              { autoCalib = true; }
        else if (a == "--loop")                   { loopVideo = true; }
        else if (a == "--no-gui")                 { noGui = true; }
        else if (a == "--pupil-test")             { pupilTest = true; }
        else if (a == "--control" && i + 1 < argc) { controlMode = argv[++i]; }
    }
    if (pupilTest)
        return runPupilTest();

    GazeTracker tracker;
    if (controlMode == "relative")     tracker.setControlMode(ControlMode::Relative);
    else if (controlMode == "eye")     tracker.setControlMode(ControlMode::EyeOnly);
    else if (controlMode == "head")    tracker.setControlMode(ControlMode::HeadOnly);
    else if (controlMode == "fused")   tracker.setControlMode(ControlMode::Fused);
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
    bool passwordMode = false;
    int calibCooldown = 0;   // 标定结束后短暂禁止选格，避免残留视线误选
    int calibToast = 0;      // “标定完成”提示持续时间（帧）

    // ---------- RELATIVE 模式：中性位置标定（移植自本地项目的 2.5s 中性标定） ----------
    bool neutralCalibActive = false;   // 是否正在采集中性位置
    float neutralTimer = 0.0f;         // 已采集时长（秒）
    const float kNeutralDuration = 2.5f;   // 自然坐姿保持 2.5 秒

    // --control relative 启动且中性位还没标过（没有 calibration.yml 中的中性位）：自动开始标定
    if (tracker.controlMode() == ControlMode::Relative && !tracker.neutralCalibrated()) {
        tracker.beginNeutralCalibration();
        neutralCalibActive = true;
        neutralTimer = 0.0f;
        std::cout << "[NEUTRAL] calibrating: sit naturally for 2.5s\n" << std::flush;
    }
    std::cout << "[INFO] control mode: " << ctrlName(tracker.controlMode()) << "\n";

    cv::Mat frame;
    int frameNo = 0;
    double tPrev = (double)cv::getTickCount();   // 上一帧时间戳（算 dt 用）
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

        // ---------- RELATIVE 模式：中性位置采集（自然坐姿保持 2.5s） ----------
        {
            double tNow = (double)cv::getTickCount();
            float dt = (float)((tNow - tPrev) / cv::getTickFrequency());
            tPrev = tNow;
            if (dt < 0 || dt > 0.5f) dt = 1.0f / 30.0f;

            if (neutralCalibActive) {
                if (!tr.faceFound) {
                    neutralTimer = 0.0f;                    // 丢脸：重新计时
                } else {
                    tracker.addNeutralSample(tr.relSignal);
                    neutralTimer += dt;
                }
                if (neutralTimer >= kNeutralDuration) {
                    tracker.finishNeutralCalibration();
                    neutralCalibActive = false;
                    std::cout << "[NEUTRAL] calibrated: signal=("
                              << tracker.neutralSignal().x << ", " << tracker.neutralSignal().y
                              << ")  gain=" << tracker.relativeGain() << "\n" << std::flush;
                    tracker.saveCalibration(calibPath);   // 中性位置一并落盘
                }
            }
        }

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

        // RELATIVE 模式且标定中：不选格，等中性位采集完成
        bool relCalibrating = neutralCalibActive;
        int curR = -1, curC = -1;
        // 标定中/冷却期不选格；没脸时不选格，避免视线归零后自动"选 5"
        bool aiming = !tracker.isCalibrating() && !relCalibrating && calibCooldown <= 0
                   && tr.faceFound && gazeToCell(tr.gaze, curR, curC);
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
            snprintf(dbg, sizeof(dbg), "cell=(%d,%d)  Ctrl:%s  pose:%s",
                     curR, curC, ctrlName(tracker.controlMode()),
                     tracker.poseEnabled() ? (tr.poseFresh ? "on" : "hold") : "off");
            cv::putText(canvas, dbg, cv::Point(10, 106),
                        cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);
            // RELATIVE 模式：显示归一化信号、中性位与增益（+/- 调灵敏度，N/C 重标）
            if (tracker.controlMode() == ControlMode::Relative) {
                snprintf(dbg, sizeof(dbg), "relSig=(%.3f,%.3f)  neutral=(%.3f,%.3f)  gain=%.2f%s",
                         tr.relSignal.x, tr.relSignal.y,
                         tracker.neutralSignal().x, tracker.neutralSignal().y,
                         tracker.relativeGain(),
                         tracker.neutralCalibrated() ? "" : "  (N to calibrate)");
                cv::putText(canvas, dbg, cv::Point(10, 128),
                            cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 255, 0), 1);
            }

            // 原始值与标定状态：调眼/头标定时看这一行
            snprintf(dbg, sizeof(dbg), "rawEye=(%.2f,%.2f) rawHead=(%.2f,%.2f) calib=%s voice=%s%s",
                     tr.rawEye.x, tr.rawEye.y, tr.rawHead.x, tr.rawHead.y,
                     calibStateName(tracker), voice.enabled() ? "ON" : "OFF",
                     tracker.isCalibrating() ? "  CALIBRATING" : "");
            cv::putText(canvas, dbg, cv::Point(10, 148),
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            const CalibData& cd = tracker.calibration();
            if (cd.eyeValid || cd.headValid) {
                snprintf(dbg, sizeof(dbg), "eScale=(%.2f,%.2f)  hScale=(%.2f,%.2f)",
                         cd.eyeScale.x, cd.eyeScale.y, cd.headScale.x, cd.headScale.y);
                cv::putText(canvas, dbg, cv::Point(10, 168),
                            cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            }
        }

        int picked = drawGrid(canvas, grid, curR, curC, stable);
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);
        // RELATIVE 模式中性位标定：进度提示（自然坐姿保持 2.5s）
        if (neutralCalibActive) {
            float p = std::min(1.0f, neutralTimer / kNeutralDuration);
            cv::rectangle(canvas, cv::Rect(30, canvas.rows - 80, canvas.cols - 60, 20),
                          cv::Scalar(80, 80, 80), 2);
            cv::rectangle(canvas, cv::Rect(30, canvas.rows - 80, (int)((canvas.cols - 60) * p), 20),
                          cv::Scalar(0, 255, 0), cv::FILLED);
            cv::putText(canvas, "NEUTRAL CALIBRATION - sit naturally, face the screen...",
                        cv::Point(30, canvas.rows - 90), cv::FONT_HERSHEY_SIMPLEX, 0.6,
                        cv::Scalar(0, 255, 255), 2, cv::LINE_AA);
        }

        // ---------- 任务5：密码输入 ----------
        // 宫格数字 1~9 对应密码按键；演示密码为 1234
        if (picked > 0 && !tracker.isCalibrating() && !neutralCalibActive) {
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
        if (g_menuCmd == 7) { toggleVoice(); g_menuCmd = 0; }
        if (g_menuCmd == 5) {                                    // 开始引导式标定
            if (!tracker.isCalibrating()) {
                tracker.startCalibration();
                std::cout << "[CALIB] started: 5 eye points, then 5 head points\n";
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
                // 切到 RELATIVE 且还没标过中性位置：自动开始 2.5s 中性位标定
                if (tracker.controlMode() == ControlMode::Relative && !tracker.neutralCalibrated()) {
                    tracker.beginNeutralCalibration();
                    neutralCalibActive = true;
                    neutralTimer = 0.0f;
                    std::cout << "[NEUTRAL] calibrating: sit naturally for 2.5s\n" << std::flush;
                }
                g_menuCmd = 0;
            }
            if (g_menuCmd == 4) {                                // 重取零位/中立位
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
                g_menuCmd = 0;
            }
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
            // 中性位标定中：ESC 只取消中性位标定（不退出程序）
            if (neutralCalibActive && key == 27) {
                neutralCalibActive = false;
                neutralTimer = 0.0f;
                tracker.beginNeutralCalibration();     // 清掉半截采样
                tracker.resetRelativeSmooth();
                std::cout << "[NEUTRAL] cancelled\n" << std::flush;
                key = -1;
            }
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
            if (key == 'r' || key == 'R') gate.clear();          // 重输
            if (key == 'm' || key == 'M') {                      // 切换 视线/密码 模式
                passwordMode = !passwordMode;
                gate.clear();
            }
            if (key == 'h' || key == 'H') {                      // 切换控制模式：融合/眼睛/头部/相对
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
                // 切到 RELATIVE 且还没标过中性位置：自动开始 2.5s 中性位标定
                if (tracker.controlMode() == ControlMode::Relative && !tracker.neutralCalibrated()) {
                    tracker.beginNeutralCalibration();
                    neutralCalibActive = true;
                    neutralTimer = 0.0f;
                    std::cout << "[NEUTRAL] calibrating: sit naturally for 2.5s\n" << std::flush;
                }
            }
            if (key == 'c' || key == 'C') {                      // 重取零位
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
                // RELATIVE 模式下 C 也重取中性位置
                if (tracker.controlMode() == ControlMode::Relative) {
                    tracker.beginNeutralCalibration();
                    neutralCalibActive = true;
                    neutralTimer = 0.0f;
                    std::cout << "[NEUTRAL] recalibrating: sit naturally for 2.5s\n" << std::flush;
                }
            }
            if (key == 'n' || key == 'N') {                      // 开始中性位置标定（RELATIVE 模式）
                tracker.beginNeutralCalibration();
                neutralCalibActive = true;
                neutralTimer = 0.0f;
                std::cout << "[NEUTRAL] calibrating: sit naturally for 2.5s\n" << std::flush;
            }
            if (key == '+' || key == '=') {                      // RELATIVE 模式增益 +
                tracker.setRelativeGain(tracker.relativeGain() + 0.25f);
                std::cout << "[NEUTRAL] gain=" << tracker.relativeGain() << "\n";
            }
            if (key == '-') {                                    // RELATIVE 模式增益 -
                tracker.setRelativeGain(tracker.relativeGain() - 0.25f);
                std::cout << "[NEUTRAL] gain=" << tracker.relativeGain() << "\n";
            }
            if (key == 'p' || key == 'P') {                      // 头部转角项开关（调符号用）
                tracker.setPoseEnabled(!tracker.poseEnabled());
                std::cout << "[HEAD] pose term " << (tracker.poseEnabled() ? "ON" : "OFF") << "\n";
            }
            // 键盘数字路：与眼控同一入口，方便对比测试（仅密码模式）
            if (passwordMode && key >= '1' && key <= '9') {
                gate.inputDigit((char)key);
                std::cout << "[KEY-kbd] " << (char)key
                          << "  password=" << gate.entered() << "\n";
            }
        }
    }
    std::cout << "[INFO] processed " << frameNo << " frames\n";
    return 0;
}
