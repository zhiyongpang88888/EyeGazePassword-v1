#include "AppConfig.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

namespace {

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

bool parseBool(const std::string& v, bool& out)
{
    std::string s = lower(trim(v));
    if (s == "1" || s == "true" || s == "yes" || s == "on")  { out = true;  return true; }
    if (s == "0" || s == "false" || s == "no" || s == "off") { out = false; return true; }
    return false;
}

bool parseFloat(const std::string& v, float& out)
{
    char* end = nullptr;
    float f = std::strtof(v.c_str(), &end);
    if (end == v.c_str() || *end != '\0') return false;
    out = f;
    return true;
}

bool parseInt(const std::string& v, int& out)
{
    char* end = nullptr;
    long n = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || *end != '\0') return false;
    out = (int)n;
    return true;
}

// 写一份带注释的默认配置，方便同学直接改
bool writeDefault(const std::string& path)
{
    std::ofstream f(path);
    if (!f) return false;
    f << "# EyeGazePassword 运行参数（等号右边改值即可，改完重新运行程序）\n"
      << "\n# ---- 九宫格 ----\n"
      << "gaze.dead=0.35\n"
      << "gaze.idle=0.15\n"
      << "gaze.sensitivity=2.0\n"
      << "gaze.dwellFrames=25\n"
      << "gaze.stableFrames=3\n"
      << "\n# ---- 眨眼确认（闭眼=回车） ----\n"
      << "blink.enabled=true\n"
      << "blink.minClosedFrames=4\n"
      << "blink.maxClosedFrames=30\n"
      << "blink.cooldownMs=700\n"
      << "\n# ---- 密码 ----\n"
      << "password.lockAttempts=3\n"
      << "password.lockSeconds=30\n"
      << "password.file=data/password.txt\n";
    return (bool)f;
}

// 解析一条 key=value；返回是否认识这个 key（不认识的忽略，不报错）
bool applyOne(AppConfig& cfg, const std::string& key, const std::string& value)
{
    if (key == "gaze.dead")      return parseFloat(value, cfg.gazeDead);
    if (key == "gaze.idle")      return parseFloat(value, cfg.gazeIdle);
    if (key == "gaze.sensitivity") {
        float s = 0.f;
        if (!parseFloat(value, s) || s < 0.4f || s > 4.0f) return false;
        cfg.gazeSensitivity = s;
        return true;
    }
    if (key == "gaze.dwellframes")  return parseInt(value, cfg.dwellFrames);
    if (key == "gaze.stableframes") return parseInt(value, cfg.stableFrames);
    if (key == "blink.enabled")     return parseBool(value, cfg.blinkEnabled);
    if (key == "blink.minclosedframes") return parseInt(value, cfg.blinkMinClosedFrames);
    if (key == "blink.maxclosedframes") return parseInt(value, cfg.blinkMaxClosedFrames);
    if (key == "blink.cooldownms")      return parseInt(value, cfg.blinkCooldownMs);
    if (key == "password.lockattempts") return parseInt(value, cfg.passwordLockAttempts);
    if (key == "password.lockseconds")  return parseInt(value, cfg.passwordLockSeconds);
    if (key == "password.file")         { cfg.passwordFile = value; return true; }
    return false;   // 不认识的 key：忽略
}

} // namespace

std::string AppConfig::load(const std::string& configPath)
{
    std::vector<std::string> candidates;
    if (!configPath.empty()) {
        candidates.push_back(configPath);
    } else {
        candidates.push_back("data/config.ini");
        candidates.push_back("../data/config.ini");
        candidates.push_back("../../data/config.ini");
    }

    std::string found;
    for (const auto& p : candidates) {
        std::ifstream f(p);
        if (!f.good()) continue;
        found = p;
        break;
    }

    if (found.empty()) {
        if (configPath.empty()) {
            // 没有配置文件：写一份默认模板（失败也无所谓，继续用内存缺省值）
            if (writeDefault("data/config.ini")) {
                this->configPath = "data/config.ini";
                std::cout << "[CFG] no config.ini; wrote defaults to " << this->configPath << "\n";
            } else {
                std::cout << "[CFG] no config.ini; using built-in defaults\n";
            }
        } else {
            std::cout << "[CFG] config not found: " << configPath << " (using built-in defaults)\n";
        }
        return this->configPath;
    }

    std::ifstream f(found);
    std::string line;
    int bad = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string s = trim(line);
        if (s.empty() || s[0] == '#' || s[0] == ';' || s[0] == '[') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) { ++bad; continue; }
        std::string key = lower(trim(s.substr(0, eq)));
        std::string val = trim(s.substr(eq + 1));
        if (!applyOne(*this, key, val)) {
            ++bad;
            std::cout << "[CFG] ignore invalid line " << (key.empty() ? "(empty)" : key) << "\n";
        }
    }
    this->configPath = found;
    std::cout << "[CFG] loaded " << found
              << " (gaze: dead=" << gazeDead << " idle=" << gazeIdle
              << " sens=" << gazeSensitivity
              << " dwell=" << dwellFrames << "; blink=" << (blinkEnabled ? "on" : "off") << ")\n";
    if (bad > 0) std::cout << "[CFG] " << bad << " line(s) ignored\n";
    return this->configPath;
}
