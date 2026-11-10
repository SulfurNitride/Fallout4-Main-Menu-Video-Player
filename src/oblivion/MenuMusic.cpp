#include "PCH.h"

#include "MenuMusic.h"

#include <MinHook.h>
#include <unknwn.h>

namespace
{
    // {E436EBB3-524F-11CE-9F53-0020AF0BA770} CLSID_FilterGraph
    constexpr GUID kFilterGraph{ 0xE436EBB3, 0x524F, 0x11CE, { 0x9F, 0x53, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70 } };
    // {56A868B3-0AD4-11CE-B03A-0020AF0BA770} IID_IBasicAudio
    constexpr GUID kBasicAudio{ 0x56A868B3, 0x0AD4, 0x11CE, { 0xB0, 0x3A, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70 } };
    // IBasicAudio derives from IDispatch: IUnknown (0-2), IDispatch (3-6), put_Volume 7, get_Volume 8.
    constexpr std::size_t kPutVolume = 7;
    constexpr std::size_t kGetVolume = 8;
    constexpr long kSilent = -10000;  // hundredths of a decibel

    using CoCreateInstanceFn = HRESULT(__stdcall*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
    using PutVolumeFn = HRESULT(__stdcall*)(void*, long);
    using GetVolumeFn = HRESULT(__stdcall*)(void*, long*);

    CoCreateInstanceFn originalCreate{};
    std::mutex mutex;
    IUnknown* audio{};  // newest graph's IBasicAudio; we hold one reference
    long saved{ 0 };
    bool haveSaved{ false };
    bool muted{ false };
    bool loggedFailure{ false };
    unsigned graphsSeen{ 0 };

    HRESULT __stdcall HookedCreate(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID iid, LPVOID* result)
    {
        const HRESULT status = originalCreate(clsid, outer, context, iid, result);
        if (SUCCEEDED(status) && result && *result && IsEqualGUID(clsid, kFilterGraph)) {
            void* basic{};
            if (SUCCEEDED(static_cast<IUnknown*>(*result)->QueryInterface(kBasicAudio, &basic)) && basic) {
                std::scoped_lock lock(mutex);
                if (audio) audio->Release();
                audio = static_cast<IUnknown*>(basic);
                haveSaved = muted = loggedFailure = false;
                spdlog::info("DirectShow filter graph #{} created; its volume is now tracked", ++graphsSeen);
            }
        }
        return status;
    }

    template <class Function> Function Method(IUnknown* object, std::size_t slot)
    {
        return reinterpret_cast<Function>((*reinterpret_cast<void***>(object))[slot]);
    }
}

void MenuMusic::Install()
{
    const auto status = MH_CreateHookApi(L"ole32.dll", "CoCreateInstance", reinterpret_cast<void*>(HookedCreate),
                                         reinterpret_cast<void**>(&originalCreate));
    if (status != MH_OK) throw std::runtime_error(std::format("Could not hook CoCreateInstance ({})",
                                                              MH_StatusToString(status)));
}

void MenuMusic::Set(bool mute)
{
    std::scoped_lock lock(mutex);
    if (!audio || (!mute && !muted)) return;
    if (mute) {
        if (!haveSaved) {
            long current{};
            // The graph may not have an audio renderer yet; retry on later frames.
            if (FAILED(Method<GetVolumeFn>(audio, kGetVolume)(audio, &current))) return;
            saved = current;
            haveSaved = true;
        }
        const HRESULT status = Method<PutVolumeFn>(audio, kPutVolume)(audio, kSilent);
        if (SUCCEEDED(status)) {
            if (!muted) spdlog::info("Menu music muted (was {} / 100 dB)", saved);
            muted = true;
        } else if (!loggedFailure) {
            loggedFailure = true;
            spdlog::warn("Menu music: put_Volume failed ({:#x})", static_cast<unsigned>(status));
        }
    } else {
        Method<PutVolumeFn>(audio, kPutVolume)(audio, saved);
        muted = false;
        spdlog::info("Menu music restored");
    }
}
