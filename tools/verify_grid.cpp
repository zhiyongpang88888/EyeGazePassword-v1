#include "GazeCalibrator.h"
#include "GazeSelector.h"
#include "PasswordGate.h"
#include <cassert>
#include <iostream>
// Synthetic centers allow a clean checkout to run this test without personal data.
#ifdef NDEBUG
#error Compile without NDEBUG to enable the test assertions.
#endif
int main(int argc, char** argv) {
    GazeCalibrator cal(true);
    if (argc == 2) {
        assert(cal.load(argv[1]));
    } else {
        cal.begin();
        for (int i = 0; i < GazeCalibrator::kSamplesPerCell; ++i)
            cal.addSample({0.f, i % 2 == 0 ? 180.f : 200.f});
        assert(cal.consumeRejectedCell() && cal.targetCell() == 1);
        for (int i = 0; i < 6; ++i) {
            const cv::Point2f point(0.2f * (i % 3 - 1), 200.f + 5.f * (i / 3));
            for (int j = 0; j < GazeCalibrator::kSamplesPerCell; ++j)
                cal.addSample(point);
        }
        assert(cal.isCalibrated());
    }
    GazeSelector selector;
    PasswordGate gate;
    auto now = GazeSelector::Clock::now();
    for (std::string digits : {"1234","1111"}) {
        gate.clear();
        assert(gate.state()==0 && gate.entered().empty());
        for (char digit : digits) {
            int cell = digit-'0';
            selector.updateCell(0,false,now);
            for (int k=0;k<=12;++k) {
                auto s=selector.updateCell(cal.mapToCell(cal.centerOf(cell)),true,now);
                assert(s.selected==(k==10));
                if (s.selected) gate.inputDigit(char('0'+s.cell));
                now+=std::chrono::milliseconds(100);
            }
        }
        assert(gate.entered()==digits && gate.state()==(digits=="1234"?1:2));
        std::cout<<gate.entered()<<" state="<<gate.state()<<" PASS\n";
    }
}
