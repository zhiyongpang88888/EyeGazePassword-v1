#include "PasswordGate.h"
#include "Sha256.h"
#include <fstream>
#include <iostream>
#include <cstdlib>

PasswordGate::PasswordGate(const std::string& defaultPin) {
    loadOrInitFile(defaultPin);
}

void PasswordGate::loadOrInitFile(const std::string& defaultPin) {
    std::ifstream fin("pin.dat");
    if (fin >> salt_ >> storedHash_) return;

    // 如果 pin.dat 不存在，使用 config.ini 中的 defaultPin 初始化
    salt_ = std::to_string(std::rand());
    storedHash_ = sha256(salt_ + defaultPin);
    saveFile(salt_, storedHash_);
    std::cout << "[SEC] pin.dat 初始化成功，默认密码: " << defaultPin << "\n";
}

void PasswordGate::saveFile(const std::string& salt, const std::string& hash) {
    std::ofstream fout("pin.dat");
    fout << salt << "\n" << hash << "\n";
}

int PasswordGate::lockRemainSec() const {
    time_t now = time(nullptr);
    if (state_ == 3 && now < lockUntil_) return (int)(lockUntil_ - now);
    return 0;
}

int PasswordGate::state() const {
    if (state_ == 3 && time(nullptr) >= lockUntil_) {
        const_cast<PasswordGate*>(this)->state_ = 0;
        const_cast<PasswordGate*>(this)->failedAttempts_ = 0;
        const_cast<PasswordGate*>(this)->buf_.clear();
    }
    return state_;
}

void PasswordGate::inputDigit(char d) {
    if (state() != 0) return;
    if (buf_.size() < (size_t)kLen) buf_.push_back(d);

    if (buf_.size() == (size_t)kLen) {
        if (verify(buf_)) {
            state_ = 1;
            failedAttempts_ = 0;
        }
        else {
            state_ = 2;
            failedAttempts_++;
            if (failedAttempts_ >= kMaxAttempts) {
                state_ = 3;
                lockUntil_ = time(nullptr) + kLockSeconds;
            }
        }
    }
}

void PasswordGate::clear() {
    if (state() == 3) return;
    buf_.clear();
    state_ = 0;
}

bool PasswordGate::verify(const std::string& pin) const {
    return sha256(salt_ + pin) == storedHash_;
}