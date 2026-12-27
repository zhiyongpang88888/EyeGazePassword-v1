#pragma once

#include <string>

// 前向声明，避免在头文件里引入 sapi.h / COM 头。
struct ISpVoice;

// Windows SAPI 语音播报。初始化失败时所有 say() 都是空操作。
class VoiceGuide {
public:
    VoiceGuide();
    ~VoiceGuide();

    bool init();
    bool ready() const { return voice_ != nullptr; }

    void setEnabled(bool on);
    bool enabled() const { return enabled_; }
    bool toggle();

    // 有中文语音时读 zh，否则读 en；异步播报，不阻塞视频循环。
    void say(const std::wstring& zh, const std::wstring& en);
    void stop();

private:
    VoiceGuide(const VoiceGuide&) = delete;
    VoiceGuide& operator=(const VoiceGuide&) = delete;

    ISpVoice* voice_ = nullptr;
    bool enabled_ = true;
    bool chineseVoice_ = false;
};
