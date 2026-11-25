#pragma once
#include <string>

// 前向声明，避免在头文件里引入 SAPI/COM 头
struct ISpVoice;

// 基于 Windows SAPI 的语音指导：异步播报，不阻塞视频循环。
// 优先使用系统中文语音；没有中文语音时自动改用英文提示。
class VoiceGuide {
public:
    VoiceGuide();
    ~VoiceGuide();

    bool available() const { return voice_ != nullptr; }
    bool enabled() const { return enabled_; }
    bool chineseVoice() const { return chineseVoice_; }

    // 延迟初始化：等 OpenCV 首次检测（并行后端）完成后再初始化 COM/SAPI，
    // 避免影响 OpenCV 的插件/并行后端初始化。
    bool init();

    void setEnabled(bool on);
    void toggle() { setEnabled(!enabled_); }

    // zh 为中文提示，en 为英文备用提示；无中文语音时说 en
    void say(const std::wstring& zh, const std::wstring& en = L"");
    void stop();

private:
    bool initVoice();

    ISpVoice* voice_ = nullptr;
    bool enabled_ = true;
    bool chineseVoice_ = false;

    VoiceGuide(const VoiceGuide&) = delete;
    VoiceGuide& operator=(const VoiceGuide&) = delete;
};
