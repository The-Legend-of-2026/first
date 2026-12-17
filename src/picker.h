// picker.h —— 取景框：把拍到的照片显示出来，让用户拖一个矩形圈出衣物。
//
// 为什么需要它：
//   默认的"画面中央 50%×60%"在人像自拍时会同时框住脸、天花板和衣服，
//   混合出来的主色谁也不像。让人自己圈一下，比让用户手算 --roi 坐标现实得多。
#pragma once
#include "image.h"

namespace picker {

// 弹出窗口让用户框选。rect 传入初始框（可为空），确认后写回选中的图像坐标。
// 返回 false 表示用户取消（Esc / 关窗）。
bool chooseRegion(const Image& img, Rect& rect);

} // namespace picker
