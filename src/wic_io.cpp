// wic_io.cpp
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <combaseapi.h>
#include "wic_io.h"
#include <cstdio>

namespace wic {

std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
std::string narrow(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u[0], n, nullptr, nullptr);
    return u;
}

// RAII：保证 COM 在函数内初始化
struct ComScope {
    bool own = false;
    ComScope()  { HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); own = SUCCEEDED(hr); }
    ~ComScope() { if (own) CoUninitialize(); }
};

template <typename T> struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { if (p) p->Release(); }
    T** operator&() { return &p; }        // 仅用于 IID_PPV_ARGS 场景，故不重复赋值
    T* operator->() { return p; }
    operator T*() { return p; }
    void reset() { if (p) { p->Release(); p = nullptr; } }
};

bool readAllBytes(const std::wstring& path, std::string& out, std::string& err) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = "无法打开文件"; return false; }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > (64LL << 20)) {
        CloseHandle(h); err = "文件大小异常"; return false;
    }
    out.resize((size_t)sz.QuadPart);
    size_t got = 0;
    while (got < out.size()) {
        DWORD want = (DWORD)std::min<size_t>(out.size() - got, 1u << 20);
        DWORD n = 0;
        if (!ReadFile(h, &out[got], want, &n, nullptr) || n == 0) {
            CloseHandle(h); err = "读取文件失败"; return false;
        }
        got += n;
    }
    CloseHandle(h);
    return true;
}

static bool createFactory(ComPtr<IWICImagingFactory>& f) {
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&f.p));
    return SUCCEEDED(hr) && f.p != nullptr;
}

bool load(const std::string& path, Image& out, std::string& err) {
    return load(widen(path), out, err);
}

bool load(const std::wstring& path, Image& out, std::string& err) {
    ComScope com;
    ComPtr<IWICImagingFactory> fac;
    if (!createFactory(fac)) { err = "无法创建 WIC 工厂"; return false; }

    ComPtr<IWICBitmapDecoder> dec;
    HRESULT hr = fac->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand, &dec.p);
    if (FAILED(hr)) { err = "无法打开图片（路径或格式问题）"; return false; }

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = dec->GetFrame(0, &frame.p);
    if (FAILED(hr)) { err = "无法读取图片帧"; return false; }

    // 统一转换到 24bpp RGB（去掉 alpha，避免透明 PNG 干扰亮度判断）
    ComPtr<IWICFormatConverter> conv;
    hr = fac->CreateFormatConverter(&conv.p);
    if (FAILED(hr)) { err = "无法创建格式转换器"; return false; }
    hr = conv->Initialize(frame, GUID_WICPixelFormat24bppRGB, WICBitmapDitherTypeNone,
                          nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) { err = "不支持该像素格式"; return false; }

    UINT W = 0, H = 0;
    conv->GetSize(&W, &H);
    if (W == 0 || H == 0 || W > 20000 || H > 20000) { err = "图片尺寸异常"; return false; }

    UINT stride = W * 3;
    UINT bufSize = stride * H;
    std::vector<uint8_t> buf(bufSize);
    hr = conv->CopyPixels(nullptr, stride, bufSize, buf.data());
    if (FAILED(hr)) { err = "像素读取失败"; return false; }

    out.w = (int)W; out.h = (int)H;
    out.px.resize((size_t)W * H * 3);
    // WIC 的 24bppRGB 已经是 RGB 顺序，直接拷贝
    memcpy(out.px.data(), buf.data(), (size_t)stride * H);
    return true;
}

static GUID containerFor(const std::wstring& path, std::wstring& ext) {
    auto dot = path.find_last_of(L'.');
    ext = (dot == std::wstring::npos) ? L"png" : path.substr(dot + 1);
    for (auto& c : ext) c = (wchar_t)towlower(c);
    if (ext == L"jpg" || ext == L"jpeg") return GUID_ContainerFormatJpeg;
    if (ext == L"bmp")                   return GUID_ContainerFormatBmp;
    return GUID_ContainerFormatPng;
}

bool save(const std::string& path, const Image& img, std::string& err) {
    return save(widen(path), img, err);
}

bool save(const std::wstring& path, const Image& img, std::string& err) {
    if (img.empty()) { err = "空图像"; return false; }
    ComScope com;
    ComPtr<IWICImagingFactory> fac;
    if (!createFactory(fac)) { err = "无法创建 WIC 工厂"; return false; }

    ComPtr<IWICStream> stream;
    if (FAILED(fac->CreateStream(&stream.p))) { err = "无法创建输出流"; return false; }
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
        err = "无法写入目标文件"; return false;
    }

    std::wstring ext;
    GUID fmt = containerFor(path, ext);
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(fac->CreateEncoder(fmt, nullptr, &enc.p))) { err = "无法创建编码器"; return false; }
    if (FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache))) { err = "编码器初始化失败"; return false; }

    ComPtr<IWICBitmapFrameEncode> frame;
    IPropertyBag2* props = nullptr;
    if (FAILED(enc->CreateNewFrame(&frame.p, &props))) { err = "无法创建帧"; return false; }
    if (FAILED(frame->Initialize(props))) { err = "帧初始化失败"; return false; }
    if (props) props->Release();

    frame->SetSize((UINT)img.w, (UINT)img.h);
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppRGB;
    frame->SetPixelFormat(&pf);

    // 注意：WIC 的 24bppRGB 在**写入**方向把缓冲区按 BGR 解释（读取方向却是 RGB，
    // 两个方向不一致）。这里用已知纯色实测确认过：直接写 RGB 字节，存出来的图 R/B 互换。
    // 所以显式换成 BGR 再写。这一条如果搞错，抓拍存盘和调试图的颜色全是错的。
    // [审查点 R8] WIC 的 24bppRGB 读写方向不一致：读是 RGB，写按 BGR 解释。
    // 必须用已知纯色图存一次、再读回来比对通道，不能只看"图能打开"。
    UINT stride = (UINT)img.w * 3;
    std::vector<uint8_t> buf(img.px.size());
    for (size_t i = 0; i + 2 < img.px.size(); i += 3) {
        buf[i + 0] = img.px[i + 2];
        buf[i + 1] = img.px[i + 1];
        buf[i + 2] = img.px[i + 0];
    }
    if (FAILED(frame->WritePixels((UINT)img.h, stride, (UINT)buf.size(), buf.data()))) {
        err = "像素写入失败"; return false;
    }
    if (FAILED(frame->Commit()))  { err = "帧提交失败"; return false; }
    if (FAILED(enc->Commit()))    { err = "编码提交失败"; return false; }
    return true;
}

} // namespace wic
