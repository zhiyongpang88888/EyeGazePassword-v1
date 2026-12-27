#pragma once
#include <string>

// 密码缓冲与校验状态机（加盐 SHA-256 持久化版）
// 状态：0=输入中 1=正确 2=错误 3=锁定
class PasswordGate {
public:
    static const int kLen = 4;              // 密码长度
    static constexpr int kMaxAttempts = 3;  // 最大错误次数（码主改进 E5）

    void inputDigit(char d);
    void clear();
    void resetAttempts();                   // 解锁并清空错误计数
    int  state() const { return state_; }
    const std::string& entered() const { return buf_; }

    // [改密码功能] 从 data/password.txt 加载 salt:hash；
    // 文件不存在时以默认密码 1234 生成加盐哈希并落盘，返回 true
    bool loadOrCreate(const std::string& path);
    // [改密码功能] 修改密码：校验旧密码正确后，生成新盐+新哈希并写回文件
    bool changePassword(const std::string& oldPin, const std::string& newPin);
    // [改密码功能] 直接设置新密码（命令行 --set-password 用，不需旧密码）
    bool setPassword(const std::string& newPin);
    // [改密码功能] 仅校验某 4 位密码是否正确（改密码向导第 1 步用）
    bool checkPin(const std::string& pin) const;
    // 当前密码文件路径（供 main 提示）
    const std::string& credPath() const { return credPath_; }

private:
    bool verify() const;                    // 校验 buf_ 是否与当前哈希匹配
    bool isValidPin(const std::string& p) const;

    std::string buf_;
    std::string salt_;                      // 随机盐
    std::string hash_;                      // SHA-256(salt + ":" + pin)
    std::string credPath_;                  // data/password.txt
    int state_ = 0;
    int failed_ = 0;                        // 连续错误次数
};
