// wic_io.h —— 用 Windows Imaging Component 读写图片，支持 jpg / png / bmp / tiff。
// 选 WIC 而不是自带解码器：系统组件、零依赖、能直接吃手机拍的 JPEG。
#pragma once
#include "image.h"
#include <string>

namespace wic {

// 读取任意受支持格式，统一转成 RGB8。失败返回 false，err 带原因。
bool load(const std::wstring& path, Image& out, std::string& err);
bool load(const std::string& path, Image& out, std::string& err);

// 按扩展名编码保存（.png / .jpg / .bmp）
bool save(const std::wstring& path, const Image& img, std::string& err);
bool save(const std::string& path, const Image& img, std::string& err);

// UTF-8 → UTF-16，Windows 文件 API 需要宽字符
std::wstring widen(const std::string& s);
std::string  narrow(const std::wstring& s);

// 用 Win32 宽字符 API 把整个文件读进内存。
// 不能用 std::ifstream(std::string)：MinGW 下窄路径走 ANSI 代码页，
// 路径里有中文就会打不开（或者更糟，抛 filesystem_error）。
bool readAllBytes(const std::wstring& path, std::string& out, std::string& err);

} // namespace wic
