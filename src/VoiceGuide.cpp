#include "VoiceGuide.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <sapi.h>

#include <cwchar>
#include <iostream>

namespace {

bool looksChinese(const wchar_t* s)
{
    if (!s)
        return false;
    return std::wcsstr(s, L"Chinese") != nullptr ||
           std::wcsstr(s, L"中文") != nullptr ||
           std::wcsstr(s, L"Simplified") != nullptr ||
           std::wcsstr(s, L"804") != nullptr ||
           std::wcsstr(s, L"404") != nullptr;
}

}  // namespace

VoiceGuide::VoiceGuide() = default;

VoiceGuide::~VoiceGuide()
{
    // 退出阶段不再 Purge/CoUninitialize：SAPI 的异步播报线程可能仍在运行，
    // 在这里同步等待或释放 COM 容易造成退出卡顿/崩溃，交给进程结束清理即可。
    if (voice_) {
        voice_->Release();
        voice_ = nullptr;
    }
}

bool VoiceGuide::init()
{
    if (voice_)
        return true;

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hrCom) && hrCom != RPC_E_CHANGED_MODE) {
        std::cout << "[VOICE] CoInitializeEx failed\n";
        return false;
    }

    const HRESULT hr = CoCreateInstance(
        CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice,
        reinterpret_cast<void**>(&voice_));
    if (FAILED(hr) || !voice_) {
        voice_ = nullptr;
        std::cout << "[VOICE] SAPI voice unavailable\n";
        return false;
    }

    voice_->SetRate(0);
    voice_->SetVolume(100);

    // 枚举系统语音，优先选中文。注意：有的中文语音没有 Language 字段，
    // 所以还要检查 token 的默认描述。
    ISpObjectTokenCategory* category = nullptr;
    const HRESULT hrCat = CoCreateInstance(
        CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL,
        IID_ISpObjectTokenCategory, reinterpret_cast<void**>(&category));
    if (SUCCEEDED(hrCat) && category) {
        category->SetId(SPCAT_VOICES, FALSE);

        IEnumSpObjectTokens* tokens = nullptr;
        if (SUCCEEDED(category->EnumTokens(nullptr, nullptr, &tokens)) && tokens) {
            ULONG count = 0;
            tokens->GetCount(&count);
            for (ULONG i = 0; i < count; ++i) {
                ISpObjectToken* token = nullptr;
                if (FAILED(tokens->Item(i, &token)) || !token)
                    continue;

                LPWSTR language = nullptr;
                LPWSTR description = nullptr;
                token->GetStringValue(L"Language", &language);
                token->GetStringValue(nullptr, &description);

                if (looksChinese(language) || looksChinese(description)) {
                    if (SUCCEEDED(voice_->SetVoice(token)))
                        chineseVoice_ = true;
                }

                if (language)
                    CoTaskMemFree(language);
                if (description)
                    CoTaskMemFree(description);
                token->Release();

                if (chineseVoice_)
                    break;
            }
            tokens->Release();
        }
        category->Release();
    }

    std::cout << "[VOICE] SAPI ready, Chinese voice="
              << (chineseVoice_ ? "yes" : "no") << "\n";
    return true;
}

void VoiceGuide::setEnabled(bool on)
{
    enabled_ = on;
    if (!on)
        stop();
}

bool VoiceGuide::toggle()
{
    setEnabled(!enabled_);
    return enabled_;
}

void VoiceGuide::say(const std::wstring& zh, const std::wstring& en)
{
    if (!enabled_ || !voice_)
        return;

    const std::wstring& text = (chineseVoice_ || en.empty()) ? zh : en;
    if (text.empty())
        return;

    const DWORD flags = static_cast<DWORD>(
        SPF_ASYNC | SPF_IS_NOT_XML | SPF_PURGEBEFORESPEAK);
    voice_->Speak(text.c_str(), flags, nullptr);
}

void VoiceGuide::stop()
{
    if (!voice_)
        return;
    const DWORD flags = static_cast<DWORD>(SPF_PURGEBEFORESPEAK | SPF_ASYNC);
    voice_->Speak(nullptr, flags, nullptr);
}
