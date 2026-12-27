#include "PasswordGate.h"
#include "PasswordHash.h"

bool PasswordGate::isValidPin(const std::string& p) const
{
    if (p.size() != (size_t)kLen) return false;
    for (char c : p)
        if (c < '0' || c > '9') return false;
    return true;
}

bool PasswordGate::loadOrCreate(const std::string& path)
{
    credPath_ = path;
    std::string h;
    if (loadCredentialFile(path, salt_, h)) {
        hash_ = h;                          // 已有密码文件：直接加载
        return true;
    }
    // 首次运行：以默认密码 1234 生成加盐哈希并落盘
    return setPassword("1234");
}

bool PasswordGate::setPassword(const std::string& newPin)
{
    if (!isValidPin(newPin)) return false;
    salt_ = makeSalt();                     // 每次改密码都换新盐
    hash_ = hashPin(salt_, newPin);
    if (!credPath_.empty() && !saveCredentialFile(credPath_, salt_, hash_))
        return false;
    resetAttempts();
    return true;
}

bool PasswordGate::checkPin(const std::string& pin) const
{
    return isValidPin(pin) && hashPin(salt_, pin) == hash_;
}

bool PasswordGate::changePassword(const std::string& oldPin, const std::string& newPin)
{
    if (!isValidPin(newPin) || !checkPin(oldPin)) return false;  // 旧密码必须正确
    return setPassword(newPin);
}

void PasswordGate::inputDigit(char d)
{
    if (state_ != 0) return;                  // 已有结果，须先 clear()
    if (d < '0' || d > '9') return;           // 严格限定数字
    if (buf_.size() < (size_t)kLen) buf_.push_back(d);
    if (buf_.size() == (size_t)kLen) {
        if (verify()) {
            state_ = 1;
            failed_ = 0;
        } else {
            state_ = 2;
            if (++failed_ >= kMaxAttempts) state_ = 3;  // 连续错误 3 次锁定
        }
    }
}

void PasswordGate::clear()
{
    buf_.clear();
    if (state_ != 3) state_ = 0;              // 锁定时 clear 不解锁
}

void PasswordGate::resetAttempts()
{
    buf_.clear();
    state_ = 0;
    failed_ = 0;
}

bool PasswordGate::verify() const
{
    if (buf_.size() != (size_t)kLen || hash_.empty()) return false;
    return hashPin(salt_, buf_) == hash_;
}
