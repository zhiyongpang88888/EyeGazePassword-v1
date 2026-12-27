#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

// 四位密码门禁：设置/修改密码、盐化慢哈希校验与跨重启的失败锁定。
//
// 这个类不读取系统时间，也不决定密码文件的位置。调用方传入毫秒时间戳，
// 因此界面层可以用真实时间，自检可以用模拟时间。只有摘要、盐和计数会
// 写入记录；输入缓冲仅在当前进程内存中保留，并在完成/清除时擦除。
class PasswordGate {
public:
    static constexpr int kLen = 4;
    static constexpr int kMaxAttempts = 5;
    static constexpr int kDefaultIterations = 120000;

    enum class State {
        Unavailable,   // 记录损坏或存储不可用，必须拒绝验证
        SetupFirst,    // 尚无记录，输入第一遍新密码
        SetupConfirm,  // 再次输入，确认第一遍新密码
        ChangeFirst,   // 已通过验证，输入第一遍新密码
        ChangeConfirm, // 再次输入，确认要替换的新密码
        Ready,         // 可以输入密码
        Granted,       // 验证通过
        Denied,        // 本次密码错误，可按 R 重试（除非已经锁定）
        Locked         // 失败次数过多，倒计时结束后才能重试
    };

    PasswordGate() = default;
    ~PasswordGate();
    PasswordGate(const PasswordGate&) = delete;
    PasswordGate& operator=(const PasswordGate&) = delete;
    PasswordGate(PasswordGate&&) = delete;
    PasswordGate& operator=(PasswordGate&&) = delete;

    // 打开记录；记录不存在时进入首次设置。newIterations 只用于新记录，
    // 默认使用 kDefaultIterations；保留该参数是为了让自检不必反复跑慢哈希。
    // 返回 false 时 state() 为 Unavailable，原因见 storageError()。
    bool open(const std::string& recordPath, std::int64_t nowMs,
              int newIterations = kDefaultIterations);

    // 在读取状态/接受输入前刷新锁定状态。到期后回到 Ready。
    void refresh(std::int64_t nowMs);

    // 只接受 '0'..'9'；满四位后立即验证或进入设置确认阶段。
    // 成功进入下一步/被拒绝/被锁定都会清空输入缓冲。
    bool inputDigit(char d, std::int64_t nowMs);
    void backspace();
    // 清空本次输入；不清除失败次数、锁定，也不放弃尚未完成的设置步骤。
    void clearInput(std::int64_t nowMs);

    // 只有在 Granted 时才能开始改密。旧密码保持有效，直到新密码两次确认
    // 并成功写盘。
    bool beginChange(std::int64_t nowMs);

    State state() const { return state_; }
    std::size_t inputLength() const { return buf_.size(); }
    bool acceptingInput() const;
    bool isSetupStage() const;
    bool isChangeStage() const;

    // 正常验证中还需失败多少次才触发锁定；进入锁定后为 0。
    int attemptsLeft() const;
    std::int64_t lockRemainingMs(std::int64_t nowMs) const;

    // 面向界面的短提示，不包含密码、盐或摘要。
    const std::string& notice() const { return notice_; }
    const std::string& storageError() const { return storageError_; }

    // 标准 SHA-256 / HMAC-SHA256 / PBKDF2 已知答案自检，不使用用户数据。
    static bool cryptoKnownAnswerTests();

private:
    struct Record {
        int iterations = kDefaultIterations;
        std::array<std::uint8_t, 16> salt{};
        std::array<std::uint8_t, 32> digest{};
        std::uint32_t failures = 0;
        std::int64_t lockUntilMs = 0;
    };

    bool loadRecord(const std::string& path);
    bool saveRecord();
    bool prepareNewSalt();
    bool deriveDigest(const std::string& pin,
                      const std::array<std::uint8_t, 16>& salt,
                      int iterations,
                      std::array<std::uint8_t, 32>& digest) const;
    void finishInput(std::int64_t nowMs);
    void finishSetupOrChange(std::int64_t nowMs);
    void finishVerification(std::int64_t nowMs);
    bool failUnavailable(const std::string& reason);
    void wipeInput();
    void wipePending();
    void setNotice(const std::string& s) { notice_ = s; }

    std::string path_;
    std::string storageError_;
    std::string notice_;
    State state_ = State::Unavailable;
    bool hasRecord_ = false;
    Record record_;
    int newIterations_ = kDefaultIterations;

    std::string buf_;

    // 第一遍新密码只以摘要形式暂存在内存中，不保留新密码文本。
    bool hasPending_ = false;
    int pendingIterations_ = 0;
    std::array<std::uint8_t, 16> pendingSalt_{};
    std::array<std::uint8_t, 32> pendingDigest_{};
};
