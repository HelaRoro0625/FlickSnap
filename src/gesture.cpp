#include "gesture.h"

#include <algorithm>
#include <cstdlib>

namespace swipe {
namespace {

constexpr int kMinSpeedWindowMs = 32;
constexpr int kMaxSpeedWindowMs = 220;
constexpr int kDirectionWindowMs = 60;
constexpr int kRunWindowMs = 200;

int AbsInt(int value) {
    return value < 0 ? -value : value;
}

}  // namespace

void Detector::Reset() {
    count_ = 0;
    tracking_ = false;
    startX_ = 0;
    startY_ = 0;
    startTimeMs_ = 0;
}

void Detector::Start(int x, int y, std::uint64_t nowMs) {
    Reset();
    tracking_ = true;
    startX_ = x;
    startY_ = y;
    startTimeMs_ = nowMs;
    samples_[0] = Sample{x, y, nowMs};
    count_ = 1;
}

void Detector::TrimSamples() {
    // The recognizer only needs the recent part of the drag for velocity.
    while (count_ > 2 &&
           samples_[count_ - 1].timeMs - samples_[0].timeMs >
               kSampleRetentionMs) {
        for (int i = 1; i < count_; ++i) {
            samples_[i - 1] = samples_[i];
        }
        --count_;
    }

    if (count_ == kMaxSamples) {
        for (int i = 1; i < count_; ++i) {
            samples_[i - 1] = samples_[i];
        }
        --count_;
    }
}

void Detector::AddSample(int x, int y, std::uint64_t nowMs) {
    if (!tracking_) {
        return;
    }

    if (count_ > 0 && nowMs < samples_[count_ - 1].timeMs) {
        nowMs = samples_[count_ - 1].timeMs;
    }

    if (count_ > 0 && nowMs == samples_[count_ - 1].timeMs) {
        // Coalesce events that have the same tick.  Replacing the newest
        // sample keeps the final pointer position without creating dt == 0.
        samples_[count_ - 1].x = x;
        samples_[count_ - 1].y = y;
        return;
    }

    if (count_ > 0 && samples_[count_ - 1].x == x &&
        samples_[count_ - 1].y == y) {
        return;
    }

    TrimSamples();
    samples_[count_++] = Sample{x, y, nowMs};
}

int Detector::PeakDirectionalSpeed(Direction direction, int startIndex) const {
    if (count_ < 2 || direction == Direction::None) {
        return 0;
    }
    if (startIndex < 0) {
        startIndex = 0;
    }

    double best = 0.0;
    for (int i = startIndex; i < count_; ++i) {
        for (int j = i + 1; j < count_; ++j) {
            const int dtMs =
                static_cast<int>(samples_[j].timeMs - samples_[i].timeMs);
            if (dtMs < kMinSpeedWindowMs) {
                continue;
            }
            if (dtMs > kMaxSpeedWindowMs) {
                break;
            }

            int directionalDelta = 0;
            if (direction == Direction::Left) {
                directionalDelta = samples_[i].x - samples_[j].x;
            } else if (direction == Direction::Right) {
                directionalDelta = samples_[j].x - samples_[i].x;
            } else if (direction == Direction::Up) {
                directionalDelta = samples_[i].y - samples_[j].y;
            } else if (direction == Direction::Down) {
                directionalDelta = samples_[j].y - samples_[i].y;
            }

            if (directionalDelta <= 0) {
                continue;
            }

            const double speed =
                static_cast<double>(directionalDelta) * 1000.0 / dtMs;
            best = std::max(best, speed);
        }
    }

    return static_cast<int>(best + 0.5);
}

Direction Detector::Finish(int windowDx, int windowDy,
                           std::uint64_t nowMs, const Config& config) {
    if (!tracking_) {
        return Direction::None;
    }

    const int releaseX = samples_[count_ - 1].x;
    const int releaseY = samples_[count_ - 1].y;
    AddSample(releaseX, releaseY, nowMs);
    if (nowMs > samples_[count_ - 1].timeMs) {
        // Add a stationary sample at the actual release time.  Without this,
        // a fling followed by a pause would look like it was released while
        // still moving.
        TrimSamples();
        samples_[count_++] = Sample{releaseX, releaseY, nowMs};
    }
    tracking_ = false;

    if (count_ < 2) {
        return Direction::None;
    }

    const int minDistance = std::max(20, config.minDistancePx);
    const int minSpeed = std::max(50, config.minSpeedPxPerSecond);

    const Sample& last = samples_[count_ - 1];
    const int cursorDx = last.x - startX_;
    const int cursorDy = last.y - startY_;

    if (AbsInt(windowDx) < 20 && AbsInt(windowDy) < 20) {
        return Direction::None;
    }

    // Reject the physically inconsistent case where the pointer and the
    // window end on opposite sides of their starting positions.
    if ((windowDx > 20 && cursorDx < -20) ||
        (windowDx < -20 && cursorDx > 20) ||
        (windowDy > 20 && cursorDy < -20) ||
        (windowDy < -20 && cursorDy > 20)) {
        return Direction::None;
    }

    if (last.timeMs == startTimeMs_) {
        return Direction::None;
    }

    // The last movement decides the direction, not the displacement from
    // mouse-down.  This makes any amount of earlier movement (including an
    // opposite wind-up) irrelevant.
    int directionReferenceIndex = 0;
    for (int i = count_ - 2; i >= 0; --i) {
        if (last.timeMs - samples_[i].timeMs >= kDirectionWindowMs) {
            directionReferenceIndex = i;
            break;
        }
        directionReferenceIndex = i;
    }

    const Sample& directionReference = samples_[directionReferenceIndex];
    const int directionDx = last.x - directionReference.x;
    const int directionDy = last.y - directionReference.y;
    const int absDirectionDx = AbsInt(directionDx);
    const int absDirectionDy = AbsInt(directionDy);

    const int minDirectionDelta = std::max(8, minDistance / 10);
    if (absDirectionDx < minDirectionDelta &&
        absDirectionDy < minDirectionDelta) {
        return Direction::None;
    }

    Direction direction = Direction::None;
    if (absDirectionDx > 0 &&
        absDirectionDx * 4 >= absDirectionDy * 5) {
        direction = directionDx < 0 ? Direction::Left : Direction::Right;
    } else if (absDirectionDy > 0 &&
               absDirectionDy * 4 >= absDirectionDx * 5) {
        direction = directionDy < 0 ? Direction::Up : Direction::Down;
    } else {
        return Direction::None;
    }

    // Measure the final flick from its wind-up peak, so moving a little in
    // the opposite direction first does not shorten or reverse the gesture.
    int runStartIndex = 0;
    while (runStartIndex < count_ - 1 &&
           last.timeMs - samples_[runStartIndex].timeMs >
               static_cast<std::uint64_t>(kRunWindowMs)) {
        ++runStartIndex;
    }

    int extremeIndex = runStartIndex;
    for (int i = runStartIndex + 1; i < count_; ++i) {
        if (direction == Direction::Left) {
            if (samples_[i].x >= samples_[extremeIndex].x) {
                extremeIndex = i;
            }
        } else if (direction == Direction::Right) {
            if (samples_[i].x <= samples_[extremeIndex].x) {
                extremeIndex = i;
            }
        } else if (direction == Direction::Up) {
            if (samples_[i].y >= samples_[extremeIndex].y) {
                extremeIndex = i;
            }
        } else if (direction == Direction::Down) {
            if (samples_[i].y <= samples_[extremeIndex].y) {
                extremeIndex = i;
            }
        }
    }

    const Sample& extreme = samples_[extremeIndex];
    int runDistance = 0;
    if (direction == Direction::Left) {
        runDistance = extreme.x - last.x;
    } else if (direction == Direction::Right) {
        runDistance = last.x - extreme.x;
    } else if (direction == Direction::Up) {
        runDistance = extreme.y - last.y;
    } else if (direction == Direction::Down) {
        runDistance = last.y - extreme.y;
    }

    if (runDistance < minDistance) {
        return Direction::None;
    }

    const std::uint64_t runDurationMs = last.timeMs - extreme.timeMs;
    if (runDurationMs == 0) {
        return Direction::None;
    }
    const int runAverageSpeed = static_cast<int>(
        runDistance * 1000 / runDurationMs);
    if (runAverageSpeed * 4 < minSpeed * 3) {
        return Direction::None;
    }

    // Compare the flick with the motion immediately before it.  A steady
    // drag has similar speed before and after; a real flick accelerates out
    // of a slower movement, a pause, or an opposite wind-up.
    int precedingStartIndex = extremeIndex;
    while (precedingStartIndex > 0 &&
           extreme.timeMs - samples_[precedingStartIndex - 1].timeMs <=
               static_cast<std::uint64_t>(kRunWindowMs)) {
        --precedingStartIndex;
    }

    int precedingSpeed = 0;
    if (precedingStartIndex < extremeIndex) {
        const Sample& preceding = samples_[precedingStartIndex];
        const std::uint64_t precedingDurationMs =
            extreme.timeMs - preceding.timeMs;
        if (precedingDurationMs >= 40) {
            int precedingDistance = 0;
            if (direction == Direction::Left) {
                precedingDistance = preceding.x - extreme.x;
            } else if (direction == Direction::Right) {
                precedingDistance = extreme.x - preceding.x;
            } else if (direction == Direction::Up) {
                precedingDistance = preceding.y - extreme.y;
            } else if (direction == Direction::Down) {
                precedingDistance = extreme.y - preceding.y;
            }

            if (precedingDistance > 0) {
                precedingSpeed = static_cast<int>(
                    precedingDistance * 1000 / precedingDurationMs);
            }
        }
    }

    if (precedingSpeed * 100 >= minSpeed * 55 &&
        runAverageSpeed * 10 < precedingSpeed * 14) {
        return Direction::None;
    }

    if (PeakDirectionalSpeed(direction, extremeIndex) < minSpeed) {
        return Direction::None;
    }

    return direction;
}

}  // namespace swipe
