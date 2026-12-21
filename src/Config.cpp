#include "Config.h"
#include <fstream>
#include <sstream>
#include <map>

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
static float toFloat(const std::string& s, float def) { try { return std::stof(s); } catch (...) { return def; } }
static int toInt(const std::string& s, int def) { try { return std::stoi(s); } catch (...) { return def; } }
static double toDouble(const std::string& s, double def) { try { return std::stod(s); } catch (...) { return def; } }

bool loadConfig(const std::string& path, AppConfig& cfg) {
    std::ifstream fin(path);
    if (!fin.is_open()) return false;

    std::map<std::string, std::map<std::string, std::string>> ini;
    std::string section, line;
    while (std::getline(fin, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            continue;
        }
        auto eq = line.find('=');
        if (eq != std::string::npos) {
            ini[section][trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
        }
    }

    auto get = [&](const std::string& sec, const std::string& key, const std::string& def) -> std::string {
        if (ini.find(sec) == ini.end()) return def;
        if (ini[sec].find(key) == ini[sec].end()) return def;
        return ini[sec][key];
        };

    cfg.dead = toFloat(get("gaze", "dead", "0.35"), 0.35f);
    cfg.idle = toFloat(get("gaze", "idle", "0.15"), 0.15f);
    cfg.dwellFrames = toInt(get("gaze", "dwell_frames", "25"), 25);
    cfg.defaultPin = get("password", "default_pin", "1234");
    cfg.brightnessThreshold = toDouble(get("camera", "brightness_threshold", "30"), 30.0);

    return true;
}