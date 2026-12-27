#include "PasswordGate.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Byte = std::uint8_t;
using Digest = std::array<Byte, 32>;

void secureWipe(void* ptr, std::size_t n)
{
    volatile unsigned char* p = static_cast<volatile unsigned char*>(ptr);
    while (n-- > 0)
        *p++ = 0;
}

std::uint32_t rotr(std::uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32U - n));
}

// FIPS 180-4 SHA-256。消息只在这里作为字节串处理，不依赖 locale。
const std::uint32_t kSha256[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U};

const std::uint32_t kSha256Init[8] = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
    0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};

void sha256Compress(std::uint32_t h[8], const Byte block[64])
{
    std::uint32_t w[64] = {};
    for (int i = 0; i < 16; ++i) {
        const std::size_t p = static_cast<std::size_t>(i) * 4;
        w[i] = (static_cast<std::uint32_t>(block[p]) << 24) |
               (static_cast<std::uint32_t>(block[p + 1]) << 16) |
               (static_cast<std::uint32_t>(block[p + 2]) << 8) |
               static_cast<std::uint32_t>(block[p + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        const std::uint32_t s0 =
            rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 =
            rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = h[0];
    std::uint32_t b = h[1];
    std::uint32_t c = h[2];
    std::uint32_t d = h[3];
    std::uint32_t e = h[4];
    std::uint32_t f = h[5];
    std::uint32_t g = h[6];
    std::uint32_t hh = h[7];
    for (int i = 0; i < 64; ++i) {
        const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const std::uint32_t ch = (e & f) ^ (~e & g);
        const std::uint32_t t1 = hh + s1 + ch + kSha256[i] + w[i];
        const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t t2 = s0 + maj;
        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

Digest digestFromState(const std::uint32_t h[8])
{
    Digest out{};
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(i) * 4] = static_cast<Byte>(h[i] >> 24);
        out[static_cast<std::size_t>(i) * 4 + 1] =
            static_cast<Byte>(h[i] >> 16);
        out[static_cast<std::size_t>(i) * 4 + 2] =
            static_cast<Byte>(h[i] >> 8);
        out[static_cast<std::size_t>(i) * 4 + 3] =
            static_cast<Byte>(h[i]);
    }
    return out;
}

Digest sha256(const Byte* data, std::size_t len)
{
    std::vector<Byte> msg(data, data + len);
    const std::uint64_t bitLen = static_cast<std::uint64_t>(len) * 8U;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56)
        msg.push_back(0);
    for (int i = 7; i >= 0; --i)
        msg.push_back(static_cast<Byte>(bitLen >> (i * 8)));

    std::uint32_t h[8];
    std::copy(kSha256Init, kSha256Init + 8, h);
    for (std::size_t off = 0; off < msg.size(); off += 64)
        sha256Compress(h, msg.data() + off);
    const Digest out = digestFromState(h);
    secureWipe(msg.data(), msg.size());
    return out;
}

// 从一个已经压缩过 prefixBytes 字节的状态继续。HMAC 用它省去每轮重新
// 压缩密钥填充块，PBKDF2 的每次迭代仍完整执行标准定义的两个哈希。
Digest sha256Continue(const std::uint32_t base[8], std::uint64_t prefixBytes,
                      const Byte* data, std::size_t len)
{
    std::vector<Byte> msg(data, data + len);
    const std::uint64_t bitLen = (prefixBytes + len) * 8U;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56)
        msg.push_back(0);
    for (int i = 7; i >= 0; --i)
        msg.push_back(static_cast<Byte>(bitLen >> (i * 8)));

    std::uint32_t h[8];
    std::copy(base, base + 8, h);
    for (std::size_t off = 0; off < msg.size(); off += 64)
        sha256Compress(h, msg.data() + off);
    const Digest out = digestFromState(h);
    secureWipe(msg.data(), msg.size());
    return out;
}

struct PreparedHmac {
    std::uint32_t inner[8];
    std::uint32_t outer[8];
};

PreparedHmac prepareHmac(const std::string& key)
{
    std::array<Byte, 64> k{};
    if (key.size() > k.size()) {
        const Digest kh = sha256(reinterpret_cast<const Byte*>(key.data()),
                                 key.size());
        std::copy(kh.begin(), kh.end(), k.begin());
    } else {
        std::copy(key.begin(), key.end(), k.begin());
    }

    PreparedHmac prepared{};
    std::copy(kSha256Init, kSha256Init + 8, prepared.inner);
    std::copy(kSha256Init, kSha256Init + 8, prepared.outer);
    for (std::size_t i = 0; i < k.size(); ++i) {
        k[i] ^= 0x36U;
    }
    sha256Compress(prepared.inner, k.data());
    for (std::size_t i = 0; i < k.size(); ++i) {
        k[i] ^= 0x36U ^ 0x5cU;
    }
    sha256Compress(prepared.outer, k.data());
    secureWipe(k.data(), k.size());
    return prepared;
}

Digest hmacPrepared(const PreparedHmac& prepared, const Byte* msg,
                    std::size_t len)
{
    Digest innerHash = sha256Continue(prepared.inner, 64, msg, len);
    Digest result = sha256Continue(prepared.outer, 64, innerHash.data(),
                                   innerHash.size());
    secureWipe(innerHash.data(), innerHash.size());
    return result;
}

Digest hmacSha256(const std::string& key, const Byte* msg, std::size_t len)
{
    PreparedHmac prepared = prepareHmac(key);
    const Digest result = hmacPrepared(prepared, msg, len);
    secureWipe(&prepared, sizeof(prepared));
    return result;
}

// PBKDF2-HMAC-SHA256，只导出一个 32 字节块。
Digest pbkdf2Sha256Raw(const std::string& pin, const Byte* salt,
                       std::size_t saltLen, int iterations)
{
    std::vector<Byte> first(salt, salt + saltLen);
    first.push_back(0);
    first.push_back(0);
    first.push_back(0);
    first.push_back(1);

    PreparedHmac prepared = prepareHmac(pin);
    Digest u = hmacPrepared(prepared, first.data(), first.size());
    Digest t = u;
    for (int i = 1; i < iterations; ++i) {
        u = hmacPrepared(prepared, u.data(), u.size());
        for (std::size_t j = 0; j < t.size(); ++j)
            t[j] = static_cast<Byte>(t[j] ^ u[j]);
    }
    secureWipe(first.data(), first.size());
    secureWipe(u.data(), u.size());
    secureWipe(&prepared, sizeof(prepared));
    return t;
}

Digest pbkdf2Sha256(const std::string& pin, const std::array<Byte, 16>& salt,
                    int iterations)
{
    return pbkdf2Sha256Raw(pin, salt.data(), salt.size(), iterations);
}

bool constantTimeEqual(const Digest& a, const Digest& b)
{
    unsigned diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned>(a[i] ^ b[i]);
    return diff == 0;
}

bool digestEqualsHex(const Digest& digest, const char* expected)
{
    static const char* kHex = "0123456789abcdef";
    std::string s;
    s.reserve(digest.size() * 2);
    for (Byte b : digest) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 15]);
    }
    return s == expected;
}

int hexNibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string toHex(const Byte* bytes, std::size_t n)
{
    static const char* kHex = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        s.push_back(kHex[bytes[i] >> 4]);
        s.push_back(kHex[bytes[i] & 15]);
    }
    return s;
}

bool fromHex(const std::string& s, Byte* out, std::size_t n)
{
    if (s.size() != n * 2)
        return false;
    for (std::size_t i = 0; i < n; ++i) {
        const int hi = hexNibble(s[i * 2]);
        const int lo = hexNibble(s[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = static_cast<Byte>((hi << 4) | lo);
    }
    return true;
}

bool parseUnsigned(const std::string& s, std::uint64_t& out)
{
    if (s.empty())
        return false;
    out = 0;
    const char* begin = s.data();
    const char* end = begin + s.size();
    const auto r = std::from_chars(begin, end, out);
    return r.ec == std::errc() && r.ptr == end;
}

bool fillRandom(Byte* out, std::size_t n)
{
#if defined(_WIN32)
    // 动态取得系统 CSPRNG，避免为了一个 API 改工程链接选项。
    using GenRandomFn = LONG(WINAPI*)(void*, unsigned char*, unsigned long,
                                      unsigned long);
    HMODULE bcrypt = LoadLibraryW(L"bcrypt.dll");
    if (!bcrypt)
        return false;
    const auto genRandom = reinterpret_cast<GenRandomFn>(
        GetProcAddress(bcrypt, "BCryptGenRandom"));
    if (!genRandom || n > static_cast<std::size_t>(
                                  std::numeric_limits<unsigned long>::max())) {
        FreeLibrary(bcrypt);
        return false;
    }
    const LONG status =
        genRandom(nullptr, out, static_cast<unsigned long>(n), 0x00000002UL);
    FreeLibrary(bcrypt);
    return status == 0;
#else
    try {
        std::random_device rd;
        std::size_t pos = 0;
        while (pos < n)
            out[pos++] = static_cast<Byte>(rd());
        return true;
    } catch (...) {
        return false;
    }
#endif
}

#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s)
{
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(),
                                      static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(),
                        static_cast<int>(s.size()), w.data(), n);
    return w;
}
#endif

constexpr int kMinIterations = 1000;
constexpr int kMaxIterations = 5000000;
constexpr std::int64_t kFirstLockMs = 30000;
constexpr std::int64_t kMaxLockMs = 300000;

}  // namespace

PasswordGate::~PasswordGate()
{
    wipeInput();
    wipePending();
}

void PasswordGate::wipeInput()
{
    if (!buf_.empty())
        secureWipe(&buf_[0], buf_.size());
    buf_.clear();
}

void PasswordGate::wipePending()
{
    secureWipe(pendingSalt_.data(), pendingSalt_.size());
    secureWipe(pendingDigest_.data(), pendingDigest_.size());
    pendingSalt_.fill(0);
    pendingDigest_.fill(0);
    pendingIterations_ = 0;
    hasPending_ = false;
}

bool PasswordGate::failUnavailable(const std::string& reason)
{
    wipeInput();
    wipePending();
    state_ = State::Unavailable;
    storageError_ = reason;
    notice_ = "密码记录不可用，请检查存储后重启";
    return false;
}

bool PasswordGate::cryptoKnownAnswerTests()
{
    const std::string abc = "abc";
    if (!digestEqualsHex(
            sha256(reinterpret_cast<const Byte*>(abc.data()), abc.size()),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"))
        return false;

    const std::string hmacKey(20, '\x0b');
    const std::string hmacMsg = "Hi There";
    if (!digestEqualsHex(
            hmacSha256(hmacKey,
                       reinterpret_cast<const Byte*>(hmacMsg.data()),
                       hmacMsg.size()),
            "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"))
        return false;

    // RFC 7914 中公开的 PBKDF2-HMAC-SHA256 测试向量：
    // P="password", S="salt", c=1 和 c=2，输出前 32 字节。
    const std::string password = "password";
    const std::string salt = "salt";
    if (!digestEqualsHex(
            pbkdf2Sha256Raw(password,
                            reinterpret_cast<const Byte*>(salt.data()),
                            salt.size(), 1),
            "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"))
        return false;
    if (!digestEqualsHex(
            pbkdf2Sha256Raw(password,
                            reinterpret_cast<const Byte*>(salt.data()),
                            salt.size(), 2),
            "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"))
        return false;
    return true;
}

int PasswordGate::attemptsLeft() const
{
    if (record_.failures >= static_cast<std::uint32_t>(kMaxAttempts)) {
        // 锁定中为 0；冷却结束后的下一次错误仍会再次锁定，所以还有一次
        // “到期前可尝试”的机会，不能显示成误导性的剩余 0 次。
        return state_ == State::Locked ? 0 : 1;
    }
    return kMaxAttempts - static_cast<int>(record_.failures);
}

std::int64_t PasswordGate::lockRemainingMs(std::int64_t nowMs) const
{
    if (record_.lockUntilMs <= nowMs)
        return 0;
    return record_.lockUntilMs - nowMs;
}

bool PasswordGate::acceptingInput() const
{
    return state_ == State::Ready || state_ == State::SetupFirst ||
           state_ == State::SetupConfirm || state_ == State::ChangeFirst ||
           state_ == State::ChangeConfirm;
}

bool PasswordGate::isSetupStage() const
{
    return state_ == State::SetupFirst || state_ == State::SetupConfirm;
}

bool PasswordGate::isChangeStage() const
{
    return state_ == State::ChangeFirst || state_ == State::ChangeConfirm;
}

bool PasswordGate::prepareNewSalt()
{
    if (!fillRandom(pendingSalt_.data(), pendingSalt_.size())) {
        storageError_ = "无法从系统随机源生成盐";
        return false;
    }
    pendingIterations_ = newIterations_;
    return true;
}

bool PasswordGate::deriveDigest(const std::string& pin,
                                const std::array<Byte, 16>& salt,
                                int iterations,
                                std::array<Byte, 32>& digest) const
{
    if (iterations < kMinIterations || iterations > kMaxIterations)
        return false;
    digest = pbkdf2Sha256(pin, salt, iterations);
    return true;
}

bool PasswordGate::open(const std::string& recordPath, std::int64_t nowMs,
                        int newIterations)
{
    wipeInput();
    wipePending();
    path_ = recordPath;
    storageError_.clear();
    notice_.clear();
    record_ = Record();
    hasRecord_ = false;

    if (path_.empty() || newIterations < kMinIterations ||
        newIterations > kMaxIterations) {
        failUnavailable("密码文件路径或哈希迭代参数无效");
        return false;
    }
    newIterations_ = newIterations;

    std::error_code ec;
    const std::filesystem::path p = std::filesystem::u8path(path_);
    const bool exists = std::filesystem::exists(p, ec);
    if (ec) {
        failUnavailable("无法检查密码记录");
        return false;
    }
    if (!exists) {
        state_ = State::SetupFirst;
        notice_ = "首次使用，请设置四位新密码";
        return true;
    }

    if (!loadRecord(path_)) {
        if (storageError_.empty())
            storageError_ = "密码记录格式无效或无法读取";
        return failUnavailable(storageError_);
    }
    hasRecord_ = true;
    if (record_.lockUntilMs > nowMs) {
        state_ = State::Locked;
        notice_ = "已处于锁定状态，请等待倒计时结束";
    } else {
        state_ = State::Ready;
        notice_.clear();
    }
    return true;
}

bool PasswordGate::loadRecord(const std::string& path)
{
    Record r;
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) {
        storageError_ = "无法读取密码记录";
        return false;
    }

    bool haveVersion = false;
    bool haveKdf = false;
    bool haveIterations = false;
    bool haveSalt = false;
    bool haveHash = false;
    bool haveFailures = false;
    bool haveLockUntil = false;
    std::size_t total = 0;
    std::string line;

    while (std::getline(in, line)) {
        total += line.size() + 1;
        if (total > 4096) {
            storageError_ = "密码记录过大";
            return false;
        }
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        std::istringstream iss(line);
        std::string key;
        std::string value;
        std::string extra;
        if (!(iss >> key >> value) || (iss >> extra)) {
            storageError_ = "密码记录格式无效";
            return false;
        }

        std::uint64_t number = 0;
        if (key == "version") {
            if (haveVersion || !parseUnsigned(value, number) || number != 1) {
                storageError_ = "不支持或重复的密码记录版本";
                return false;
            }
            haveVersion = true;
        } else if (key == "kdf") {
            if (haveKdf || value != "pbkdf2-hmac-sha256") {
                storageError_ = "不支持的密码哈希算法";
                return false;
            }
            haveKdf = true;
        } else if (key == "iterations") {
            if (haveIterations || !parseUnsigned(value, number) ||
                number < static_cast<std::uint64_t>(kMinIterations) ||
                number > static_cast<std::uint64_t>(kMaxIterations)) {
                storageError_ = "密码哈希迭代参数无效";
                return false;
            }
            r.iterations = static_cast<int>(number);
            haveIterations = true;
        } else if (key == "salt") {
            if (haveSalt || !fromHex(value, r.salt.data(), r.salt.size())) {
                storageError_ = "密码记录中的盐无效";
                return false;
            }
            haveSalt = true;
        } else if (key == "hash") {
            if (haveHash || !fromHex(value, r.digest.data(), r.digest.size())) {
                storageError_ = "密码记录中的摘要无效";
                return false;
            }
            haveHash = true;
        } else if (key == "failures") {
            if (haveFailures || !parseUnsigned(value, number) || number > 1000000) {
                storageError_ = "密码记录中的失败次数无效";
                return false;
            }
            r.failures = static_cast<std::uint32_t>(number);
            haveFailures = true;
        } else if (key == "lockUntil") {
            if (haveLockUntil || !parseUnsigned(value, number) ||
                number > static_cast<std::uint64_t>(
                             std::numeric_limits<std::int64_t>::max())) {
                storageError_ = "密码记录中的锁定时间无效";
                return false;
            }
            r.lockUntilMs = static_cast<std::int64_t>(number);
            haveLockUntil = true;
        } else {
            storageError_ = "密码记录包含未知字段";
            return false;
        }
    }
    if (in.bad()) {
        storageError_ = "读取密码记录失败";
        return false;
    }
    if (!haveVersion || !haveKdf || !haveIterations || !haveSalt || !haveHash ||
        !haveFailures || !haveLockUntil) {
        storageError_ = "密码记录不完整";
        return false;
    }
    if (r.lockUntilMs > 0 && r.failures < static_cast<std::uint32_t>(kMaxAttempts)) {
        storageError_ = "密码锁定状态不一致";
        return false;
    }
    record_ = r;
    return true;
}

bool PasswordGate::saveRecord()
{
    try {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target = fs::u8path(path_);
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            storageError_ = "无法创建密码记录目录";
            return false;
        }
    }

    fs::path temp = target;
#ifdef _WIN32
    temp += ".tmp." + std::to_string(GetCurrentProcessId());
#else
    temp += ".tmp";
#endif
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            storageError_ = "无法写入密码记录临时文件";
            return false;
        }
        out << "version 1\n"
            << "kdf pbkdf2-hmac-sha256\n"
            << "iterations " << record_.iterations << "\n"
            << "salt " << toHex(record_.salt.data(), record_.salt.size()) << "\n"
            << "hash " << toHex(record_.digest.data(), record_.digest.size()) << "\n"
            << "failures " << record_.failures << "\n"
            << "lockUntil " << record_.lockUntilMs << "\n";
        out.flush();
        if (!out) {
            storageError_ = "写入密码记录失败";
            out.close();
            std::error_code ignored;
            fs::remove(temp, ignored);
            return false;
        }
        out.close();
        if (out.fail()) {
            storageError_ = "关闭密码记录临时文件失败";
            std::error_code ignored;
            fs::remove(temp, ignored);
            return false;
        }
    }

#ifdef _WIN32
    const std::wstring wtemp = utf8ToWide(temp.u8string());
    const std::wstring wtarget = utf8ToWide(target.u8string());
    if (wtemp.empty() || wtarget.empty() ||
        !MoveFileExW(wtemp.c_str(), wtarget.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        storageError_ = "原子替换密码记录失败";
        fs::remove(temp, ec);
        return false;
    }
#else
    fs::rename(temp, target, ec);
    if (ec) {
        storageError_ = "替换密码记录失败";
        fs::remove(temp, ec);
        return false;
    }
#endif
    return true;
    } catch (const std::exception&) {
        storageError_ = "密码记录写入时发生文件系统错误";
        return false;
    }
}

void PasswordGate::refresh(std::int64_t nowMs)
{
    if (state_ == State::Locked && nowMs >= record_.lockUntilMs) {
        wipeInput();
        state_ = State::Ready;
        notice_ = "锁定已解除，可以重试";
    }
}

bool PasswordGate::inputDigit(char d, std::int64_t nowMs)
{
    if (d < '0' || d > '9')
        return false;
    refresh(nowMs);
    if (!acceptingInput())
        return false;
    if (buf_.size() >= static_cast<std::size_t>(kLen))
        return false;

    buf_.push_back(d);
    if (buf_.size() == static_cast<std::size_t>(kLen))
        finishInput(nowMs);
    return true;
}

void PasswordGate::backspace()
{
    if (!acceptingInput() || buf_.empty())
        return;
    buf_.back() = '\0';
    buf_.pop_back();
}

void PasswordGate::clearInput(std::int64_t nowMs)
{
    refresh(nowMs);
    if (state_ == State::Locked || state_ == State::Unavailable)
        return;
    wipeInput();
    if (state_ == State::Denied || state_ == State::Granted) {
        state_ = State::Ready;
        notice_.clear();
    }
}

bool PasswordGate::beginChange(std::int64_t nowMs)
{
    refresh(nowMs);
    if (state_ != State::Granted)
        return false;
    wipeInput();
    wipePending();
    state_ = State::ChangeFirst;
    notice_ = "请输入两遍新的四位密码";
    return true;
}

void PasswordGate::finishInput(std::int64_t nowMs)
{
    switch (state_) {
    case State::Ready:
        finishVerification(nowMs);
        break;
    case State::SetupFirst:
    case State::ChangeFirst:
        finishSetupOrChange(nowMs);
        break;
    case State::SetupConfirm:
    case State::ChangeConfirm:
        finishSetupOrChange(nowMs);
        break;
    default:
        wipeInput();
        break;
    }
}

void PasswordGate::finishSetupOrChange(std::int64_t nowMs)
{
    const bool setup = state_ == State::SetupFirst ||
                       state_ == State::SetupConfirm;
    if (state_ == State::SetupFirst || state_ == State::ChangeFirst) {
        if (!prepareNewSalt() ||
            !deriveDigest(buf_, pendingSalt_, pendingIterations_,
                          pendingDigest_)) {
            failUnavailable(storageError_.empty()
                                ? "无法生成新密码摘要"
                                : storageError_);
            return;
        }
        hasPending_ = true;
        wipeInput();
        state_ = setup ? State::SetupConfirm : State::ChangeConfirm;
        notice_ = "请再次输入相同的四位密码";
        return;
    }

    Digest candidate{};
    if (!hasPending_ || !deriveDigest(buf_, pendingSalt_,
                                      pendingIterations_, candidate)) {
        wipeInput();
        wipePending();
        failUnavailable("新密码摘要状态无效");
        return;
    }
    const bool matches = constantTimeEqual(candidate, pendingDigest_);
    secureWipe(candidate.data(), candidate.size());
    wipeInput();
    if (!matches) {
        wipePending();
        state_ = setup ? State::SetupFirst : State::ChangeFirst;
        notice_ = "两次输入不一致，请重新输入新密码";
        return;
    }

    Record next;
    next.iterations = pendingIterations_;
    next.salt = pendingSalt_;
    next.digest = pendingDigest_;
    next.failures = 0;
    next.lockUntilMs = 0;
    record_ = next;
    hasRecord_ = true;
    if (!saveRecord()) {
        failUnavailable(storageError_);
        return;
    }
    wipePending();
    state_ = State::Granted;
    notice_ = setup ? "新密码已设置" : "密码已更新";
}

void PasswordGate::finishVerification(std::int64_t nowMs)
{
    if (!hasRecord_) {
        wipeInput();
        failUnavailable("没有可验证的密码记录");
        return;
    }
    Digest candidate{};
    if (!deriveDigest(buf_, record_.salt, record_.iterations, candidate)) {
        wipeInput();
        failUnavailable("密码记录中的哈希参数无效");
        return;
    }
    const bool ok = constantTimeEqual(candidate, record_.digest);
    secureWipe(candidate.data(), candidate.size());
    wipeInput();

    if (ok) {
        record_.failures = 0;
        record_.lockUntilMs = 0;
        if (!saveRecord()) {
            failUnavailable(storageError_);
            return;
        }
        state_ = State::Granted;
        notice_ = "验证通过";
        return;
    }

    if (record_.failures < 1000000)
        ++record_.failures;
    if (record_.failures >= static_cast<std::uint32_t>(kMaxAttempts)) {
        const std::uint32_t extra =
            record_.failures - static_cast<std::uint32_t>(kMaxAttempts);
        std::int64_t delay = kFirstLockMs;
        for (std::uint32_t i = 0; i < extra && delay < kMaxLockMs; ++i)
            delay = std::min(delay * 2, kMaxLockMs);
        record_.lockUntilMs =
            nowMs > std::numeric_limits<std::int64_t>::max() - delay
                ? std::numeric_limits<std::int64_t>::max()
                : nowMs + delay;
    } else {
        record_.lockUntilMs = 0;
    }
    if (!saveRecord()) {
        failUnavailable(storageError_);
        return;
    }

    if (record_.lockUntilMs > 0) {
        state_ = State::Locked;
        notice_ = "密码错误，已进入锁定";
    } else {
        state_ = State::Denied;
        notice_ = "密码错误，还可尝试 " +
                  std::to_string(attemptsLeft()) + " 次";
    }
}
