// camera.h —— 摄像头单帧抓取（Windows Media Foundation）
//
// 注意本模块的定位：只负责"按一次快门"，不做任何视频流处理。
// 抓到的这一帧被落盘成 PNG，后续识别流程与 --image 完全一致、完全可复现。
#pragma once
#include "image.h"
#include <string>
#include <vector>

namespace camera {

struct DeviceInfo {
    std::string name;
    int index = 0;
};

// 枚举本机视频采集设备
bool listDevices(std::vector<DeviceInfo>& out, std::string& err);

// 抓取一帧。warmupFrames 用于等待自动曝光/自动白平衡收敛——
// 这是手机拍照"按下快门前一秒画面会变亮"的同一原因，帧数太少会拿到偏色帧。
bool captureOnce(int deviceIndex, int warmupFrames, Image& out, std::string& err);

} // namespace camera
