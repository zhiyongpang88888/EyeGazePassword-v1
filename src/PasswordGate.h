#pragma once
#include <string>
#include <fstream>
#include <iostream>
#include <chrono>
#include "Sha256.h"

// 【任务5】密码输入（改进版 E5）
// 密码以 salt + SHA-256 hash 存储在 data/password.cfg
// 连续错误 3 次锁定 30 秒（非阻塞，不卡视频循环）
class PasswordGate {
public:
    static const int kLen = 4;
    static const int kMaxFail = 3;
    static const int kLockSeconds = 30;

    PasswordGate();

    void inputDigit(char d);
    void clear();

    int state() const { return state_; }
    const std::string& entered() const { return buf_; }

    // 是否处于锁定状态；remainSec 返回剩余秒数（可选）
    bool isLocked(int* remainSec = nullptr) const;

    // 修改密码（同时覆盖写入 data/password.cfg）
    void changePassword(const std::string& newPwd);

private:
    bool verify() const;
    void loadFromFile();
    bool saveToFile() const;

    std::string buf_;
    std::string salt_;
    std::string passwordHash_;
    int state_ = 0;
    int failCount_ = 0;
    std::chrono::steady_clock::time_point lockUntil_{};

    const std::string filePath_ = "data/password.cfg";
};