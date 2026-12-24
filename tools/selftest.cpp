// 离线自测：密码安全（PasswordGate）与眨眼检测（BlinkDetector）。
// 不依赖 OpenCV / 摄像头，编译方法见 tools/build_selftest.bat。
// 用法：build_selftest.bat 后运行 selftest.exe
#include "../src/PasswordGate.h"
#include "../src/BlinkDetector.h"
#include "../src/AppConfig.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>

static int g_fail = 0;

static void check(bool ok, const char* name)
{
    std::cout << (ok ? "[PASS] " : "[FAIL] ") << name << "\n";
    if (!ok) ++g_fail;
}

static void typeDigits(PasswordGate& gate, const char* s)
{
    for (const char* p = s; *p; ++p) gate.inputDigit(*p);
}

int main()
{
    // ---------------- PasswordGate ----------------
    const std::string path = "selftest_password.txt";
    std::remove(path.c_str());

    PasswordGate gate;
    PasswordGate::Options opt;
    opt.lockAttempts = 3;
    opt.lockSeconds = 1;
    opt.filePath = path;
    gate.init(opt);
    check(gate.usedDefaultPassword(), "missing file -> default password 1234");

    typeDigits(gate, "1234");
    check(gate.isComplete() && gate.state() == 0, "4 digits entered, waiting for confirm");
    gate.submit();
    check(gate.state() == 1, "1234 + confirm -> granted");

    gate.clear();
    typeDigits(gate, "123");
    gate.backspace();
    check(gate.entered() == "12", "backspace removes last digit");

    for (int i = 0; i < 3; ++i) {
        gate.clear();
        typeDigits(gate, "0000");
        gate.submit();
    }
    check(gate.locked() && gate.lockSecondsLeft() >= 1, "3 wrong -> locked");

    gate.inputDigit('1');
    check(gate.entered().empty(), "input ignored while locked");

    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    check(!gate.locked(), "lock expires after 1s");

    check(gate.setNewPassword("5678"), "setNewPassword writes file");
    gate.clear();
    typeDigits(gate, "1234");
    gate.submit();
    check(gate.state() == 2, "old password rejected after change");
    gate.clear();
    typeDigits(gate, "5678");
    gate.submit();
    check(gate.state() == 1, "new password accepted");

    {
        std::ifstream f(path);
        std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        check(all.find("5678") == std::string::npos, "password file has no plaintext");
    }
    std::remove(path.c_str());

    // ---------------- AppConfig ----------------
    {
        std::ofstream f("selftest_config.ini");
        f << "# test config\n"
          << "gaze.dead=0.5\n"
          << "gaze.sensitivity=1.7\n"
          << "gaze.dwellFrames=10\n"
          << "blink.enabled=false\n"
          << "password.lockSeconds=7\n";
    }
    AppConfig cfg;
    cfg.load("selftest_config.ini");
    check(cfg.gazeDead > 0.49f && cfg.gazeDead < 0.51f, "config gaze.dead parsed");
    check(cfg.gazeSensitivity > 1.69f && cfg.gazeSensitivity < 1.71f, "config gaze.sensitivity parsed");
    check(cfg.dwellFrames == 10, "config gaze.dwellFrames parsed");
    check(!cfg.blinkEnabled, "config blink.enabled=false parsed");
    check(cfg.passwordLockSeconds == 7, "config password.lockSeconds parsed");
    std::remove("selftest_config.ini");

    // ---------------- BlinkDetector ----------------
    BlinkDetector b;
    b.minClosedFrames = 4;
    b.maxClosedFrames = 30;
    b.cooldownMs = 0;
    bool fired = false;
    for (int i = 0; i < 5; ++i) fired = b.update(true, 0);
    check(!fired, "no fire while eyes closed");
    fired = b.update(true, 2);
    check(fired, "5 closed frames + pupils back -> blink");

    BlinkDetector b2;
    b2.cooldownMs = 0;
    for (int i = 0; i < 2; ++i) b2.update(true, 0);
    check(!b2.update(true, 2), "2 closed frames -> not a blink");

    BlinkDetector b3;
    b3.cooldownMs = 0;
    for (int i = 0; i < 40; ++i) b3.update(true, 0);
    check(!b3.update(true, 2), "40 closed frames -> not a blink");

    BlinkDetector b4;
    for (int i = 0; i < 6; ++i) b4.update(true, 0);
    b4.update(false, 0);
    check(!b4.update(true, 2), "face lost resets closed counter");

    BlinkDetector b5;
    b5.cooldownMs = 1000;
    for (int i = 0; i < 6; ++i) b5.update(true, 0);
    check(b5.update(true, 2), "first blink fires");
    for (int i = 0; i < 6; ++i) b5.update(true, 0);
    check(!b5.update(true, 2), "second blink within cooldown suppressed");

    std::cout << (g_fail == 0 ? "\nALL PASSED\n" : "\nFAILED\n");
    return g_fail == 0 ? 0 : 1;
}
