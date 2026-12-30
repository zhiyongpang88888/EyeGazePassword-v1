#include "PasswordGate.h"
#include <random>
#include <sstream>
#include <iomanip>

static std::string randomSalt()
{
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(0, 255);
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (int i = 0; i < 16; ++i) oss << std::setw(2) << dist(gen);
    return oss.str();
}

PasswordGate::PasswordGate()
{
    loadFromFile();
}

bool PasswordGate::isLocked(int* remainSec) const
{
    auto now = std::chrono::steady_clock::now();
    if (now < lockUntil_) {
        if (remainSec) {
            *remainSec = static_cast<int>(
                std::chrono::duration_cast<std::chrono::seconds>(lockUntil_ - now).count()) + 1;
        }
        return true;
    }
    return false;
}

void PasswordGate::inputDigit(char d)
{
    if (state_ != 0) return;
    if (isLocked()) return;
    if (d < '0' || d > '9') return;

    if (buf_.size() < static_cast<size_t>(kLen))
        buf_.push_back(d);

    if (buf_.size() == static_cast<size_t>(kLen)) {
        if (verify()) {
            state_ = 1;
            failCount_ = 0;
        }
        else {
            state_ = 2;
            ++failCount_;
            if (failCount_ >= kMaxFail) {
                lockUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(kLockSeconds);
                std::cout << "\n[System] Too many failed attempts! Locked for "
                    << kLockSeconds << " seconds.\n";
            }
        }
    }
}

void PasswordGate::clear()
{
    buf_.clear();
    state_ = 0;
}

bool PasswordGate::verify() const
{
    std::string h = mini_sha256::sha256_hex(salt_ + buf_);
    return h == passwordHash_;
}

void PasswordGate::loadFromFile()
{
    std::ifstream fin(filePath_);
    if (fin.is_open()) {
        std::string line, s, h;
        while (std::getline(fin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto pos = line.find('=');
            if (pos == std::string::npos) continue;
            std::string k = line.substr(0, pos);
            std::string v = line.substr(pos + 1);
            if (k == "salt") s = v;
            else if (k == "hash") h = v;
        }
        if (!s.empty() && !h.empty()) {
            salt_ = s;
            passwordHash_ = h;
            return;
        }
    }

    salt_ = randomSalt();
    passwordHash_ = mini_sha256::sha256_hex(salt_ + "1234");
    saveToFile();
}

bool PasswordGate::saveToFile() const
{
    std::ofstream fout(filePath_, std::ios::trunc);
    if (!fout.is_open()) {
#ifdef _WIN32
        system("if not exist data mkdir data");
#else
        system("mkdir -p data");
#endif
        fout.open(filePath_, std::ios::trunc);
        if (!fout.is_open()) {
            std::cerr << "[Error] Cannot write password file: " << filePath_ << std::endl;
            return false;
        }
    }
    fout << "salt=" << salt_ << "\n";
    fout << "hash=" << passwordHash_ << "\n";
    return static_cast<bool>(fout);
}

void PasswordGate::changePassword(const std::string& newPwd)
{
    if (isLocked()) {
        std::cerr << "[Error] Password is locked, cannot change now.\n";
        return;
    }
    if (newPwd.size() != static_cast<size_t>(kLen)) {
        std::cerr << "[Error] New password must be 4 digits.\n";
        return;
    }
    for (char c : newPwd) {
        if (c < '0' || c > '9') {
            std::cerr << "[Error] New password must contain digits only.\n";
            return;
        }
    }

    salt_ = randomSalt();
    passwordHash_ = mini_sha256::sha256_hex(salt_ + newPwd);

    if (saveToFile())
        std::cout << "[System] Password changed successfully!\n";
    else
        std::cout << "[Warning] Password updated in memory, but failed to write to file.\n";

    clear();
    failCount_ = 0;
}