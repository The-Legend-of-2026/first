// camera.cpp
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include "camera.h"
#include "wic_io.h"
#include <cstdio>

namespace camera {

static std::string hrText(HRESULT hr) {
    char b[32];
    snprintf(b, sizeof(b), "0x%08lX", (unsigned long)hr);
    return b;
}

// 枚举设备（调用方已 MFStartup）
static HRESULT enumDevices(IMFActivate*** devs, UINT32* count) {
    IMFAttributes* attr = nullptr;
    HRESULT hr = MFCreateAttributes(&attr, 1);
    if (FAILED(hr)) return hr;
    attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    hr = MFEnumDeviceSources(attr, devs, count);
    attr->Release();
    return hr;
}

bool listDevices(std::vector<DeviceInfo>& out, std::string& err) {
    out.clear();
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ownCom = SUCCEEDED(hr);
    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) { err = "Media Foundation 启动失败 " + hrText(hr); if (ownCom) CoUninitialize(); return false; }

    IMFActivate** devs = nullptr; UINT32 n = 0;
    hr = enumDevices(&devs, &n);
    if (FAILED(hr)) {
        err = "设备枚举失败 " + hrText(hr);
    } else {
        for (UINT32 i = 0; i < n; ++i) {
            WCHAR name[512] = {0}; UINT32 len = 0;
            devs[i]->GetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, name, 512, &len);
            out.push_back({wic::narrow(name), (int)i});
            devs[i]->Release();
        }
        if (devs) CoTaskMemFree(devs);
    }
    MFShutdown();
    if (ownCom) CoUninitialize();
    return FAILED(hr) ? false : true;
}

// ---- 格式转换 ----------------------------------------------------------
// MF 的 RGB32 内存布局是 B,G,R,X（小端 0x00RRGGBB）。
// 注意：Media Foundation 的 RGB 格式沿用 DIB 惯例，缓冲区是自下而上存储的，
// 所以这里要按 (h-1-y) 取值把行序翻正，否则画面上下颠倒。
static void convertRGB32(const BYTE* src, int stride, Image& img, bool bottomUp) {
    const int W = img.w, H = img.h;
    for (int y = 0; y < H; ++y) {
        int sy = bottomUp ? (H - 1 - y) : y;
        const BYTE* row = src + (size_t)sy * stride;
        uint8_t* dst = &img.px[(size_t)y * W * 3];
        for (int x = 0; x < W; ++x) {
            dst[x * 3 + 0] = row[x * 4 + 2];   // B,G,R,X -> R
            dst[x * 3 + 1] = row[x * 4 + 1];
            dst[x * 3 + 2] = row[x * 4 + 0];
        }
    }
}

// YUY2：Y0 U Y1 V，每 4 字节 2 像素
static void convertYUY2(const BYTE* src, int stride, Image& img) {
    const int W = img.w, H = img.h;
    for (int y = 0; y < H; ++y) {
        const BYTE* row = src + (size_t)y * stride;
        uint8_t* dst = &img.px[(size_t)y * W * 3];
        for (int x = 0; x < W; x += 2) {
            int Y0 = row[x * 2 + 0], U = row[x * 2 + 1], Y1 = row[x * 2 + 2], V = row[x * 2 + 3];
            int C0 = Y0 - 16, C1 = Y1 - 16, D = U - 128, E = V - 128;
            auto put = [&](int px, int c) {
                int r = (298 * c + 409 * E + 128) >> 8;
                int g = (298 * c - 100 * D - 208 * E + 128) >> 8;
                int b = (298 * c + 516 * D + 128) >> 8;
                dst[px * 3 + 0] = (uint8_t)std::clamp(r, 0, 255);
                dst[px * 3 + 1] = (uint8_t)std::clamp(g, 0, 255);
                dst[px * 3 + 2] = (uint8_t)std::clamp(b, 0, 255);
            };
            if (x < W)     put(x, C0);
            if (x + 1 < W) put(x + 1, C1);
        }
    }
}

// NV12：Y 平面 + 交错 UV 平面（每 2x2 共享一组 UV）
static void convertNV12(const BYTE* src, int stride, Image& img) {
    const int W = img.w, H = img.h;
    const BYTE* uv = src + (size_t)stride * H;
    for (int y = 0; y < H; ++y) {
        const BYTE* ry = src + (size_t)y * stride;
        const BYTE* ruv = uv + (size_t)(y / 2) * stride;
        uint8_t* dst = &img.px[(size_t)y * W * 3];
        for (int x = 0; x < W; ++x) {
            int Yv = ry[x];
            int U = ruv[(x / 2) * 2 + 0];
            int V = ruv[(x / 2) * 2 + 1];
            int C = Yv - 16, D = U - 128, E = V - 128;
            int r = (298 * C + 409 * E + 128) >> 8;
            int g = (298 * C - 100 * D - 208 * E + 128) >> 8;
            int b = (298 * C + 516 * D + 128) >> 8;
            dst[x * 3 + 0] = (uint8_t)std::clamp(r, 0, 255);
            dst[x * 3 + 1] = (uint8_t)std::clamp(g, 0, 255);
            dst[x * 3 + 2] = (uint8_t)std::clamp(b, 0, 255);
        }
    }
}

bool captureOnce(int deviceIndex, int warmupFrames, Image& out, std::string& err) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ownCom = SUCCEEDED(hr);
    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) { err = "Media Foundation 启动失败 " + hrText(hr); if (ownCom) CoUninitialize(); return false; }

    bool ok = false;
    IMFMediaSource* src = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFActivate** devs = nullptr;
    UINT32 n = 0;

    do {
        if (FAILED(enumDevices(&devs, &n)) || n == 0) { err = "未找到摄像头设备"; break; }
        if (deviceIndex < 0 || (UINT32)deviceIndex >= n) {
            err = "摄像头索引越界（可用 --list-cameras 查看）"; break;
        }
        if (FAILED(devs[deviceIndex]->ActivateObject(IID_PPV_ARGS(&src)))) {
            err = "无法打开摄像头（可能被其他程序占用，或未授权）"; break;
        }

        // 关键：打开视频处理，让 SourceReader 帮我们把 YUY2/NV12 转成 RGB32
        IMFAttributes* ra = nullptr;
        MFCreateAttributes(&ra, 1);
        ra->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        hr = MFCreateSourceReaderFromMediaSource(src, ra, &reader);
        ra->Release();
        if (FAILED(hr)) { err = "无法创建取流器 " + hrText(hr); break; }

        IMFMediaType* mt = nullptr;
        MFCreateMediaType(&mt);
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
        mt->Release();

        if (FAILED(hr)) {
            // 少数设备不支持输出 RGB32，退回原生格式手工转换
            IMFMediaType* nat = nullptr;
            reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &nat);
            GUID g = {};
            if (nat) { nat->GetGUID(MF_MT_SUBTYPE, &g); nat->Release(); }
            bool yuy2 = (g == MFVideoFormat_YUY2), nv12 = (g == MFVideoFormat_NV12);
            if (!yuy2 && !nv12) {
                err = "摄像头不支持的像素格式（仅支持 RGB32/YUY2/NV12），请改用 --image 传入照片";
                break;
            }
            IMFMediaType* nm = nullptr;
            MFCreateMediaType(&nm);
            nm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            nm->SetGUID(MF_MT_SUBTYPE, yuy2 ? MFVideoFormat_YUY2 : MFVideoFormat_NV12);
            hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, nm);
            nm->Release();
            if (FAILED(hr)) { err = "设置采集格式失败 " + hrText(hr); break; }
        }

        IMFMediaType* cur = nullptr;
        reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur);
        UINT32 W = 0, H = 0;
        GUID sub = {};
        INT32 defStride = 0;          // 正=自上而下，负=自下而上（见 MF_MT_DEFAULT_STRIDE 文档）
        bool hasDefStride = false;
        if (cur) {
            MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &W, &H);
            cur->GetGUID(MF_MT_SUBTYPE, &sub);
            UINT32 s32 = 0;
            if (SUCCEEDED(cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &s32))) {
                defStride = (INT32)s32;
                hasDefStride = true;
            }
            cur->Release();
            cur = nullptr;
        }
        if (W == 0 || H == 0) { err = "获取画面尺寸失败"; break; }

        // 预热：丢弃前若干帧，等 AE/AWB 收敛
        IMFSample* sample = nullptr;
        DWORD flags = 0; LONGLONG ts = 0;
        int discard = std::max(1, warmupFrames);
        for (int i = 0; i < discard; ++i) {
            if (sample) { sample->Release(); sample = nullptr; }
            hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sample);
            if (FAILED(hr)) break;
        }
        if (FAILED(hr) || !sample) { err = "读取画面失败（摄像头可能刚被唤醒，请重试）"; if (sample) sample->Release(); break; }

        // ---- 取像素指针与真实 pitch
        // 用 IMF2DBuffer::Lock2D 拿到的 pitch 才是可信的：缓冲可能带行末填充，
        // 用 "总字节数/高度" 推算会算错。pitch 为负表示自下而上存储。
        IMFMediaBuffer* buf = nullptr;
        sample->GetBufferByIndex(0, &buf);
        if (!buf) { err = "画面没有像素缓冲"; sample->Release(); break; }

        BYTE* p = nullptr;
        LONG  pitch = 0;
        bool  bottomUp = false;
        IMF2DBuffer* buf2d = nullptr;
        bool locked2d = false;

        if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&buf2d))) && buf2d) {
            if (SUCCEEDED(buf2d->Lock2D(&p, &pitch))) {
                locked2d = true;
                bottomUp = (pitch < 0);
            } else {
                buf2d->Release();
                buf2d = nullptr;
            }
        }
        if (!locked2d) {
            DWORD len = 0;
            if (FAILED(buf->Lock(&p, nullptr, &len)) || len == 0) {
                err = "读取像素缓冲失败";
                buf->Release();
                sample->Release();
                break;
            }
            pitch = (LONG)(len / H);
            // 没有 2D 接口时，用媒体类型上的 MF_MT_DEFAULT_STRIDE 判断行序：
            // 微软文档明确「正值为自上而下，负值为自下而上」。
            // [审查点 R7] 行序方向。文档原文：stride 为正 = 自上而下，为负 = 自下而上。
            // 搞反的表现是画面上下颠倒，但颜色统计看不出异常，容易漏检。
            if (hasDefStride) bottomUp = (defStride < 0);
        }

        out.resize((int)W, (int)H);
        int stride = (int)(pitch < 0 ? -pitch : pitch);
        if (sub == MFVideoFormat_RGB32) {
            convertRGB32(p, stride, out, bottomUp);
        } else if (sub == MFVideoFormat_YUY2) {
            convertYUY2(p, stride, out);
        } else {
            convertNV12(p, stride, out);
        }

        if (locked2d) { buf2d->Unlock2D(); buf2d->Release(); }
        else          { buf->Unlock(); }
        buf->Release();
        sample->Release();
        ok = true;
    } while (false);

    if (devs) {
        for (UINT32 i = 0; i < n; ++i) if (devs[i]) devs[i]->Release();
        CoTaskMemFree(devs);
    }
    if (reader) reader->Release();
    if (src)    src->Release();
    MFShutdown();
    if (ownCom) CoUninitialize();
    return ok;
}

} // namespace camera
