#pragma once

// 眨眼扫描选择器（改进方向 3 —— 防抖与交互）
//
// 背景：单摄像头 + Haar 级联在向上/侧向看时，瞳孔常被上眼皮遮住，
// 纯视线判格在边缘格容易误判；而「有瞳孔 / 无瞳孔」是二值信号，判定稳定。
// 所以这里提供一种不依赖视线方向的输入方式：
//   九宫格按固定节拍依次高亮（1→2→…→9 循环），
//   用户在目标数字高亮时眨一下眼即可完成一次选择。
//
// 本类只做纯逻辑状态机（不依赖 OpenCV），主循环每帧喂入「本帧是否闭眼」即可，
// 便于单独验证时序，也方便以后替换成其它确认手势（长凝视、点头等）。

class BlinkScanner {
public:
    // 每格高亮帧数（主循环 waitKey(30)，24 帧 ≈ 0.72 秒扫过一格）
    static constexpr int kScanFrames      = 24;
    // 闭眼帧数落在 [kMinClosedFrames, kMaxClosedFrames] 才算一次「眨眼」：
    // 1 帧是检测噪声，闭太久（> 15 帧）应视为眯眼/低头而不是选择
    static constexpr int kMinClosedFrames = 2;
    static constexpr int kMaxClosedFrames = 15;
    // 一次确认后的冷却帧数：防止同一次眨眼在睁眼后的几帧内被连记两位
    static constexpr int kCooldownFrames  = 20;

    // 每帧调用一次。eyesClosed：本帧是否「有脸但找不到瞳孔」；suppressPick：只推进
    // 扫描、不产生选择（标定中/标定后的冷却期）。返回刚确认的数字 1~9，未选中返回 0。
    int update(bool eyesClosed, bool suppressPick)
    {
        advanceScan();
        if (cooldown_ > 0) --cooldown_;

        if (eyesClosed) {
            ++closedFrames_;
            return 0;
        }

        // 眼睛重新睁开：闭眼时长合理且不在冷却期，才算一次有效眨眼
        int picked = 0;
        if (closedFrames_ >= kMinClosedFrames && closedFrames_ <= kMaxClosedFrames &&
            cooldown_ == 0 && !suppressPick) {
            picked = currentDigit();
            cooldown_ = kCooldownFrames;
            scanIndex_ = 0;   // 确认后回到 1，便于连续输入下一位
            scanTick_ = 0;
        }
        closedFrames_ = 0;
        return picked;
    }

    // 清空状态（切换输入方式、标定开始/结束时调用）
    void reset()
    {
        scanIndex_ = 0;
        scanTick_ = 0;
        closedFrames_ = 0;
        cooldown_ = 0;
    }

    // 当前高亮的数字 1~9（1 左上、5 正中、9 右下）
    int currentDigit() const { return scanIndex_ + 1; }
    int scanIndex() const { return scanIndex_; }
    bool blinking() const { return closedFrames_ > 0; }

    // 当前格已高亮的比例 0..1，供界面画扫描进度条
    float scanProgress() const { return static_cast<float>(scanTick_) / kScanFrames; }

private:
    void advanceScan()
    {
        if (++scanTick_ >= kScanFrames) {
            scanTick_ = 0;
            scanIndex_ = (scanIndex_ + 1) % 9;
        }
    }

    int scanIndex_ = 0;      // 当前高亮格 0..8
    int scanTick_ = 0;       // 当前格已高亮的帧数
    int closedFrames_ = 0;   // 连续闭眼帧数
    int cooldown_ = 0;       // 冷却剩余帧数
};
