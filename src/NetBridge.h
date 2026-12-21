#pragma once
#include <opencv2/opencv.hpp>
#include <memory>
#include <string>
#include <vector>

// 桌面端每帧发布给手机远程端的状态快照。
// 字段全部是固定 ASCII 文本或数值，NetBridge 负责拼成 JSON。
struct NetStatus {
    int frameNo = 0;
    double fps = 0.0;
    bool faceFound = false;
    int eyes = 0;
    int pupils = 0;
    cv::Point2f gaze{0.f, 0.f};      // 防抖滤波后的视线 [-1,1]
    cv::Point2f rawCtl{0.f, 0.f};    // 融合后的原始控制量 [-1,1]
    int cellR = -1;
    int cellC = -1;
    bool stable = false;
    int progress = 0;
    int dwellFrames = 25;
    bool passwordMode = false;
    std::string pinMask;
    int pwState = 0;                 // 0 未完成，1 正确，2 错误
    bool blinkEnabled = true;
    bool blinkEvent = false;
    std::string filter = "ONE-EURO";
    std::string control = "FUSED";
    std::string calibState = "AUTO";
    bool calibrating = false;
    bool calibHeadPhase = false;
    bool calibPreparing = false;
    int calibStep = 0;
    int calibTotal = 0;
    float calibProgress = 0.f;
    float calibRms = 0.f;
    bool eyeGridValid = false;
};

// 桌面端轻量 HTTP 桥（WinSock，无第三方依赖）：
//   GET /                 手机端网页（九宫格、密码、按钮、实时画面）
//   GET /api/status       当前状态 JSON
//   GET /api/cmd?c=...    远程指令（mode/reset/calib/recenter/filter/blink/digit1..9 ...）
//   GET /frame.jpg        最新一帧 JPEG 快照（由主循环按需编码，平时零开销）
//
// 所有网络访问都在后台线程；状态与指令通过互斥锁/队列与主循环交换。
class NetBridge {
public:
    NetBridge();
    ~NetBridge();

    NetBridge(const NetBridge&) = delete;
    NetBridge& operator=(const NetBridge&) = delete;

    // port=0 表示由系统分配端口。成功返回 true。
    bool start(int port);
    void stop();
    bool running() const;
    int port() const;

    // 主循环每帧调用：更新状态、按需编码当前画面。
    void publishStatus(const NetStatus& s);
    void serviceFrame(const cv::Mat& canvas);

    // 取出并清空自上次调用以来收到的远程指令。
    std::vector<std::string> takeCommands();

    // 本机可用的 http://<ip>:<port>/ 地址（供控制台打印/手机输入）。
    std::vector<std::string> localUrls() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
