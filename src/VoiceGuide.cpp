#include "VoiceGuide.h"
#include <windows.h>
#include <sapi.h>
#include <cwchar>

VoiceGuide::VoiceGuide()
{
}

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
    if (voice_) return true;
    return initVoice();
}

bool VoiceGuide::initVoice()
{
    // 先尝试 STA（SAPI 的 SpVoice 是 STA 对象）；若主线程已被 OpenCV/MSMF
    // 初始化成 MTA，会返回 RPC_E_CHANGED_MODE，此时仍可尝试 CoCreateInstance。
    // 退出时故意不 CoUninitialize，避免和 SAPI 的异步播报线程竞争。
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HRESULT hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice,
                                  reinterpret_cast<void**>(&voice_));
    if (FAILED(hr) || !voice_) {
        voice_ = nullptr;
        return false;
    }

    voice_->SetRate(0);      // -10..10，0 为正常语速
    voice_->SetVolume(100);  // 0..100

    // 枚举系统语音，找中文（Language 含 804/404）；找不到就用默认语音说英文
    ISpObjectTokenCategory* pCategory = nullptr;
    HRESULT hrCat = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL,
                                     IID_ISpObjectTokenCategory,
                                     reinterpret_cast<void**>(&pCategory));
    if (SUCCEEDED(hrCat) && pCategory) {
        pCategory->SetId(SPCAT_VOICES, FALSE);
        IEnumSpObjectTokens* pEnum = nullptr;
        if (SUCCEEDED(pCategory->EnumTokens(nullptr, nullptr, &pEnum)) && pEnum) {
            ULONG count = 0;
            pEnum->GetCount(&count);
            for (ULONG i = 0; i < count; ++i) {
                ISpObjectToken* pToken = nullptr;
                if (FAILED(pEnum->Item(i, &pToken)) || !pToken) continue;

                LPWSTR lang = nullptr;
                if (SUCCEEDED(pToken->GetStringValue(L"Language", &lang)) && lang) {
                    if (wcsstr(lang, L"804") || wcsstr(lang, L"404") ||
                        wcsstr(lang, L"Chinese") || wcsstr(lang, L"中文")) {
                        voice_->SetVoice(pToken);
                        chineseVoice_ = true;
                    }
                    CoTaskMemFree(lang);
                }
                pToken->Release();
                if (chineseVoice_) break;
            }
            pEnum->Release();
        }
        pCategory->Release();
    }
    return true;
}

void VoiceGuide::setEnabled(bool on)
{
    enabled_ = on;
    if (!on) stop();
}

void VoiceGuide::say(const std::wstring& zh, const std::wstring& en)
{
    if (!enabled_ || !voice_) return;
    const std::wstring& text = (chineseVoice_ || en.empty()) ? zh : en;
    if (text.empty()) return;

    // 异步 + 打断上一句：切到下一步时不会排队积压
    DWORD flags = SPF_ASYNC | SPF_IS_NOT_XML | SPF_PURGEBEFORESPEAK;
    voice_->Speak(text.c_str(), flags, nullptr);
}

void VoiceGuide::stop()
{
    if (voice_)
        voice_->Speak(nullptr, SPF_PURGEBEFORESPEAK | SPF_ASYNC, nullptr);
}
