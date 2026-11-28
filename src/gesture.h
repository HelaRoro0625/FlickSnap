#pragma once

#include <cstdint>

namespace swipe {

enum class Direction {
    None,
    Left,
    Right,
    Up,
    Down,
};

struct Config {
    int minDistancePx = 100;
    int minSpeedPxPerSecond = 1000;
};

// Pure gesture recognizer, kept independent from Win32 so it can be unit
// tested.  The release direction decides the action; an initial motion in the
// opposite direction (a wind-up) is excluded from the measured flick run.
class Detector {
public:
    void Reset();
    void Start(int x, int y, std::uint64_t nowMs);
    void AddSample(int x, int y, std::uint64_t nowMs);

    bool IsTracking() const { return tracking_; }
    int SampleCount() const { return count_; }

    // windowDx/windowDy is the top-level window displacement from the start
    // of the drag.  This must be called once, at the end of the drag.
    Direction Finish(int windowDx, int windowDy, std::uint64_t nowMs,
                     const Config& config);

private:
    struct Sample {
        int x = 0;
        int y = 0;
        std::uint64_t timeMs = 0;
    };

    static constexpr int kMaxSamples = 128;
    static constexpr std::uint64_t kSampleRetentionMs = 1200;

    int PeakDirectionalSpeed(Direction direction, int startIndex = 0) const;
    void TrimSamples();

    Sample samples_[kMaxSamples]{};
    int count_ = 0;
    bool tracking_ = false;

    int startX_ = 0;
    int startY_ = 0;
    std::uint64_t startTimeMs_ = 0;
};

}  // namespace swipe
