#include "GazeAccuracyTest.h"

#include <algorithm>
#include <fstream>

void GazeAccuracyTest::begin(Clock::time_point now, bool six)
{
    activeCount_ = six ? 6 : kTrialCount;
    for (auto& selections : selections_)
        selections.clear();
    trialIndex_ = 0;
    trialStart_ = now;
    running_ = true;
    complete_ = false;
}

void GazeAccuracyTest::record(const SelectionResult& result)
{
    if (running_ && result.selected)
        selections_[trialIndex_].push_back(result.cell);
}

bool GazeAccuracyTest::advanceIfExpired(Clock::time_point now)
{
    if (!running_ || now - trialStart_ < kTrialDuration)
        return false;

    ++trialIndex_;
    trialStart_ = now;
    if (trialIndex_ == activeCount_) {
        running_ = false;
        complete_ = true;
    }
    return true;
}

bool GazeAccuracyTest::isRunning() const { return running_; }
bool GazeAccuracyTest::isComplete() const { return complete_; }
int GazeAccuracyTest::expectedCell() const { return running_ ? trialIndex_ + 1 : 0; }

float GazeAccuracyTest::trialProgress(Clock::time_point now) const
{
    if (!running_) return 0.f;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - trialStart_);
    return std::min(1.f, static_cast<float>(elapsed.count()) / kTrialDuration.count());
}

int GazeAccuracyTest::correctTrialCount() const
{
    int correct = 0;
    for (int i = 0; i < activeCount_; ++i)
        if (std::find(selections_[i].begin(), selections_[i].end(), i + 1) != selections_[i].end())
            ++correct;
    return correct;
}

int GazeAccuracyTest::missedTrialCount() const
{
    int missed = 0;
    for (int i = 0; i < activeCount_; ++i)
        if (selections_[i].empty()) ++missed;
    return missed;
}

int GazeAccuracyTest::wrongSelectionCount() const
{
    int wrong = 0;
    for (int i = 0; i < activeCount_; ++i)
        for (int selected : selections_[i])
            if (selected != i + 1) ++wrong;
    return wrong;
}

bool GazeAccuracyTest::saveCsv(const std::string& path) const
{
    if (!complete_) return false;
    std::ofstream output(path, std::ios::trunc);
    if (!output) return false;
    output << "expected_cell,selected_cells,correct,missed,wrong_selections\n";
    for (int i = 0; i < activeCount_; ++i) {
        output << i + 1 << ",\"";
        for (std::size_t j = 0; j < selections_[i].size(); ++j) {
            if (j) output << '|';
            output << selections_[i][j];
        }
        const bool correct = std::find(selections_[i].begin(), selections_[i].end(), i + 1) != selections_[i].end();
        const bool missed = selections_[i].empty();
        int wrong = 0;
        for (int selected : selections_[i]) if (selected != i + 1) ++wrong;
        output << "\"," << (correct ? 1 : 0) << ',' << (missed ? 1 : 0) << ',' << wrong << '\n';
    }
    return static_cast<bool>(output);
}
