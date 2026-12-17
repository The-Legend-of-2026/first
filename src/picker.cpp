// picker.cpp —— 纯 Win32 GDI 实现的取景框，不依赖任何第三方库
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include "picker.h"

namespace picker {
namespace {

struct Ctx {
    const Image* img = nullptr;
    double scale = 1.0;
    int dw = 0, dh = 0;

    HDC     memDC = nullptr;      // 缩放后的底图
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;

    HDC     paintDC = nullptr;    // 每次重绘用的可写缓冲
    HBITMAP paintBmp = nullptr;
    HGDIOBJ oldPaint = nullptr;
    uint8_t* paintBits = nullptr;

    Rect  sel;                    // 图像坐标
    bool  hasSel = false;
    bool  dragging = false;
    POINT drag0{};
    bool  accepted = false;
};

Ctx g;
const wchar_t* kClass = L"ColorrecPickerWnd";

RECT toClient(const Rect& r) {
    RECT o;
    o.left   = (LONG)std::lround(r.x * g.scale);
    o.top    = (LONG)std::lround(r.y * g.scale);
    o.right  = (LONG)std::lround((r.x + r.w) * g.scale);
    o.bottom = (LONG)std::lround((r.y + r.h) * g.scale);
    return o;
}

Rect selFromPoints(POINT a, POINT b) {
    int x0 = (int)std::lround(std::min(a.x, b.x) / g.scale);
    int y0 = (int)std::lround(std::min(a.y, b.y) / g.scale);
    int x1 = (int)std::lround(std::max(a.x, b.x) / g.scale);
    int y1 = (int)std::lround(std::max(a.y, b.y) / g.scale);
    x0 = std::clamp(x0, 0, g.img->w); x1 = std::clamp(x1, 0, g.img->w);
    y0 = std::clamp(y0, 0, g.img->h); y1 = std::clamp(y1, 0, g.img->h);
    return Rect(x0, y0, x1 - x0, y1 - y0);
}

// 把一块区域压暗。
// 之所以不用 AlphaBlend：它的 AlphaFormat=0 时只看 SourceConstantAlpha（255 就是全不透明），
// 会把整块盖成纯黑；要用逐像素 alpha 必须 AC_SRC_ALPHA + 预乘，坑多。
// 这里直接在 DIB 上乘一个系数，行为确定、也能精确控制压暗程度。
void darkenRect(int x, int y, int w, int h, int percent) {
    if (w <= 0 || h <= 0 || !g.paintBits) return;
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(g.dw, x + w), y1 = std::min(g.dh, y + h);
    for (int yy = y0; yy < y1; ++yy) {
        uint8_t* row = g.paintBits + ((size_t)yy * g.dw + x0) * 4;
        for (int xx = x0; xx < x1; ++xx, row += 4) {
            row[0] = (uint8_t)(row[0] * percent / 100);
            row[1] = (uint8_t)(row[1] * percent / 100);
            row[2] = (uint8_t)(row[2] * percent / 100);
        }
    }
}

void drawHintBar(HDC hdc, const wchar_t* tip) {
    RECT bg{0, g.dh - 34, g.dw, g.dh};
    HBRUSH br = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(hdc, &bg, br);
    DeleteObject(br);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(235, 235, 235));
    RECT rc{10, g.dh - 30, g.dw - 10, g.dh - 4};
    DrawTextW(hdc, tip, -1, &rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
}

void paint(HDC hdc) {
    // 先把底图拷进可写缓冲，再按需要压暗。
    // GdiFlush 不能省：GDI 的 BitBlt 可能被延迟执行，如果不先刷一次就直接改 DIB 的像素，
    // 稍后落地的 BitBlt 会把我们刚压暗的结果覆盖掉。
    BitBlt(g.paintDC, 0, 0, g.dw, g.dh, g.memDC, 0, 0, SRCCOPY);
    // [审查点 R9] GdiFlush 不能删：GDI 的 BitBlt 可能延迟落地，
    // 不先刷一次就改 DIB 像素，会在拖动时出现压暗区域闪回。
    GdiFlush();

    if (!g.hasSel) {
        BitBlt(hdc, 0, 0, g.dw, g.dh, g.paintDC, 0, 0, SRCCOPY);
        drawHintBar(hdc, L"按住鼠标左键拖出一个框，圈住要识别的衣物        Enter 确认    Esc 取消");
        return;
    }

    RECT rc = toClient(g.sel);

    // 选区之外压暗到 45%，选区内保持原样 —— 一眼就能看清将用哪一块
    darkenRect(0, 0, g.dw, rc.top, 45);
    darkenRect(0, rc.bottom, g.dw, g.dh - rc.bottom, 45);
    darkenRect(0, rc.top, rc.left, rc.bottom - rc.top, 45);
    darkenRect(rc.right, rc.top, g.dw - rc.right, rc.bottom - rc.top, 45);

    BitBlt(hdc, 0, 0, g.dw, g.dh, g.paintDC, 0, 0, SRCCOPY);

    HPEN pen = CreatePen(PS_SOLID, 2, RGB(0, 230, 118));
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    wchar_t info[96];
    swprintf(info, 96, L"%d x %d", g.sel.w, g.sel.h);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 230, 118));
    RECT tr{rc.left + 6, rc.top + 6, rc.left + 220, rc.top + 28};
    DrawTextW(hdc, info, -1, &tr, DT_LEFT | DT_SINGLELINE);

    drawHintBar(hdc, L"可拖动重新框选      Enter 确认    Esc 取消    R 重来");
}

void acceptSelection(HWND hwnd) {
    if (!g.hasSel || g.sel.w < 8 || g.sel.h < 8) {
        MessageBoxW(hwnd, L"请先用鼠标拖出一个框，圈住要识别的衣物。", L"还没框选",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    g.accepted = true;
    // 这里必须直接 DestroyWindow，不能 PostMessage(WM_CLOSE) 就完事：
    // 消息循环是"取消息 -> 派发"的，一旦循环因为别的条件退出，
    // 排在队列里的 WM_CLOSE 就永远不会被派发，窗口会变成看得见、关不掉的僵尸。
    DestroyWindow(hwnd);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        g.dragging = true;
        g.drag0 = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        g.sel = Rect();
        g.hasSel = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOUSEMOVE:
        if (g.dragging) {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            g.sel = selFromPoints(g.drag0, p);
            g.hasSel = (g.sel.w > 2 && g.sel.h > 2);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (g.dragging) {
            ReleaseCapture();
            g.dragging = false;
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            g.sel = selFromPoints(g.drag0, p);
            g.hasSel = (g.sel.w >= 8 && g.sel.h >= 8);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        acceptSelection(hwnd);
        return 0;

    case WM_KEYDOWN:
        if (wp == VK_RETURN) { acceptSelection(hwnd); return 0; }
        if (wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wp == 'R')       { g.hasSel = false; g.sel = Rect(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void buildBackBuffer(HDC screenDC) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g.dw;
    bi.bmiHeader.biHeight = -g.dh;     // 负值 = 自上而下
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    g.bmp = CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!g.bmp || !bits) return;
    g.memDC = CreateCompatibleDC(screenDC);
    g.oldBmp = SelectObject(g.memDC, g.bmp);

    uint8_t* p = (uint8_t*)bits;
    const Image& im = *g.img;
    for (int y = 0; y < g.dh; ++y) {
        int sy = std::min(im.h - 1, (int)(y / g.scale));
        uint8_t* row = p + (size_t)y * g.dw * 4;
        for (int x = 0; x < g.dw; ++x) {
            int sx = std::min(im.w - 1, (int)(x / g.scale));
            const uint8_t* q = im.at(sx, sy);
            row[x * 4 + 0] = q[2];
            row[x * 4 + 1] = q[1];
            row[x * 4 + 2] = q[0];
            row[x * 4 + 3] = 255;
        }
    }

    // 每次重绘用的可写缓冲
    void* pbits = nullptr;
    g.paintBmp = CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &pbits, nullptr, 0);
    if (!g.paintBmp || !pbits) return;
    g.paintBits = (uint8_t*)pbits;
    g.paintDC = CreateCompatibleDC(screenDC);
    g.oldPaint = SelectObject(g.paintDC, g.paintBmp);
}

} // namespace

bool chooseRegion(const Image& img, Rect& rect) {
    if (img.empty()) return false;

    SetProcessDPIAware();

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int maxW = std::max(320, std::min(1100, (int)(wa.right - wa.left) - 120));
    int maxH = std::max(240, std::min(760,  (int)(wa.bottom - wa.top) - 200));

    g = Ctx{};
    g.img = &img;
    g.scale = std::min({1.0, (double)maxW / img.w, (double)maxH / img.h});
    g.dw = std::max(1, (int)std::lround(img.w * g.scale));
    g.dh = std::max(1, (int)std::lround(img.h * g.scale));
    g.sel = rect;
    g.hasSel = !rect.empty() && rect.w >= 8 && rect.h >= 8;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_CROSS);  // IDC_CROSS 是 MAKEINTRESOURCE 宏，非 UNICODE 构建下是 char*
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc)) return false;

    RECT wr{0, 0, g.dw, g.dh};
    AdjustWindowRect(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
    int winW = wr.right - wr.left, winH = wr.bottom - wr.top;
    int px = wa.left + ((int)(wa.right - wa.left) - winW) / 2;
    int py = wa.top + ((int)(wa.bottom - wa.top) - winH) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, kClass,
                                L"框选要识别的衣物 —— 拖一个框，Enter 确认，Esc 取消",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                px, py, winW, winH, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) { UnregisterClassW(kClass, hInst); return false; }

    HDC screenDC = GetDC(nullptr);
    buildBackBuffer(screenDC);
    ReleaseDC(nullptr, screenDC);
    if (!g.memDC) {
        DestroyWindow(hwnd);
        UnregisterClassW(kClass, hInst);
        return false;
    }

    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    // 循环条件用"窗口是否还存在"，不要用自定义标志：
    // 只要窗口还在就必须继续泵消息，否则窗口会留在屏幕上但再没人处理它。
    MSG msg;
    while (IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (IsWindow(hwnd)) DestroyWindow(hwnd);       // 异常路径兜底
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {}

    if (g.paintDC) { SelectObject(g.paintDC, g.oldPaint); DeleteObject(g.paintBmp); DeleteDC(g.paintDC); }
    SelectObject(g.memDC, g.oldBmp);
    DeleteObject(g.bmp);
    DeleteDC(g.memDC);
    UnregisterClassW(kClass, hInst);

    if (g.accepted && !g.sel.empty()) {
        rect = g.sel;
        return true;
    }
    return false;
}

} // namespace picker
