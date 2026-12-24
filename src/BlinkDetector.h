#pragma once
#include <chrono>

// 眨眼检测：脸部仍在、但瞳孔连续丢失一小段时间后又恢复 => 判为一次眨眼。
// 只依赖"这一帧有没有脸、找到几个瞳孔"，不依赖 OpenCV，方便离线自测。
class BlinkDetector {
public:
    int minClosedFrames = 4;    // 瞳孔连续丢失至少这么多帧才判为眨眼（太短可能是偶发漏检）
    int maxClosedFrames = 30;   // 超过这么多帧视为长时间闭眼/丢失，不触发
    int cooldownMs = 700;       // 两次确认之间的最小间隔（毫秒）

    // 每帧调用：faceFound=是否检到人脸，pupils=本帧找到的瞳孔数（0 表示可能闭眼）
    // 返回 true 表示"一次眨眼完成"（瞳孔刚刚恢复），可以直接拿来做确认/回车
    bool update(bool faceFound, int pupils)
    {
        if (pupils > 0) {
            const int closed = closedFrames_;
            closedFrames_ = 0;
            if (closed >= minClosedFrames && closed <= maxClosedFrames) {
                const long long now = nowMs();
                if (now - lastFireMs_ >= (long long)cooldownMs) {
                    lastFireMs_ = now;
                    return true;
                }
            }
            return false;
        }
        // 本帧没找到瞳孔
        if (faceFound) {
            ++closedFrames_;        // 有脸没瞳孔：计为闭眼候选
        } else {
            closedFrames_ = 0;      // 脸都丢了：不当作眨眼，避免误触
        }
        return false;
    }

    void reset() { closedFrames_ = 0; }
    bool closed() const { return closedFrames_ > 0; }
    int closedFrames() const { return closedFrames_; }

private:
    static long long nowMs()
    {
        using namespace std::chrono;
        return (long long)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    int closedFrames_ = 0;
    long long lastFireMs_ = -1000000;
};
