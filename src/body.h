// body.h —— 无模型的人体粗定位：用肤色找到人脸，再由人脸推算躯干区域。
//
// 为什么需要它：
//   程序本身只回答"这块布是什么颜色"，不知道衣服在哪。让用户每次手动画框体验很差。
//   在没有分割模型的条件下，可以先找脸（肤色是个相当稳定的线索），
//   再按人体比例由脸推躯干 —— 自拍场景足够用。
//
// 局限：
//   只对"穿着衣服的人"有效。衣服搭在椅子上、挂在墙上时找不到，会返回 false，
//   调用方退回手动框选。
#pragma once
#include <string>
#include "image.h"

namespace body {

// 在图像里定位躯干区域（衣服所在的大致范围）。
// 成功返回 true 并写入 out（图像坐标）；失败返回 false，why 里给原因。
bool findTorso(const Image& img, Rect& out, std::string* why = nullptr);

} // namespace body
