// palette.cpp
#include "palette.h"
#include "wic_io.h"
#include <sstream>
#include <set>
#include <filesystem>

namespace fs = std::filesystem;

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

bool Palette::load(const std::wstring& path, std::string& err) {
    entries.clear();

    // 用 Win32 宽字符 API 读进内存再解析：
    // MinGW 下 std::ifstream 的窄路径按 ANSI 代码页处理，中文路径会打不开。
    std::string raw;
    std::string ferr;
    if (!wic::readAllBytes(path, raw, ferr)) {
        err = "无法打开颜色字典: " + wic::narrow(path) + " (" + ferr + ")";
        return false;
    }

    // 去 UTF-8 BOM
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF &&
        (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) {
        raw = raw.substr(3);
    }

    std::istringstream in(raw);
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        // 格式：类目名,十六进制[,说明]
        std::vector<std::string> cols;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, ',')) cols.push_back(trim(cell));
        if (cols.size() < 2) continue;

        int r, g, b;
        if (!color::parseHex(cols[1].c_str(), r, g, b)) {
            err = "颜色字典第 " + std::to_string(lineNo) + " 行十六进制值非法: " + cols[1];
            return false;
        }
        PaletteEntry e;
        e.name = cols[0];
        e.r = r; e.g = g; e.b = b;
        e.lab = color::srgb8ToLab(r, g, b);
        e.note = (cols.size() >= 3) ? cols[2] : "";
        entries.push_back(e);
    }

    if (entries.empty()) { err = "颜色字典为空: " + wic::narrow(path); return false; }
    return true;
}

std::vector<std::string> Palette::categories() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& e : entries) {
        if (seen.insert(e.name).second) out.push_back(e.name);
    }
    return out;
}

std::wstring findPalette(const std::vector<std::wstring>& candidates) {
    for (const auto& p : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(fs::path(p), ec)) return p;
    }
    return L"";
}
