#pragma once
#include <string>
#include <ctime>

class PasswordGate {
public:
    static const int kLen = 4;
    // 接收从 config.ini 读来的 default_pin
    explicit PasswordGate(const std::string& defaultPin = "1234");

    void inputDigit(char d);
    void clear();

    int state() const;
    const std::string& entered() const { return buf_; }
    int lockRemainSec() const;

private:
    bool verify(const std::string& pin) const;
    void loadOrInitFile(const std::string& defaultPin);
    void saveFile(const std::string& salt, const std::string& hash);

    std::string buf_;
    std::string salt_;
    std::string storedHash_;
    int state_ = 0;
    int failedAttempts_ = 0;
    time_t lockUntil_ = 0;
    static const int kMaxAttempts = 3;
    static const int kLockSeconds = 10;
};