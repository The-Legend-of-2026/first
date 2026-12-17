// palette.h —— 颜色字典。每个颜色类目由若干"示例色"组成，而不是单一参考色。
//
// 为什么不用单一参考色：
//   "红"在衣物上横跨正红、酒红、朱红，Lab 分布很宽。如果只放一个 #C8102E，
//   一件酒红毛衣到它的 ΔE00 可能有 12，反而被判成"棕"或"紫"。
//   每个类目给 2~3 个示例色、取最小色差，等于用几个锚点包住整个类目。
#pragma once
#include "color.h"
#include <string>
#include <vector>

struct PaletteEntry {
    std::string name;   // 类目名（去重后每个类目一条记录）
    Lab         lab;    // 示例色的 Lab
    int         r = 0, g = 0, b = 0;
    std::string note;   // 该示例色的说明，如"酒红"
};

struct Palette {
    std::vector<PaletteEntry> entries;   // 扁平的示例色列表

    // 路径用 wstring：Windows 上含中文的路径必须走宽字符 API
    bool load(const std::wstring& path, std::string& err);

    // 取所有类目名（保持首次出现顺序）
    std::vector<std::string> categories() const;
};

// 在某条路径列表里依次查找 palette.csv
std::wstring findPalette(const std::vector<std::wstring>& candidates);
