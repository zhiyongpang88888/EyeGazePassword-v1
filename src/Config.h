#pragma once
#include <string>

struct AppConfig {
    float dead = 0.35f;
    float idle = 0.15f;
    int   dwellFrames = 25;
    std::string defaultPin = "1234";
    double brightnessThreshold = 30.0;
};

bool loadConfig(const std::string& path, AppConfig& cfg);