// analyze.h —— 识别主流程：ROI → 白平衡归一化 → 稳健统计 → CIEDE2000 判决 → 置信度
#pragma once
#include "image.h"
#include "color.h"
#include "palette.h"
#include <string>
#include <vector>

// ---------------------------------------------------------------- 场景预设
struct ScenePreset {
    std::string key;          // outdoor / indoor / night
    std::string label;        // 中文名，用于报告
    std::string defaultWb;    // 该场景默认白平衡方式
    double      minConf;      // 该场景的判决门槛（路灯下显色性差，门槛调高）
    std::vector<std::string> unreliable;   // 该场景物理上难以判准的颜色
};

ScenePreset scenePreset(const std::string& key);
std::string sceneKeys();

// ---------------------------------------------------------------- 参数
struct AnalyzeOptions {
    Rect        roi;                 // 已解析的分析区域
    bool        autoMask = false;    // 自动剔除背景
    std::string wb = "maxrgb";      // none | gray | maxrgb | card
    Rect        card;                // wb=card 时的灰卡区域
    std::string scene = "indoor";

    double achromaticC = 12.0;       // 旧口径：全局固定门槛（现改为随明度缩放，保留字段兼容）
    double kLchroma    = 2.0;        // 有彩色分支的明度权重（标准值 1.0）
    double whiteLrel   = 88.0;       // 相对明度 ≥ 此值判为白
    double blackLrel   = 18.0;       // 相对明度 ≤ 此值判为黑
    double maxDE       = 15.0;       // 允许的最大色差，超过即拒答
    double minConf     = 0.35;       // 置信度门槛

    bool useRelativeL  = true;       // 相对明度归一化（关掉可用于消融对比）
    bool debug         = false;
};

// ---------------------------------------------------------------- 结果
struct Candidate {
    std::string name;
    double dE = 0;
};

struct AResult {
    bool        decided = false;
    std::string name    = "无法判定";
    std::string reason;              // 拒答或降级的理由

    double      confidence = 0.0;
    double      dE1 = 0, dE2 = 0;
    std::string runnerUp;
    std::vector<Candidate> top;      // 前 3 名，写报告用

    // 测量值
    Lab    lab{};                    // 白平衡后中值（绝对 Lab）
    double Lref = 0;                 // 场景白参考（帧内 98 分位 L*）
    double Lrel = 0;                 // 相对明度 0..100
    double LrelWithout = 0;          // 不做相对归一化时的明度，用于消融对比
    double chroma = 0, hue = 0;      // C*, h°

    // 采样统计
    int    totalPx = 0, keptPx = 0;
    double keptRatio = 0, specRatio = 0, darkRatio = 0;
    double spread = 0;               // 保留像素到中值的 dE76 中位数（均匀度）

    // 取样区里是否有多种明显不同的颜色（人像自拍最常见的翻车原因：
    // 中央框同时框住了脸、背景和衣服，混合后的"主色"谁也不像）
    int  distinctClusters = 0;
    bool mixed = false;

    // 白平衡
    RGBd illuminant{};
    RGBd gains{1, 1, 1};
    std::string wbDesc;

    Rect roiUsed;
    std::vector<uint8_t> rejectMask; // 每像素 0/1，1=被剔除
};

AResult analyze(const Image& img, const AnalyzeOptions& opt, const Palette& pal);

// 生成调试图：ROI 框 + 剔除掩膜
Image makeMaskOverlay(const Image& img, const AResult& r);
// 生成对比色块：实测色 | 判定色 | 次选色 | 白参考
Image makeSwatch(const AResult& r, const Palette& pal, int size = 160);
