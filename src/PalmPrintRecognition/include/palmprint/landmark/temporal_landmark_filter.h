#pragma once

#include "palmprint/landmark/hand_landmarks.h"

#include <QString>

#include <cstddef>
#include <deque>

namespace palmprint::landmark {

struct TemporalLandmarkOptions {
    std::size_t windowSize = 5;
    std::size_t minimumStableFrames = 3;
    int frameSamplingInterval = 5;
    float maximumOutlierMotion = 0.30F;
    float maximumNormalizedJitter = 0.08F;
};

struct TemporalLandmarkResult {
    HandLandmarks hand;
    bool sampleAccepted = false;
    bool stable = false;
    std::size_t acceptedFrameCount = 0;
    float normalizedJitter = 0.0F;
    QString message;
};

// Robust short-window filter for a nearly stationary palm capture. A coordinate
// median suppresses isolated landmark jumps without inventing interpolated
// image content. Motion and jitter are normalized by palm width.
class TemporalLandmarkFilter final {
public:
    explicit TemporalLandmarkFilter(TemporalLandmarkOptions options = {});

    static TemporalLandmarkOptions loadOptions(const QString& iniPath,
                                               QString* warningMessage = nullptr);

    void reset();
    TemporalLandmarkResult update(const HandLandmarks& sample);

    [[nodiscard]] const TemporalLandmarkOptions& options() const noexcept;

private:
    [[nodiscard]] HandLandmarks medianHand() const;
    [[nodiscard]] float normalizedJitter(const HandLandmarks& reference) const;

    TemporalLandmarkOptions options_;
    std::deque<HandLandmarks> history_;
};

float normalizedStructuralDistance(const HandLandmarks& first,
                                   const HandLandmarks& second);

}  // namespace palmprint::landmark
