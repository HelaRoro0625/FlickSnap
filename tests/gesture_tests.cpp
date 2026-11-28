#include <cstdint>
#include <iostream>
#include <string>

#include "gesture.h"

namespace {

int failures = 0;

void Expect(bool condition, const char* name, const std::string& detail = {}) {
    if (condition) {
        std::cout << "[PASS] " << name << "\n";
    } else {
        ++failures;
        std::cout << "[FAIL] " << name;
        if (!detail.empty()) {
            std::cout << " (" << detail << ")";
        }
        std::cout << "\n";
    }
}

const char* DirectionName(swipe::Direction direction) {
    switch (direction) {
        case swipe::Direction::Left:
            return "Left";
        case swipe::Direction::Right:
            return "Right";
        case swipe::Direction::Up:
            return "Up";
        case swipe::Direction::Down:
            return "Down";
        default:
            return "None";
    }
}

swipe::Direction RunGesture(int startX, int startY, int deltaX, int deltaY,
                            int steps, int stepMs,
                            const swipe::Config& config) {
    swipe::Detector detector;
    detector.Start(startX, startY, 0);
    for (int i = 1; i <= steps; ++i) {
        const int x = startX + deltaX * i / steps;
        const int y = startY + deltaY * i / steps;
        detector.AddSample(x, y,
                           static_cast<std::uint64_t>(i * stepMs));
    }
    return detector.Finish(deltaX, deltaY,
                           static_cast<std::uint64_t>(steps * stepMs),
                           config);
}

void TestFastLeft() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(800, 400, -300, 0, 10, 10, config);
    Expect(result == swipe::Direction::Left, "fast left swipe",
           DirectionName(result));
}

void TestFastRight() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(200, 400, 300, 0, 10, 10, config);
    Expect(result == swipe::Direction::Right, "fast right swipe",
           DirectionName(result));
}

void TestWindUpBeforeLeftFlick() {
    swipe::Config config;
    swipe::Detector detector;
    detector.Start(500, 400, 0);
    detector.AddSample(540, 400, 50);  // small wind-up to the right
    for (int i = 1; i <= 8; ++i) {
        detector.AddSample(540 - i * 30, 400,
                           static_cast<std::uint64_t>(50 + i * 10));
    }
    const swipe::Direction result =
        detector.Finish(-200, 0, 140, config);
    Expect(result == swipe::Direction::Left,
           "wind-up before left flick", DirectionName(result));
}

void TestSlowDragRejected() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(900, 400, -300, 0, 30, 100, config);
    Expect(result == swipe::Direction::None, "slow drag rejected",
           DirectionName(result));
}

void TestNormalDragRejected() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(900, 400, -300, 0, 10, 50, config);
    Expect(result == swipe::Direction::None, "normal drag rejected",
           DirectionName(result));
}

void TestSteadyFastDragRejected() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(1000, 400, -500, 0, 10, 50, config);
    Expect(result == swipe::Direction::None,
           "steady fast drag rejected", DirectionName(result));
}

void TestShortDistanceRejected() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(800, 400, -80, 0, 4, 10, config);
    Expect(result == swipe::Direction::None, "short distance rejected",
           DirectionName(result));
}

void TestFastUp() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(400, 800, 0, -300, 10, 10, config);
    Expect(result == swipe::Direction::Up, "fast up swipe",
           DirectionName(result));
}

void TestFastDown() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(400, 200, 0, 300, 10, 10, config);
    Expect(result == swipe::Direction::Down, "fast down swipe",
           DirectionName(result));
}

void TestSlowVerticalRejected() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(400, 800, 0, -300, 30, 100, config);
    Expect(result == swipe::Direction::None,
           "slow vertical drag rejected", DirectionName(result));
}

void TestDiagonalRejected() {
    const swipe::Config config;
    const swipe::Direction result =
        RunGesture(800, 800, -200, -200, 10, 10, config);
    Expect(result == swipe::Direction::None, "diagonal drag rejected",
           DirectionName(result));
}

void TestCursorDirectionMismatch() {
    swipe::Detector detector;
    const swipe::Config config;
    detector.Start(500, 400, 0);
    for (int i = 1; i <= 10; ++i) {
        detector.AddSample(500 + i * 30, 400,
                           static_cast<std::uint64_t>(i * 10));
    }
    const swipe::Direction result =
        detector.Finish(-300, 0, 100, config);
    Expect(result == swipe::Direction::None,
           "cursor/window direction mismatch rejected",
           DirectionName(result));
}

void TestFlingThenPause() {
    swipe::Config config;
    swipe::Detector detector;
    detector.Start(800, 400, 0);
    for (int i = 1; i <= 8; ++i) {
        detector.AddSample(800 - i * 30, 400,
                           static_cast<std::uint64_t>(i * 10));
    }
    // The pointer rests after the fling, so release velocity is zero.  This
    // should not be treated as a flick.
    detector.AddSample(560, 400, 900);
    const swipe::Direction result =
        detector.Finish(-240, 0, 900, config);
    Expect(result == swipe::Direction::None, "fling followed by pause",
           DirectionName(result));
}

void TestBurstAfterSlowDrag() {
    swipe::Config config;
    swipe::Detector detector;
    detector.Start(900, 400, 0);
    for (int i = 1; i <= 10; ++i) {
        detector.AddSample(900 - i * 5, 400,
                           static_cast<std::uint64_t>(i * 100));
    }
    // Last 200 px happen in 100 ms.
    for (int i = 1; i <= 5; ++i) {
        detector.AddSample(850 - i * 40, 400,
                           static_cast<std::uint64_t>(1000 + i * 20));
    }
    const swipe::Direction result =
        detector.Finish(-250, 0, 1100, config);
    Expect(result == swipe::Direction::Left,
           "fast final burst after slow drag", DirectionName(result));
}

void TestRestartResets() {
    swipe::Config config;
    swipe::Detector detector;
    detector.Start(800, 400, 0);
    detector.AddSample(500, 400, 100);
    const swipe::Direction first = detector.Finish(-300, 0, 100, config);
    const swipe::Direction second = detector.Finish(-300, 0, 200, config);
    Expect(first == swipe::Direction::Left && second == swipe::Direction::None,
           "finish resets detector");
}

void TestMinimumSpeedBoundary() {
    swipe::Config config;
    config.minSpeedPxPerSecond = 1200;
    const swipe::Direction tooSlow =
        RunGesture(800, 400, -240, 0, 10, 25, config);
    const swipe::Direction fast =
        RunGesture(800, 400, -240, 0, 10, 10, config);
    Expect(tooSlow == swipe::Direction::None,
           "speed threshold rejects slow swipe", DirectionName(tooSlow));
    Expect(fast == swipe::Direction::Left,
           "speed threshold accepts fast swipe", DirectionName(fast));
}

}  // namespace

int main() {
    TestFastLeft();
    TestFastRight();
    TestWindUpBeforeLeftFlick();
    TestSlowDragRejected();
    TestNormalDragRejected();
    TestSteadyFastDragRejected();
    TestShortDistanceRejected();
    TestFastUp();
    TestFastDown();
    TestSlowVerticalRejected();
    TestDiagonalRejected();
    TestCursorDirectionMismatch();
    TestFlingThenPause();
    TestBurstAfterSlowDrag();
    TestRestartResets();
    TestMinimumSpeedBoundary();

    if (failures != 0) {
        std::cout << failures << " test(s) failed.\n";
        return 1;
    }

    std::cout << "All gesture tests passed.\n";
    return 0;
}
