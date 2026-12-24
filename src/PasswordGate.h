#pragma once
#include <chrono>
#include <string>

// 【任务5】密码输入 + 密码安全
//
// 相比原 demo 的改进：
//   1. 密码不再写死在源码里：存 data/password.txt，内容为 "salt=..." + "hash=..."，
//      hash = SHA-256(salt + 密码)，只存加盐哈希，不存明文；
//   2. 输满 4 位后不再自动校验，需要回车 / 眨眼确认（避免视线误选直接提交）；
//   3. 支持退格删除最后一位；
//   4. 连续输错 lockAttempts 次后锁定 lockSeconds 秒，期间拒绝输入；
//   5. 支持运行时修改密码（--set-password），重新生成盐并写回文件。
class PasswordGate {
public:
    static const int kLen = 4; // 固定 4 位密码

    struct Options {
        int lockAttempts = 3;              // 连续输错多少次锁定
        int lockSeconds = 30;              // 锁定秒数
        std::string filePath = "data/password.txt";
    };

    // 初始化：读取密码文件；文件不存在/损坏时用默认密码 "1234" 并尝试写一份新文件
    bool init(const Options& opt);

    void inputDigit(char d);   // 追加一位数字（0-9），满 4 位后等待确认
    void backspace();          // 删除最后一位
    void submit();             // 确认（回车 / 眨眼）：校验；已有结果时相当于重新开始
    void clear();              // 清空当前输入和结果（不解除锁定）

    int state() const { return state_; }          // 0=输入中 1=正确 2=错误
    bool isComplete() const { return buf_.size() >= (size_t)kLen; }
    bool locked() const;                           // 当前是否在锁定中
    int lockSecondsLeft() const;                   // 锁定剩余秒数（向上取整）
    int failedAttempts() const { return failed_; }
    int maxAttempts() const { return opt_.lockAttempts; }
    bool usedDefaultPassword() const { return usedDefault_; }
    const std::string& filePath() const { return filePath_; }
    const std::string& entered() const { return buf_; }

    // 修改密码：生成新的随机盐并写回密码文件；失败返回 false（内存中的密码不变）
    bool setNewPassword(const std::string& pw);

private:
    void refreshLock();            // 锁定到期后重置错误计数
    bool verify() const;           // 用当前输入比对加盐哈希
    bool loadFile();               // 解析 salt/hash
    bool saveFile();               // 写回 salt/hash
    static std::string randomSaltHex();

    Options opt_;
    std::string filePath_;
    std::string saltHex_;          // 16 字节盐的十六进制（32 字符）
    std::string hashHex_;          // SHA-256(salt + password) 的十六进制（64 字符）
    std::string buf_;              // 当前输入
    int state_ = 0;
    int failed_ = 0;
    bool usedDefault_ = false;
    std::chrono::steady_clock::time_point lockUntil_{};
};
