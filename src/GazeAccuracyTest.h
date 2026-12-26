#pragma once

#include "GazeSelector.h"
#include <array>
#include <string>
#include <vector>

class GazeAccuracyTest {
public:
    using Clock = GazeSelector::Clock;
    static constexpr int kTrialCount = 9;

    void begin(Clock::time_point now, bool six = false);
    void record(const SelectionResult& result);
    bool advanceIfExpired(Clock::time_point now);
    bool isRunning() const;
    bool isComplete() const;
    int expectedCell() const;
    float trialProgress(Clock::time_point now) const;
    bool saveCsv(const std::string& path) const;
    int correctTrialCount() const;
    int missedTrialCount() const;
    int wrongSelectionCount() const;

private:
    static constexpr std::chrono::milliseconds kTrialDuration{3000};
    std::array<std::vector<int>, kTrialCount> selections_;
    int activeCount_ = kTrialCount;
    int trialIndex_ = 0;
    Clock::time_point trialStart_{};
    bool running_ = false;
    bool complete_ = false;
};
