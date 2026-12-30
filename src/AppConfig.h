#pragma once
#include <string>

// 运行参数（从 data/config.ini 读取；缺省值即原 demo 里写死的常量）
// 未找到配置文件时会用缺省值，并尝试在 data/config.ini 生成一份带注释的模板。
struct AppConfig {
    // ---- 九宫格 ----
    float gazeDead = 0.35f;       // 左右/上下分界（|x| 或 |y| 大于它才到边缘格）
    float gazeIdle = 0.15f;       // 中央待机区半径（两个轴都小于它时不算在看格子）
    float gazeSensitivity = 2.0f; // 视线灵敏度倍率：控制量乘以它再判格，越大越容易够到边缘格
    int dwellFrames = 25;         // 凝视多少帧算"选中"（约 1 秒 @25fps）
    int stableFrames = 3;         // 连续落在同一格多少帧才开始计凝视

    // ---- 眨眼确认 ----
    bool blinkEnabled = true;
    int blinkMinClosedFrames = 4;  // 瞳孔连续丢失至少这么多帧才判为眨眼
    int blinkMaxClosedFrames = 30; // 超过这么多帧视为长时间闭眼/丢失，不触发确认
    int blinkCooldownMs = 700;     // 两次眨眼确认的最小间隔（毫秒）

    // ---- 密码 ----
    int passwordLockAttempts = 3;  // 连续输错多少次后锁定
    int passwordLockSeconds = 30;  // 锁定多少秒
    std::string passwordFile = "data/password.txt";

    std::string configPath;        // 实际读取到的配置文件路径（空 = 使用缺省值）

    // 读取配置。configPath 为空时依次尝试 data/、../data/、../../data/ 下的 config.ini；
    // 找到就用，找不到就用缺省值并尝试写一份模板到 data/config.ini。
    // 返回实际读取的路径（可能为空）。
    std::string load(const std::string& configPath = "");
};
