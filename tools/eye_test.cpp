// 瞳孔定位离线评测工具（不参与主工程编译）。
// 用法: eye_test [pupil|baseline] [每个位置的重复次数]
//   pupil    用 src/PupilLocator 的 Hough 圆定位（默认）
//   baseline 用仓库原 findPupil 的 OTSU 质心法（对照组）
//
// 测试数据为程序合成的眼睛图（160x64，与真实眼框量级一致）：
// 浅灰皮肤 + 白色巩膜 + 深色虹膜 + 黑瞳孔，瞳孔中心可在眼框内上下左右移动，
// 真值已知，因此可以算出每次定位的像素误差。每个位置重复多次并叠加不同
// 随机高斯噪声，报告平均误差 / 最大误差 / 成功率。
#include "../src/PupilLocator.h"
#include <opencv2/opencv.hpp>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

const int W = 160, H = 64;
const int kIrisR = 17;    // 虹膜半径
const int kPupilR = 7;    // 瞳孔半径

// 合成一只眼睛，返回 BGR 图；pc 为瞳孔中心（图像像素坐标）。
cv::Mat makeEye(const cv::Point& pc, double noiseSigma, int seed) {
    cv::Mat img(H, W, CV_8UC3, cv::Scalar(205, 195, 185));            // 皮肤
    cv::ellipse(img, cv::Point(W / 2, H / 2), cv::Size(68, 24), 0, 0, 360,
                cv::Scalar(240, 240, 245), cv::FILLED, cv::LINE_AA);  // 巩膜
    cv::circle(img, pc, kIrisR, cv::Scalar(120, 70, 40), cv::FILLED, cv::LINE_AA); // 虹膜
    cv::circle(img, pc, kPupilR, cv::Scalar(25, 25, 25), cv::FILLED, cv::LINE_AA); // 瞳孔
    cv::circle(img, cv::Point(pc.x - 3, pc.y - 3), 2, cv::Scalar(255, 255, 255),
               cv::FILLED, cv::LINE_AA);                              // 高光

    // 上眼睑阴影：压暗眼球上方一窄条（保留瞳孔可见），带渐变避免硬边
    img(cv::Rect(0, 0, W, 10)) *= 0.55;
    for (int y = 10; y < 16; ++y)
        img(cv::Rect(0, y, W, 1)) *= 1.0 - 0.08 * (16 - y);

    if (noiseSigma > 0) {
        cv::Mat noise(img.size(), CV_8UC3);
        cv::RNG rng((uint64_t)seed * 2654435761u + 12345u);
        rng.fill(noise, cv::RNG::NORMAL, 0, noiseSigma);
        cv::add(img, noise, img);
    }
    return img;
}

// 仓库原版 findPupil 的 OTSU 质心法（对照组，逻辑与 GazeTracker::findPupil 一致）
bool otsuPupil(const cv::Mat& eyeBGR, cv::Point2f& out) {
    cv::Mat gray;
    cv::cvtColor(eyeBGR, gray, cv::COLOR_BGR2GRAY);
    cv::GaussianBlur(gray, gray, cv::Size(5, 5), 0);
    cv::Mat bin;
    cv::threshold(gray, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);
    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);
    double darkRatio = cv::countNonZero(bin) / (double)(bin.rows * bin.cols);
    if (darkRatio < 0.02 || darkRatio > 0.6) return false;
    cv::Moments m = cv::moments(bin, true);
    if (m.m00 < 20.0) return false;
    out.x = (float)(m.m10 / m.m00);
    out.y = (float)(m.m01 / m.m00);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    std::string method = argc > 1 ? argv[1] : "pupil";
    int repeats = argc > 2 ? std::atoi(argv[2]) : 3;
    bool useHough = (method != "baseline");

    // 瞳孔中心偏移网格：眼框中心 (80,32)，上下左右各 ±24 像素
    const int offs[5] = { -24, -12, 0, 12, 24 };
    const double noiseLevels[3] = { 0.0, 6.0, 12.0 };
    // 默认只跑无噪声档位（25 位置 x repeats 次）；加噪声档位很慢（NL-means），
    // 完整评测时用环境变量 PUPIL_TEST_FULL=1 打开
    const bool full = std::getenv("PUPIL_TEST_FULL") != nullptr;
    const int nNoise = full ? 3 : 1;

    double sumErr = 0, maxErr = 0;
    int nOk = 0, nTotal = 0, nHough = 0;

    for (int dy : offs) {
        for (int dx : offs) {
            cv::Point pc(W / 2 + dx, H / 2 + dy);
            for (int n = 0; n < nNoise; ++n) {
                for (int k = 0; k < repeats; ++k) {
                    cv::Mat eye = makeEye(pc, noiseLevels[n], dx * 31 + dy * 7 + k * 13);
                    cv::Point2f est;
                    bool ok;
                    if (useHough) {
                        PupilLocator loc;
                        PupilResult r = loc.locate(eye);
                        ok = r.found;
                        est = r.center;
                        if (r.viaHough) nHough++;
                    } else {
                        ok = otsuPupil(eye, est);
                    }
                    ++nTotal;
                    if (!ok) continue;
                    ++nOk;
                    double e = std::hypot(est.x - pc.x, est.y - pc.y);
                    sumErr += e;
                    if (e > maxErr) maxErr = e;
                }
            }
        }
    }

    std::cout << "method=" << (useHough ? "pupil(Hough)" : "baseline(OTSU)")
              << "  cases=" << nTotal << "  found=" << nOk
              << "  avgErr=" << (nOk ? sumErr / nOk : 0.0) << " px"
              << "  maxErr=" << maxErr << " px";
    if (useHough) std::cout << "  viaHough=" << nHough;
    std::cout << "\n";
    return 0;
}
