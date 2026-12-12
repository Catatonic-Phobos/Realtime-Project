// WASAPI Exclusive helpers: format negotiation (16-bit first), stream opening
// and conversion between the device's integer samples and the engine's float.
#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace excl {

enum class Fmt { F32, S16, S24, S32 };

inline const wchar_t* Name(Fmt f) {
    return f == Fmt::S16 ? L"16-bit" : f == Fmt::S24 ? L"24-bit" : f == Fmt::S32 ? L"32-bit" : L"float";
}

// First format the endpoint accepts in exclusive mode. Asking does not open
// or disturb any stream.
inline bool FindFormat(IAudioClient* client, uint32_t rate, bool allowMono,
                       WAVEFORMATEXTENSIBLE& out, Fmt& fmt) {
    static const GUID kPcm = { 1, 0, 0x10, { 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 } };
    static const GUID kFloat = { 3, 0, 0x10, { 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 } };
    const struct { WORD bits, valid; bool isFloat; Fmt fmt; } tries[] = {
        { 16, 16, false, Fmt::S16 }, { 32, 24, false, Fmt::S32 }, { 24, 24, false, Fmt::S24 },
        { 32, 32, false, Fmt::S32 }, { 32, 32, true, Fmt::F32 },
    };
    for (WORD ch = 2; ch >= (allowMono ? 1 : 2); --ch) {
        for (const auto& t : tries) {
            WAVEFORMATEXTENSIBLE w = {};
            w.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            w.Format.nChannels = ch;
            w.Format.nSamplesPerSec = rate;
            w.Format.wBitsPerSample = t.bits;
            w.Format.nBlockAlign = WORD(ch * t.bits / 8);
            w.Format.nAvgBytesPerSec = rate * w.Format.nBlockAlign;
            w.Format.cbSize = sizeof(w) - sizeof(w.Format);
            w.Samples.wValidBitsPerSample = t.valid;
            w.dwChannelMask = ch == 1 ? 0x4 : 0x3;
            w.SubFormat = t.isFloat ? kFloat : kPcm;
            if (client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &w.Format, nullptr) == S_OK) {
                out = w;
                fmt = t.fmt;
                return true;
            }
        }
    }
    return false;
}

// Replaces *client with an initialized exclusive stream, or leaves a fresh
// uninitialized one behind so the caller can fall back to shared mode.
inline HRESULT Open(IMMDevice* dev, IAudioClient** client, uint32_t rate, bool allowMono,
                    int& channels, Fmt& fmt) {
    WAVEFORMATEXTENSIBLE wf = {};
    if (!FindFormat(*client, rate, allowMono, wf, fmt)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
    REFERENCE_TIME defP = 0, minP = 0;
    HRESULT hr = (*client)->GetDevicePeriod(&defP, &minP);
    if (FAILED(hr)) return hr;
    const REFERENCE_TIME period = std::max<REFERENCE_TIME>(minP, 30000); // 3 ms
    // 4 periods (~12 ms): the engine polls from a Sleep(1) loop, and a 6 ms
    // buffer starved whenever the OS delayed it, which sounds like crackle.
    REFERENCE_TIME buffer = period * 4;
    auto reactivate = [&]() {
        (*client)->Release();
        *client = nullptr;
        return dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client);
    };
    hr = (*client)->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, buffer, period, &wf.Format, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 frames = 0;
        (*client)->GetBufferSize(&frames);
        buffer = (REFERENCE_TIME)(10000000.0 * frames / rate + 0.5);
        if (SUCCEEDED(reactivate()))
            hr = (*client)->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, buffer, period, &wf.Format, nullptr);
    }
    if (FAILED(hr)) {
        reactivate();
        return hr;
    }
    channels = wf.Format.nChannels;
    return S_OK;
}

inline void ToFloat(const BYTE* src, Fmt fmt, size_t samples, float* dst) {
    for (size_t i = 0; i < samples; ++i) {
        if (fmt == Fmt::S16) {
            dst[i] = reinterpret_cast<const int16_t*>(src)[i] / 32768.0f;
        } else if (fmt == Fmt::S24) {
            const BYTE* p = src + i * 3;
            const int32_t v = int32_t((uint32_t(p[0]) << 8) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 24));
            dst[i] = v / 2147483648.0f;
        } else if (fmt == Fmt::S32) {
            dst[i] = reinterpret_cast<const int32_t*>(src)[i] / 2147483648.0f;
        } else {
            dst[i] = reinterpret_cast<const float*>(src)[i];
        }
    }
}

// Input must already be clamped to [-1, 1]
//
// 16-bit output is rounded with TPDF dither (+-1 LSB triangular noise). Plain
// truncation makes the error follow the signal: on music that peaks well below
// full scale it sounds like a bit crusher, with quiet harmonics turning to grit.
// Dither turns that error into steady, much less audible noise. A block of
// exact digital silence stays exactly zero (no hiss).
inline void FromFloat(const float* src, Fmt fmt, size_t samples, BYTE* dst) {
    if (fmt == Fmt::S16) {
        static thread_local uint32_t rng = 0x9E3779B9u;
        auto uniform = [&]() {                       // xorshift32 -> [-0.5, 0.5)
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return (float)(rng >> 8) * (1.0f / 16777216.0f) - 0.5f;
        };
        bool silent = true;
        for (size_t i = 0; i < samples && silent; ++i) silent = src[i] == 0.0f;
        int16_t* out = reinterpret_cast<int16_t*>(dst);
        if (silent) { for (size_t i = 0; i < samples; ++i) out[i] = 0; return; }
        for (size_t i = 0; i < samples; ++i) {
            const float v = src[i] * 32767.0f + uniform() + uniform();
            out[i] = (int16_t)std::clamp((int)std::lrintf(v), -32768, 32767);
        }
        return;
    }
    for (size_t i = 0; i < samples; ++i) {
        if (fmt == Fmt::S24) {
            const int32_t v = int32_t(std::lrintf(src[i] * 8388607.0f));
            dst[i * 3] = BYTE(v);
            dst[i * 3 + 1] = BYTE(v >> 8);
            dst[i * 3 + 2] = BYTE(v >> 16);
        } else if (fmt == Fmt::S32) {
            reinterpret_cast<int32_t*>(dst)[i] = int32_t(double(src[i]) * 2147483647.0);
        } else {
            reinterpret_cast<float*>(dst)[i] = src[i];
        }
    }
}

} // namespace excl
