#pragma once
#include <cmath>
#include <algorithm>

// One Euro 滤波器：低速时强平滑防抖，高速时低延迟跟随
class OneEuroFilter {
public:
    OneEuroFilter(double minCutoff = 1.2, double beta = 0.02, double dCutoff = 1.0)
        : minCutoff_(minCutoff), beta_(beta), dCutoff_(dCutoff),
        initialized_(false), xPrev_(0.0), dxPrev_(0.0) {
    }

    double filter(double x, double dt = 1.0 / 30.0) {
        if (dt <= 1e-6) dt = 1.0 / 30.0;

        if (!initialized_) {
            initialized_ = true;
            xPrev_ = x;
            dxPrev_ = 0.0;
            return x;
        }

        double dx = (x - xPrev_) / dt;
        double aD = alpha(dCutoff_, dt);
        double edx = aD * dx + (1.0 - aD) * dxPrev_;

        double cutoff = minCutoff_ + beta_ * std::abs(edx);
        double a = alpha(cutoff, dt);

        double xHat = a * x + (1.0 - a) * xPrev_;
        xPrev_ = xHat;
        dxPrev_ = edx;
        return xHat;
    }

    void reset() {
        initialized_ = false;
        xPrev_ = 0.0;
        dxPrev_ = 0.0;
    }

private:
    static double alpha(double cutoff, double dt) {
        const double pi = 3.14159265358979323846;
        double tau = 1.0 / (2.0 * pi * cutoff);
        return 1.0 / (1.0 + tau / dt);
    }

    double minCutoff_;
    double beta_;
    double dCutoff_;
    bool initialized_;
    double xPrev_;
    double dxPrev_;
};

