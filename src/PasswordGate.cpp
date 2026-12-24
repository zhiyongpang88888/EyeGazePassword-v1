#include "PasswordGate.h"

void PasswordGate::inputDigit(char d)
{
    if (state_ != 0) return; // 已有结果，先 clear()
    if (buf_.size() < (size_t)kLen) buf_.push_back(d);
    if (buf_.size() == (size_t)kLen)
        state_ = verify() ? 1 : 2;
}

void PasswordGate::backspace()
{
    if (!buf_.empty()) buf_.pop_back();
    state_ = 0;   // 退格后回到“未判定”，可继续输入或重新校验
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
