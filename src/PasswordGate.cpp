#include "PasswordGate.h"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <random>
#include <vector>

namespace {

// ---------------- 精简 SHA-256（FIPS 180-4），不依赖 OpenSSL ----------------
const uint32_t kShaK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

std::string sha256Hex(const std::string& data)
{
    uint32_t h[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };

    std::vector<unsigned char> msg(data.begin(), data.end());
    const uint64_t bitLen = (uint64_t)data.size() * 8u;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i)
        msg.push_back((unsigned char)((bitLen >> (8 * i)) & 0xffu));

    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)msg[off + i * 4]     << 24)
                 | ((uint32_t)msg[off + i * 4 + 1] << 16)
                 | ((uint32_t)msg[off + i * 4 + 2] << 8)
                 |  (uint32_t)msg[off + i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = hh + s1 + ch + kShaK[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (int i = 0; i < 8; ++i)
        for (int j = 28; j >= 0; j -= 4)
            out.push_back(kHex[(h[i] >> j) & 0xfu]);
    return out;
}

std::string trim(const std::string& s)
{
    size_t b = 0, e = s.size();
    while (b < e && std::isspace((unsigned char)s[b])) ++b;
    while (e > b && std::isspace((unsigned char)s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool isHex(const std::string& s, size_t n)
{
    if (s.size() != n) return false;
    for (char c : s) if (!std::isxdigit((unsigned char)c)) return false;
    return true;
}

} // namespace

bool PasswordGate::init(const Options& opt)
{
    opt_ = opt;
    filePath_ = opt.filePath;
    saltHex_.clear();
    hashHex_.clear();
    buf_.clear();
    state_ = 0;
    failed_ = 0;
    usedDefault_ = false;
    lockUntil_ = {};

    if (loadFile()) {
        std::cout << "[PWD] password hash loaded from " << filePath_ << "\n";
        return true;
    }

    // 文件不存在或损坏：使用演示用默认密码 1234，并尝试生成一份新文件
    saltHex_ = randomSaltHex();
    hashHex_ = sha256Hex(saltHex_ + "1234");
    usedDefault_ = true;
    const bool saved = saveFile();
    std::cout << "[PWD] no usable password file; using default 1234";
    if (saved) std::cout << " (created " << filePath_ << ")";
    else       std::cout << " (cannot write " << filePath_ << ", running with in-memory default)";
    std::cout << "\n";
    return true;
}

void PasswordGate::inputDigit(char d)
{
    refreshLock();
    if (locked() || state_ != 0 || buf_.size() >= (size_t)kLen) return;
    if (d < '0' || d > '9') return;
    buf_.push_back(d);
}

void PasswordGate::backspace()
{
    refreshLock();
    if (locked() || state_ != 0) return;
    if (!buf_.empty()) buf_.pop_back();
}

void PasswordGate::submit()
{
    refreshLock();
    if (locked()) return;
    if (state_ != 0) {          // 已有结果：回车/眨眼再来一次 = 清空重输
        clear();
        return;
    }
    if (buf_.size() != (size_t)kLen) return;

    if (verify()) {
        state_ = 1;
        failed_ = 0;
    } else {
        state_ = 2;
        ++failed_;
        if (failed_ >= opt_.lockAttempts) {
            lockUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(opt_.lockSeconds);
            buf_.clear();
            state_ = 0;
            failed_ = 0;        // 锁定结束后重新开始计数
        }
    }
}

void PasswordGate::clear()
{
    buf_.clear();
    state_ = 0;
}

bool PasswordGate::locked() const
{
    return std::chrono::steady_clock::now() < lockUntil_;
}

int PasswordGate::lockSecondsLeft() const
{
    const auto now = std::chrono::steady_clock::now();
    if (now >= lockUntil_) return 0;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(lockUntil_ - now).count();
    return (int)((ms + 999) / 1000);
}

void PasswordGate::refreshLock()
{
    if (lockUntil_.time_since_epoch().count() != 0 &&
        std::chrono::steady_clock::now() >= lockUntil_) {
        lockUntil_ = {};
        failed_ = 0;
    }
}

bool PasswordGate::verify() const
{
    return sha256Hex(saltHex_ + buf_) == hashHex_;
}

bool PasswordGate::setNewPassword(const std::string& pw)
{
    if (pw.empty()) return false;
    const std::string newSalt = randomSaltHex();
    const std::string newHash = sha256Hex(newSalt + pw);

    const std::string oldSalt = saltHex_;
    const std::string oldHash = hashHex_;
    saltHex_ = newSalt;
    hashHex_ = newHash;
    if (!saveFile()) {          // 写文件失败：内存里也回滚，保持旧密码可用
        saltHex_ = oldSalt;
        hashHex_ = oldHash;
        return false;
    }
    usedDefault_ = false;
    buf_.clear();
    state_ = 0;
    failed_ = 0;
    lockUntil_ = {};
    return true;
}

bool PasswordGate::loadFile()
{
    std::ifstream f(filePath_);
    if (!f.good()) return false;

    std::string salt, hash, line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(lower(line.substr(0, eq)));
        const std::string val = trim(lower(line.substr(eq + 1)));
        if (key == "salt") salt = val;
        else if (key == "hash") hash = val;
    }
    if (!isHex(salt, 32) || !isHex(hash, 64)) return false;

    saltHex_ = salt;
    hashHex_ = hash;
    return true;
}

bool PasswordGate::saveFile()
{
    std::ofstream f(filePath_, std::ios::trunc);
    if (!f.good()) return false;
    f << "# EyeGazePassword password file\n"
      << "# hash = SHA-256(salt + password); no plaintext is stored\n"
      << "salt=" << saltHex_ << "\n"
      << "hash=" << hashHex_ << "\n";
    return f.good();
}

std::string PasswordGate::randomSaltHex()
{
    std::random_device rd;
    const uint64_t seed = ((uint64_t)rd() << 32)
                        ^ (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count();
    std::mt19937_64 gen(seed);
    std::uniform_int_distribution<int> dist(0, 15);
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 32; ++i) out.push_back(kHex[dist(gen)]);
    return out;
}
