/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// VideoRecorder.cpp -- NEONBTL-NG: MP4 (H.264 + AAC) recording with Media Foundation, see VideoRecorder.h.
// No precompiled header: Media Foundation needs Windows 10 declarations (the rest of the GUI is built for _WIN32_WINNT 0x0501).

#define _CRT_SECURE_NO_WARNINGS
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <strmif.h>

#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "VideoRecorder.h"

#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace
{

// Media Foundation entry points, loaded at run time (no import of mfplat.dll / mfreadwrite.dll: the emulator starts on systems
// without Media Foundation, only the recording is unavailable there)
typedef HRESULT (STDAPICALLTYPE* PFN_MFStartup)(ULONG, DWORD);
typedef HRESULT (STDAPICALLTYPE* PFN_MFShutdown)();
typedef HRESULT (STDAPICALLTYPE* PFN_MFCreateMediaType)(IMFMediaType**);
typedef HRESULT (STDAPICALLTYPE* PFN_MFCreateSample)(IMFSample**);
typedef HRESULT (STDAPICALLTYPE* PFN_MFCreateMemoryBuffer)(DWORD, IMFMediaBuffer**);
typedef HRESULT (STDAPICALLTYPE* PFN_MFCreateAttributes)(IMFAttributes**, UINT32);
typedef HRESULT (STDAPICALLTYPE* PFN_MFCreateSinkWriterFromURL)(LPCWSTR, IMFByteStream*, IMFAttributes*, IMFSinkWriter**);

struct MfApi
{
    bool ok = false;
    PFN_MFStartup Startup = nullptr;
    PFN_MFShutdown Shutdown = nullptr;
    PFN_MFCreateMediaType CreateMediaType = nullptr;
    PFN_MFCreateSample CreateSample = nullptr;
    PFN_MFCreateMemoryBuffer CreateMemoryBuffer = nullptr;
    PFN_MFCreateAttributes CreateAttributes = nullptr;
    PFN_MFCreateSinkWriterFromURL CreateSinkWriterFromURL = nullptr;
};

bool LoadMfApi(MfApi& api, std::string* err)
{
    if (api.ok) return true;
    HMODULE plat = ::LoadLibraryExW(L"mfplat.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE rw = ::LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (plat == NULL || rw == NULL)
    {
        if (err) *err = "Media Foundation is not available (mfplat.dll / mfreadwrite.dll; Windows N: install the Media Feature Pack)";
        return false;
    }
    api.Startup = (PFN_MFStartup)::GetProcAddress(plat, "MFStartup");
    api.Shutdown = (PFN_MFShutdown)::GetProcAddress(plat, "MFShutdown");
    api.CreateMediaType = (PFN_MFCreateMediaType)::GetProcAddress(plat, "MFCreateMediaType");
    api.CreateSample = (PFN_MFCreateSample)::GetProcAddress(plat, "MFCreateSample");
    api.CreateMemoryBuffer = (PFN_MFCreateMemoryBuffer)::GetProcAddress(plat, "MFCreateMemoryBuffer");
    api.CreateAttributes = (PFN_MFCreateAttributes)::GetProcAddress(plat, "MFCreateAttributes");
    api.CreateSinkWriterFromURL = (PFN_MFCreateSinkWriterFromURL)::GetProcAddress(rw, "MFCreateSinkWriterFromURL");
    api.ok = api.Startup && api.Shutdown && api.CreateMediaType && api.CreateSample && api.CreateMemoryBuffer &&
            api.CreateAttributes && api.CreateSinkWriterFromURL;
    if (!api.ok && err) *err = "Media Foundation: entry points not found";
    return api.ok;
}

MfApi g_mf;
std::mutex g_mfLoadLock;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

std::string HrText(const char* what, HRESULT hr)
{
    char buf[160];
    const char* hint = "";
    if (hr == MF_E_INVALIDMEDIATYPE) hint = " (MF_E_INVALIDMEDIATYPE)";
    else if (hr == MF_E_TOPO_CODEC_NOT_FOUND) hint = " (no encoder found)";
    else if (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)) hint = " (access denied)";
    else if (hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) hint = " (file is in use)";
    else if (hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) hint = " (path not found)";
    _snprintf(buf, sizeof(buf) - 1, "%s: HRESULT 0x%08lX%s", what, (unsigned long)hr, hint);
    buf[sizeof(buf) - 1] = 0;
    return buf;
}

inline LONGLONG AudioTime(uint64_t n)  // 100 ns units of the sample n at 48 kHz (10^7 / 48000 = 625 / 3)
{
    return (LONGLONG)((n * 625 + 1) / 3);
}

// RGB32 (0x00RRGGBB) -> NV12, BT.601, limited range (16..235); chroma = average of 2 x 2 pixels
void RgbToNv12(const uint32_t* rgb, int w, int h, bool bottomUp, uint8_t* dst)
{
    uint8_t* yPlane = dst;
    uint8_t* uvPlane = dst + (size_t)w * h;
    for (int y = 0; y < h; y += 2)
    {
        const uint32_t* r0 = rgb + (size_t)(bottomUp ? (h - 1 - y) : y) * w;
        const uint32_t* r1 = rgb + (size_t)(bottomUp ? (h - 2 - y) : (y + 1)) * w;
        uint8_t* y0 = yPlane + (size_t)y * w;
        uint8_t* y1 = y0 + w;
        uint8_t* uv = uvPlane + (size_t)(y / 2) * w;
        for (int x = 0; x < w; x += 2)
        {
            int rs = 0, gs = 0, bs = 0;
            const uint32_t px[4] = { r0[x], r0[x + 1], r1[x], r1[x + 1] };
            uint8_t* yo[4] = { y0 + x, y0 + x + 1, y1 + x, y1 + x + 1 };
            for (int k = 0; k < 4; k++)
            {
                int R = (px[k] >> 16) & 0xff, G = (px[k] >> 8) & 0xff, B = px[k] & 0xff;
                *yo[k] = (uint8_t)(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
                rs += R; gs += G; bs += B;
            }
            // averages * 4 -> divide inside: ((-38 R - 74 G + 112 B) / 4 + 128 * 256) >> 8
            int u = ((-38 * rs - 74 * gs + 112 * bs + 512) >> 10) + 128;
            int v = ((112 * rs - 94 * gs - 18 * bs + 512) >> 10) + 128;
            uv[x] = (uint8_t)(u < 0 ? 0 : u > 255 ? 255 : u);
            uv[x + 1] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
}

}  // namespace

struct CVideoRecorder::Impl
{
    VideoRecorderOptions opt;
    std::wstring path;

    // frame buffers: free list, queue of items to the encoder thread
    struct Item { int buf; uint32_t repeat; std::vector<int16_t> audio; bool end; };
    std::vector<std::vector<uint32_t>> bufs;
    std::vector<int> freeList;
    std::deque<Item> queue;
    std::mutex mu;
    std::condition_variable cvQueue, cvFree;

    // emulation-thread state
    int acquired = -1;            // buffer given by AcquireFrame
    int held = -1;                // last captured frame, not yet handed to the encoder
    uint64_t heldIndex = 0;       // its frame index
    uint64_t framesPushed = 0;    // video frames handed to the encoder (with repeats)
    std::atomic<uint64_t> waits{ 0 };
    std::atomic<uint64_t> waitTicks{ 0 };  // QPC ticks
    LARGE_INTEGER qpf;

    // encoder thread
    std::thread th;
    std::atomic<bool> failed{ false };
    mutable std::mutex errMu;
    std::string error;
    std::string encoderInfo;
    bool moovFirst = false;       // MF_MPEG4SINK_MOOV_BEFORE_MDAT
    bool initDone = false, initOk = false;
    std::condition_variable cvInit;

    void SetError(const std::string& e)
    {
        std::lock_guard<std::mutex> lk(errMu);
        if (error.empty()) error = e;
        failed = true;
    }

    void Push(Item&& it)
    {
        std::lock_guard<std::mutex> lk(mu);
        queue.push_back(std::move(it));
        cvQueue.notify_one();
    }

    void ThreadMain();
    bool CreateWriter(bool hardware, IMFSinkWriter** ppWriter, DWORD* vs, DWORD* as, std::string* err);
};

CVideoRecorder::CVideoRecorder() : m(nullptr), m_recording(false), m_audioTotal(0)
{
}

CVideoRecorder::~CVideoRecorder()
{
    if (m_recording) Stop(nullptr);
    delete m;
}

bool CVideoRecorder::Impl::CreateWriter(bool hardware, IMFSinkWriter** ppWriter, DWORD* vs, DWORD* as, std::string* err)
{
    IMFAttributes* attr = nullptr;
    IMFSinkWriter* w = nullptr;
    IMFMediaType* t = nullptr;
    IMFAttributes* enc = nullptr;
    HRESULT hr;
    const UINT32 W = (UINT32)opt.width, H = (UINT32)opt.height;
    UINT32 aacBytes = opt.audioKbps <= 112 ? 12000 : opt.audioKbps <= 144 ? 16000 : opt.audioKbps <= 176 ? 20000 : 24000;

#define CHECK(x, what) do { hr = (x); if (FAILED(hr)) { if (err) *err = HrText(what, hr); goto fail; } } while (0)
    CHECK(g_mf.CreateAttributes(&attr, 4), "MFCreateAttributes");
    attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware ? TRUE : FALSE);
    attr->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    if (moovFirst) attr->SetUINT32(MF_MPEG4SINK_MOOV_BEFORE_MDAT, TRUE);  // index at the start of the file (rewrites the file at the end)
    CHECK(g_mf.CreateSinkWriterFromURL(path.c_str(), nullptr, attr, &w), "MFCreateSinkWriterFromURL (cannot create the file?)");

    // video: H.264 High, opt.videoKbps, 50 fps, square pixels
    CHECK(g_mf.CreateMediaType(&t), "MFCreateMediaType");
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    t->SetUINT32(MF_MT_AVG_BITRATE, opt.videoKbps * 1000);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    MFSetAttributeSize(t, MF_MT_FRAME_SIZE, W, H);
    MFSetAttributeRatio(t, MF_MT_FRAME_RATE, CVideoRecorder::FPS, 1);
    MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
    t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    CHECK(w->AddStream(t, vs), "AddStream (H.264)");
    SafeRelease(t);

    CHECK(g_mf.CreateMediaType(&t), "MFCreateMediaType");
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_DEFAULT_STRIDE, W);
    t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    MFSetAttributeSize(t, MF_MT_FRAME_SIZE, W, H);
    MFSetAttributeRatio(t, MF_MT_FRAME_RATE, CVideoRecorder::FPS, 1);
    MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
    t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    // encoder parameters (ICodecAPI keys): key frame every second; no B frames -- the MP4 sink of Media Foundation writes no edit
    // list, so with B frames the first picture would start one frame (20 ms) after the audio
    CHECK(g_mf.CreateAttributes(&enc, 2), "MFCreateAttributes");
    enc->SetUINT32(CODECAPI_AVEncMPVGOPSize, CVideoRecorder::FPS);
    enc->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    CHECK(w->SetInputMediaType(*vs, t, enc), "SetInputMediaType (NV12 -> H.264 encoder)");
    SafeRelease(enc);
    SafeRelease(t);

    // audio: AAC LC, 48 kHz stereo
    CHECK(g_mf.CreateMediaType(&t), "MFCreateMediaType");
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, CVideoRecorder::AUDIO_RATE);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, aacBytes);
    CHECK(w->AddStream(t, as), "AddStream (AAC)");
    SafeRelease(t);

    CHECK(g_mf.CreateMediaType(&t), "MFCreateMediaType");
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, CVideoRecorder::AUDIO_RATE);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, CVideoRecorder::AUDIO_RATE * 4);
    t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    CHECK(w->SetInputMediaType(*as, t, nullptr), "SetInputMediaType (PCM -> AAC encoder)");
    SafeRelease(t);

    CHECK(w->BeginWriting(), "BeginWriting");

    // which H.264 encoder is used
    {
        bool hw = false;
        IMFSinkWriterEx* wx = nullptr;
        if (SUCCEEDED(w->QueryInterface(__uuidof(IMFSinkWriterEx), (void**)&wx)) && wx != nullptr)
        {
            for (DWORD i = 0; ; i++)
            {
                GUID cat; IMFTransform* tr = nullptr;
                if (FAILED(wx->GetTransformForStream(*vs, i, &cat, &tr)) || tr == nullptr) break;
                if (cat == MFT_CATEGORY_VIDEO_ENCODER)
                {
                    IMFAttributes* ta = nullptr;
                    UINT32 len = 0;
                    if (SUCCEEDED(tr->GetAttributes(&ta)) && ta != nullptr)
                    {
                        if (SUCCEEDED(ta->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &len))) hw = true;
                        ta->Release();
                    }
                }
                tr->Release();
            }
            wx->Release();
        }
        char buf[96];
        _snprintf(buf, sizeof(buf) - 1, "H.264 %s %u kbit/s, AAC %u kbit/s", hw ? "hardware" : "software", opt.videoKbps, aacBytes / 125);
        buf[sizeof(buf) - 1] = 0;
        encoderInfo = buf;
    }

    SafeRelease(attr);
    *ppWriter = w;
    return true;
fail:
#undef CHECK
    SafeRelease(t);
    SafeRelease(enc);
    SafeRelease(w);
    SafeRelease(attr);
    return false;
}

void CVideoRecorder::Impl::ThreadMain()
{
    HRESULT hrCo = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hrMf = g_mf.Startup(MF_VERSION, MFSTARTUP_FULL);
    IMFSinkWriter* w = nullptr;
    DWORD vs = 0, as = 0;
    std::string err;
    bool ok = SUCCEEDED(hrMf);
    if (!ok) err = HrText("MFStartup", hrMf);
    if (ok)
    {
        ok = CreateWriter(opt.allowHardware, &w, &vs, &as, &err);
        if (!ok && opt.allowHardware)  // hardware encoder refused: the software one
        {
            ::DeleteFileW(path.c_str());
            std::string err2;
            ok = CreateWriter(false, &w, &vs, &as, &err2);
            if (ok) err.clear(); else err += "; software: " + err2;
        }
    }
    {
        std::lock_guard<std::mutex> lk(mu);
        initDone = true;
        initOk = ok;
        if (!ok) { std::lock_guard<std::mutex> lk2(errMu); error = err; }
        cvInit.notify_all();
    }
    if (!ok)
    {
        if (SUCCEEDED(hrMf)) g_mf.Shutdown();
        if (SUCCEEDED(hrCo)) ::CoUninitialize();
        return;
    }

    const DWORD nv12Size = (DWORD)opt.width * opt.height * 3 / 2;
    uint64_t vIndex = 0, aIndex = 0;
    bool wrote = false;
    for (;;)
    {
        Item it;
        {
            std::unique_lock<std::mutex> lk(mu);
            cvQueue.wait(lk, [this] { return !queue.empty(); });
            it = std::move(queue.front());
            queue.pop_front();
        }
        IMFMediaBuffer* buf = nullptr;
        if (it.buf >= 0)
        {
            if (!failed)
            {
                HRESULT hr = g_mf.CreateMemoryBuffer(nv12Size, &buf);
                BYTE* p = nullptr;
                if (SUCCEEDED(hr)) hr = buf->Lock(&p, nullptr, nullptr);
                if (SUCCEEDED(hr))
                {
                    RgbToNv12(bufs[it.buf].data(), opt.width, opt.height, opt.bottomUp, p);
                    buf->Unlock();
                    buf->SetCurrentLength(nv12Size);
                }
                else { SetError(HrText("video buffer", hr)); SafeRelease(buf); }
            }
            {
                std::lock_guard<std::mutex> lk(mu);
                freeList.push_back(it.buf);
                cvFree.notify_one();
            }
            for (uint32_t r = 0; r < it.repeat; r++, vIndex++)
            {
                if (failed || buf == nullptr) continue;
                IMFSample* s = nullptr;
                HRESULT hr = g_mf.CreateSample(&s);
                if (SUCCEEDED(hr)) hr = s->AddBuffer(buf);
                if (SUCCEEDED(hr)) hr = s->SetSampleTime((LONGLONG)vIndex * (10000000 / CVideoRecorder::FPS));
                if (SUCCEEDED(hr)) hr = s->SetSampleDuration(10000000 / CVideoRecorder::FPS);
                if (SUCCEEDED(hr)) hr = w->WriteSample(vs, s);
                if (FAILED(hr)) SetError(HrText("WriteSample (video)", hr)); else wrote = true;
                SafeRelease(s);
            }
            SafeRelease(buf);
        }
        if (!it.audio.empty() && !failed)
        {
            const uint64_t n = it.audio.size() / 2;
            const DWORD bytes = (DWORD)(n * 4);
            IMFMediaBuffer* ab = nullptr;
            IMFSample* s = nullptr;
            BYTE* p = nullptr;
            HRESULT hr = g_mf.CreateMemoryBuffer(bytes, &ab);
            if (SUCCEEDED(hr)) hr = ab->Lock(&p, nullptr, nullptr);
            if (SUCCEEDED(hr)) { memcpy(p, it.audio.data(), bytes); ab->Unlock(); hr = ab->SetCurrentLength(bytes); }
            if (SUCCEEDED(hr)) hr = g_mf.CreateSample(&s);
            if (SUCCEEDED(hr)) hr = s->AddBuffer(ab);
            if (SUCCEEDED(hr)) hr = s->SetSampleTime(AudioTime(aIndex));
            if (SUCCEEDED(hr)) hr = s->SetSampleDuration(AudioTime(aIndex + n) - AudioTime(aIndex));
            if (SUCCEEDED(hr)) hr = w->WriteSample(as, s);
            if (FAILED(hr)) SetError(HrText("WriteSample (audio)", hr));
            aIndex += n;
            SafeRelease(s);
            SafeRelease(ab);
        }
        if (it.end) break;
    }
    if (!wrote && !failed)  // stopped before a whole frame of emulated time: no file
    {
        SafeRelease(w);
        ::DeleteFileW(path.c_str());
        SetError("nothing recorded: no emulated time passed (file removed)");
    }
    else
    {
        HRESULT hr = w->Finalize();
        if (FAILED(hr) && !failed) SetError(HrText("Finalize", hr));
        SafeRelease(w);
    }
    g_mf.Shutdown();
    if (SUCCEEDED(hrCo)) ::CoUninitialize();
}

bool CVideoRecorder::Start(const wchar_t* path, const VideoRecorderOptions& opt, std::string* error)
{
    if (m_recording) { if (error) *error = "already recording"; return false; }
    {
        std::lock_guard<std::mutex> lk(g_mfLoadLock);
        if (!LoadMfApi(g_mf, error)) return false;
    }
    if (opt.width < 16 || opt.height < 16 || (opt.width & 1) || (opt.height & 1))
    {
        if (error) *error = "bad frame size";
        return false;
    }
    delete m;
    m = new Impl();
    m->opt = opt;
    if (m->opt.videoKbps < 100) m->opt.videoKbps = 100;
    if (m->opt.videoKbps > 100000) m->opt.videoKbps = 100000;
    m->path = path;
    m_path = path;
    ::QueryPerformanceFrequency(&m->qpf);

    const size_t frameBytes = (size_t)opt.width * opt.height * 4;
    size_t n = opt.queueBytes / frameBytes;
    if (n < 4) n = 4;
    if (n > 100) n = 100;
    m->bufs.resize(n);
    for (size_t i = 0; i < n; i++)
    {
        m->bufs[i].assign((size_t)opt.width * opt.height, 0);
        m->freeList.push_back((int)i);
    }

    m->th = std::thread([this] { m->ThreadMain(); });
    bool ok;
    {
        std::unique_lock<std::mutex> lk(m->mu);
        m->cvInit.wait(lk, [this] { return m->initDone; });
        ok = m->initOk;
    }
    if (!ok)
    {
        m->th.join();
        if (error) { std::lock_guard<std::mutex> lk(m->errMu); *error = m->error; }
        delete m; m = nullptr;
        return false;
    }
    m_audio.clear();
    m_audio.reserve(SAMPLES_PER_FRAME * 2 * 2);
    m_audioTotal = 0;
    m_recording = true;
    return true;
}

bool CVideoRecorder::WantFrame() const
{
    if (!m_recording) return false;
    if (m->held < 0) return true;
    uint64_t now = (m_audioTotal + SAMPLES_PER_FRAME / 2) / SAMPLES_PER_FRAME;
    return now > m->heldIndex;
}

uint32_t* CVideoRecorder::AcquireFrame()
{
    if (!m_recording) return nullptr;
    if (m->acquired >= 0) return m->bufs[m->acquired].data();
    std::unique_lock<std::mutex> lk(m->mu);
    if (m->freeList.empty())
    {
        LARGE_INTEGER t0, t1;
        ::QueryPerformanceCounter(&t0);
        m->waits++;
        m->cvFree.wait(lk, [this] { return !m->freeList.empty(); });
        ::QueryPerformanceCounter(&t1);
        m->waitTicks += (uint64_t)(t1.QuadPart - t0.QuadPart);
    }
    m->acquired = m->freeList.back();
    m->freeList.pop_back();
    return m->bufs[m->acquired].data();
}

void CVideoRecorder::SubmitFrame()
{
    if (!m_recording || m->acquired < 0) return;
    uint64_t now = (m_audioTotal + SAMPLES_PER_FRAME / 2) / SAMPLES_PER_FRAME;
    if (m->held >= 0)
    {
        if (now > m->heldIndex)
        {
            Impl::Item it;
            it.buf = m->held;
            it.repeat = (uint32_t)(now - m->heldIndex);
            it.audio.swap(m_audio);
            it.end = false;
            m->framesPushed += it.repeat;
            m->Push(std::move(it));
            m_audio.reserve(SAMPLES_PER_FRAME * 2 * 2);
        }
        else  // the same frame time: the newer picture replaces the held one
        {
            std::lock_guard<std::mutex> lk(m->mu);
            m->freeList.push_back(m->held);
        }
    }
    m->held = m->acquired;
    m->heldIndex = now;
    m->acquired = -1;
}

bool CVideoRecorder::Stop(std::string* error)
{
    if (!m_recording) return true;
    m_recording = false;
    uint64_t end = (m_audioTotal + SAMPLES_PER_FRAME / 2) / SAMPLES_PER_FRAME;
    Impl::Item it;
    it.buf = -1;
    it.repeat = 0;
    if (m->held >= 0 && end > m->heldIndex)
    {
        it.buf = m->held;
        it.repeat = (uint32_t)(end - m->heldIndex);
        m->framesPushed += it.repeat;
    }
    else if (m->held >= 0)
    {
        std::lock_guard<std::mutex> lk(m->mu);
        m->freeList.push_back(m->held);
    }
    if (m->acquired >= 0)
    {
        std::lock_guard<std::mutex> lk(m->mu);
        m->freeList.push_back(m->acquired);
        m->acquired = -1;
    }
    m->held = -1;
    it.audio.swap(m_audio);
    it.end = true;
    m->Push(std::move(it));
    m->th.join();
    bool ok = !m->failed;
    if (!ok && error) { std::lock_guard<std::mutex> lk(m->errMu); *error = m->error; }
    // m is kept for the status (frames, waits) until the next Start
    m->bufs.clear();
    m->bufs.shrink_to_fit();
    m_audio.clear();
    m_audio.shrink_to_fit();
    return ok;
}

double CVideoRecorder::GetSeconds() const
{
    return (double)((m_audioTotal + SAMPLES_PER_FRAME / 2) / SAMPLES_PER_FRAME) / FPS;
}

uint64_t CVideoRecorder::GetFrames() const { return m ? m->framesPushed : 0; }
uint64_t CVideoRecorder::GetWaitCount() const { return m ? (uint64_t)m->waits : 0; }
double CVideoRecorder::GetWaitSeconds() const
{
    return (m && m->qpf.QuadPart) ? (double)(uint64_t)m->waitTicks / (double)m->qpf.QuadPart : 0.0;
}
bool CVideoRecorder::Failed() const { return m && m->failed; }
std::string CVideoRecorder::GetEncoderInfo() const
{
    if (!m) return std::string();
    std::lock_guard<std::mutex> lk(m->errMu);
    return m->encoderInfo;
}
