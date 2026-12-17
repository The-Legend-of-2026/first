// main.cpp —— 命令行入口
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "analyze.h"
#include "camera.h"
#include "palette.h"
#include "picker.h"
#include "body.h"
#include "wic_io.h"

namespace fs = std::filesystem;

// ---------------------------------------------------------------- 工具
// [审查点 R10] 路径必须全程 wstring。项目路径含中文，窄字符串构造 path 会抛
// filesystem_error（见 docs/03 的 E12）。任何新增的文件操作都要走宽字符。
// 全程用宽字符路径。
// 原因：MinGW 的 std::filesystem 在"窄字符串 → path"这一步会用 C locale 做编码转换，
// 路径里一旦有中文就直接抛 filesystem_error("Illegal byte sequence")。
// 所以凡是碰文件系统的地方，一律 wstring。
static std::wstring exeDirW() {
    wchar_t buf[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0) return L".";
    fs::path p(buf);
    return p.parent_path().wstring();
}

// 给 printf 用的 UTF-8 版本
static std::string exeDir() { return wic::narrow(exeDirW()); }

static std::string nowStamp() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char b[32];
    snprintf(b, sizeof(b), "%04d%02d%02d_%02d%02d%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return b;
}

static Rect parseRect(const std::string& s, bool& ok) {
    Rect r;
    ok = false;
    int a, b, c, d;
    if (sscanf(s.c_str(), "%d,%d,%d,%d", &a, &b, &c, &d) == 4) {
        r = Rect(a, b, c, d);
        ok = true;
    }
    return r;
}

static void printUsage() {
    printf(
        "衣物颜色识别 (colorrec)  v1.0\n"
        "\n"
        "取图\n"
        "  --image <路径>            读取本地图片 (jpg/png/bmp)，主路径\n"
        "  --camera                  调用摄像头抓取单帧\n"
        "  --cam-index <n>           摄像头序号，默认 0\n"
        "  --warmup <n>              抓拍前丢弃的帧数，默认 12（等自动曝光/白平衡收敛）\n"
        "  --save <路径>             摄像头抓到的原图存到哪，默认 data/captures\n"
        "  --list-cameras            列出可用摄像头\n"
        "\n"
        "识别\n"
        "  --scene <outdoor|indoor|night>   场景预设，默认 indoor\n"
        "  --roi <auto|center|rect:x,y,w,h> 分析区域，默认 auto（自动剔除背景）\n"
        "  --wb <none|gray|maxrgb|card>     光照归一化，默认 maxrgb（白块法）\n"
        "  --card x,y,w,h            --wb card 时画面内灰卡/白纸的位置\n"
        "  --min-conf <0..1>         覆盖置信度门槛\n"
        "  --max-de <数值>           允许的最大色差，默认 15\n"
        "  --pick                    弹窗手动框选衣物区域（双击启动时默认开启）\n"
        "  --no-pick                 不弹框选框\n"
        "  --no-body                 关闭自动定位躯干（默认开启，靠肤色找人脸推算）\n"
        "  --no-lrel                 关闭相对明度归一化（消融对比用）\n"
        "  --kl <数值>               有彩色分支的明度权重，默认 2.0（消融对比用）\n"
        "\n"
        "输出\n"
        "  --json                    JSON 格式输出\n"
        "  --debug-dir <目录>        输出 ROI/掩膜/色块对比图\n"
        "  --quiet                   只打印一行结论\n"
        "  --palette <路径>          指定颜色字典\n");
}

// ---------------------------------------------------------------- JSON
static std::string jesc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += c;
    }
    return o;
}

// 双击 exe 运行时，控制台窗口会在程序退出后立刻关闭，用户什么都没看见。
// 检测到标准输入是控制台时，打印完用法后停住等回车。
static void pauseIfInteractive() {
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        printf("\n按回车键退出 ...");
        fflush(stdout);
        char buf[8];
        if (!fgets(buf, sizeof(buf), stdin)) { /* 读不到就算了 */ }
    }
}

// 双击（不带参数）时给这个，而不是一屏参数表 —— 用户此刻只想知道"怎么用起来"
static void printWelcome() {
    printf(
        "\n"
        "  衣物颜色识别 colorrec  v1.0\n"
        "\n"
        "  这个程序要带参数运行。三种用法，从最简单的开始：\n"
        "\n"
        "  【1】先看看它能不能跑\n"
        "       双击同目录下的  run_demo.bat\n"
        "       它会自动识别 tests\\samples 里的示例图片。\n"
        "\n"
        "  【2】认一张自己的照片\n"
        "       直接把图片文件拖到 colorrec.exe 的图标上。\n"
        "       或者用命令行：  colorrec.exe --image 照片.jpg\n"
        "\n"
        "  【3】用摄像头现拍一张再认\n"
        "       colorrec.exe --camera\n"
        "       路灯环境加 --scene night，室内昏暗加 --scene indoor\n"
        "\n"
        "  完整参数说明：  colorrec.exe --help\n"
        "\n");
}

// 找一张内置示例图，用于"双击运行、没带参数"的场景。
// 依次在 exe 所在目录、上一级目录、当前目录下找 tests/samples/*.png。
static std::wstring findSampleImage() {
    std::vector<fs::path> dirs = {
        fs::path(exeDirW()) / L"tests" / L"samples",
        fs::path(exeDirW()) / L".." / L"tests" / L"samples",
        fs::path(L"tests") / L"samples",
    };
    for (auto& d : dirs) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        std::vector<std::wstring> found;
        for (auto& e : fs::directory_iterator(d, ec)) {
            if (!e.is_regular_file()) continue;
            std::wstring ext = e.path().extension().wstring();
            for (auto& c : ext) c = (wchar_t)towlower(c);
            if (ext == L".png" || ext == L".jpg" || ext == L".bmp")
                found.push_back(e.path().lexically_normal().wstring());
        }
        if (!found.empty()) {
            std::sort(found.begin(), found.end());
            return found.front();
        }
    }
    return L"";
}

static int runMain() {
    SetConsoleOutputCP(CP_UTF8);

    // Windows 的 argv 是 ANSI 编码，中文路径会乱码；改用宽字符命令行重新解析
    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(wic::narrow(wargv[i]));
    if (wargv) LocalFree(wargv);

    std::string imagePath, savePath, debugDir, palettePath;
    bool useCamera = false, listCams = false, jsonOut = false, quiet = false, noLrel = false;
    bool pickFlag = false, noPickFlag = false, noBodyFlag = false;
    int  camIndex = 0, warmup = 12;
    AnalyzeOptions opt;
    opt.roi = Rect();            // 空 = 用默认中央区域
    std::string roiSpec = "auto";
    std::string scene = "indoor";
    bool minConfSet = false;

    for (size_t i = 0; i < args.size(); ++i) {
        std::string a = args[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= args.size()) {
                fprintf(stderr, "参数 %s 缺少取值\n", what);
                exit(2);
            }
            return args[++i];
        };
        if      (a == "--image")   imagePath = next("--image");
        else if (a == "--camera")  useCamera = true;
        else if (a == "--cam-index") camIndex = std::stoi(next("--cam-index"));
        else if (a == "--warmup")  warmup = std::stoi(next("--warmup"));
        else if (a == "--save")    savePath = next("--save");
        else if (a == "--list-cameras") listCams = true;
        else if (a == "--scene")   scene = next("--scene");
        else if (a == "--roi")     roiSpec = next("--roi");
        else if (a == "--wb")      opt.wb = next("--wb");
        else if (a == "--card")    { std::string c = next("--card"); bool ok; opt.card = parseRect(c, ok); }
        else if (a == "--min-conf"){ opt.minConf = std::stod(next("--min-conf")); minConfSet = true; }
        else if (a == "--max-de")  opt.maxDE = std::stod(next("--max-de"));
        else if (a == "--kl")      opt.kLchroma = std::stod(next("--kl"));
        else if (a == "--no-lrel") noLrel = true;
        else if (a == "--pick")    pickFlag = true;
        else if (a == "--no-pick") noPickFlag = true;
        else if (a == "--no-body") noBodyFlag = true;
        else if (a == "--json")    jsonOut = true;
        else if (a == "--quiet")   quiet = true;
        else if (a == "--debug-dir") debugDir = next("--debug-dir");
        else if (a == "--palette") palettePath = next("--palette");
        else if (a == "--help" || a == "-h") { printUsage(); return 0; }
        else if (!a.empty() && a[0] == '-') { fprintf(stderr, "未知参数 %s\n", a.c_str()); return 2; }
        else if (imagePath.empty()) imagePath = a;   // 允许直接跟路径
    }

    opt.scene = scene;
    opt.useRelativeL = !noLrel;

    // ---- 摄像头列表
    if (listCams) {
        std::vector<camera::DeviceInfo> devs;
        std::string err;
        if (!camera::listDevices(devs, err)) { fprintf(stderr, "枚举失败: %s\n", err.c_str()); return 1; }
        if (devs.empty()) { printf("未发现摄像头\n"); return 0; }
        for (auto& d : devs) printf("[%d] %s\n", d.index, d.name.c_str());
        return 0;
    }

    // ---- 颜色字典
    if (palettePath.empty()) {
        std::wstring ed = exeDirW();
        palettePath = wic::narrow(findPalette({
            (fs::path(ed) / L"data" / L"palette.csv").wstring(),
            (fs::path(ed) / L".." / L"data" / L"palette.csv").wstring(),
            L"data/palette.csv",
            L"../data/palette.csv",
            L"palette.csv",
        }));
    }
    Palette pal;
    std::string perr;
    std::wstring wPal = wic::widen(palettePath);
    if (palettePath.empty() || !pal.load(wPal, perr)) {
        fprintf(stderr, "颜色字典加载失败。\n");
        if (palettePath.empty()) {
            fprintf(stderr, "  在以下位置都没找到 palette.csv：\n");
            fprintf(stderr, "    %s\\data\\palette.csv\n", exeDir().c_str());
            fprintf(stderr, "    %s\\..\\data\\palette.csv\n", exeDir().c_str());
            fprintf(stderr, "    data\\palette.csv（当前目录）\n");
            fprintf(stderr, "  请确认 data 目录和 exe 在一起，或用 --palette 指定路径。\n");
        } else {
            fprintf(stderr, "  %s\n", perr.c_str());
        }
        return 1;
    }

    // 抓拍原图的存放根目录：跟着颜色字典所在的 data 目录走，
    // 而不是跟着"当前工作目录"。双击运行时 cwd 是 exe 所在目录（build），
    // 用相对路径会把照片存到 build\data\captures 里去，用户根本找不到。
    fs::path dataRoot;
    {
        std::error_code ec;
        fs::path absPal = fs::absolute(fs::path(wPal), ec);
        dataRoot = ec ? fs::path(wPal).parent_path() : absPal.parent_path();
        dataRoot = dataRoot.lexically_normal();   // 去掉 build\..\ 这类残余
    }

    // ---- ROI 解析
    if (roiSpec == "center") {
        opt.roi = Rect();
    } else if (roiSpec == "auto") {
        opt.autoMask = true;                 // auto 用默认中央框 + 背景剔除
    } else if (roiSpec.rfind("rect:", 0) == 0) {
        bool ok;
        opt.roi = parseRect(roiSpec.substr(5), ok);
        if (!ok) { fprintf(stderr, "--roi rect 格式应为 rect:x,y,w,h\n"); return 2; }
    } else {
        fprintf(stderr, "--roi 取值非法: %s\n", roiSpec.c_str());
        return 2;
    }

    // ---- 取图
    // 优先级：--image > --camera > （无参数时）摄像头 > 内置示例图
    //
    // 任务书要求的就是"通过摄像头识别衣物"，所以不带参数双击时默认走摄像头，
    // 而不是先拿样张糊弄。摄像头不可用（没装、被占用、没授权）才退回示例图，
    // 保证任何时候都能看到一次完整结果，不至于又是一闪而过。
    Image img;
    std::string srcDesc;
    bool fromCamera = false;

    bool explicitCamera = useCamera;
    if (!useCamera && imagePath.empty()) useCamera = true;   // 双击无参数：默认走摄像头

    if (useCamera) {
        std::string cerr;
        if (!explicitCamera) fprintf(stderr, "正在打开摄像头 ...\n");
        if (!camera::captureOnce(camIndex, warmup, img, cerr)) {
            if (!explicitCamera) {
                // 双击场景：摄像头失败不该直接报错退出，退回示例图
                fprintf(stderr, "摄像头不可用（%s）\n", cerr.c_str());
                fprintf(stderr, "改用内置示例图演示。排查摄像头可以运行：colorrec.exe --list-cameras\n\n");
            } else {
                fprintf(stderr, "抓拍失败: %s\n", cerr.c_str());
                return 1;
            }
        } else {
            fromCamera = true;
        }
    }

    if (fromCamera) {
        srcDesc = "摄像头 #" + std::to_string(camIndex);
        fs::path capDir = dataRoot.empty()
            ? (fs::path(exeDirW()) / L"data" / L"captures")
            : (dataRoot / L"captures");
        std::wstring wSave = savePath.empty()
            ? (capDir / wic::widen("cap_" + nowStamp() + ".png")).wstring()
            : wic::widen(savePath);
        std::error_code ec;
        fs::create_directories(fs::path(wSave).parent_path(), ec);
        std::string serr;
        if (wic::save(wSave, img, serr)) srcDesc += " -> " + wic::narrow(wSave);
        else fprintf(stderr, "警告: 原图保存失败 %s\n", serr.c_str());
    } else {
        if (imagePath.empty()) {
            std::wstring sample = findSampleImage();
            if (sample.empty()) {
                printWelcome();
                return 2;
            }
            imagePath = wic::narrow(sample);
            fprintf(stderr, "使用内置示例图: %s\n\n", imagePath.c_str());
        }
        std::string err;
        if (!wic::load(imagePath, img, err)) { fprintf(stderr, "读图失败: %s (%s)\n", err.c_str(), imagePath.c_str()); return 1; }
        srcDesc = imagePath;
    }

    // 交互流程（双击启动 / 显式 --pick）才做自动定位。
    // 它是给人眼的辅助，不该作用在任意图片文件上：橘色/驼色衣物和木色墙面
    // 在 YCbCr 上和皮肤几乎不可分，静默套一个错误的框比不套更糟。
    bool wantPick = (pickFlag || args.empty()) && !noPickFlag && !jsonOut && !quiet;

    // ---- 自动定位躯干
    // 没有显式给 ROI 时，先试着用肤色找人脸、按比例推躯干。
    // 成功就把结果当作取景窗的初始框 —— 用户按一次回车就能出结果，想调再拖。
    if (opt.roi.empty() && !noBodyFlag && wantPick) {
        Rect torso;
        std::string why;
        if (body::findTorso(img, torso, &why)) {
            opt.roi = torso;
            // 框已经是"衣服所在区域"了，再叠一层背景剔除只会帮倒忙：
            // 黑外套和场景里的深色（别人的深色衣服、深色桌椅）很接近，
            // 掩膜会把外套本身当背景剔掉（实测框内只剩 28.7% 像素）。
            opt.autoMask = false;
            if (!quiet && !jsonOut)
                fprintf(stderr, "已自动定位到躯干 %dx%d @ %d,%d（可在取景窗里微调）\n",
                        torso.w, torso.h, torso.x, torso.y);
        } else if (!quiet && !jsonOut) {
            fprintf(stderr, "未能自动定位躯干（%s），请手动框选\n", why.c_str());
        }
    }

    // ---- 手动框选
    // 双击启动（或显式 --pick）时弹取景框，让用户自己圈出衣物。
    // 默认的"画面正中"在人像自拍时会框住脸和背景，混合出来的主色谁也不像。
    {
        if (wantPick) {
            Rect sel = opt.roi;          // 自动定位的结果作为初始框
            if (picker::chooseRegion(img, sel)) {
                opt.roi = sel;
                opt.autoMask = false;   // 已经手工圈好了，不要再做背景剔除
            } else if (!opt.roi.empty()) {
                fprintf(stderr, "已取消框选，使用自动定位的区域\n\n");
            } else {
                fprintf(stderr, "已取消框选，按默认中央区域识别\n\n");
            }
        }
    }

    // ---- 大图先缩放：手机照片动辄四千万像素，颜色识别用不上，还拖慢处理
    if (std::max(img.w, img.h) > 1600) {
        double s = 1600.0 / std::max(img.w, img.h);
        int ow = img.w, oh = img.h;
        img = downscale(img, 1600);
        if (!opt.roi.empty()) {
            opt.roi = Rect((int)std::lround(opt.roi.x * s), (int)std::lround(opt.roi.y * s),
                           std::max(1, (int)std::lround(opt.roi.w * s)),
                           std::max(1, (int)std::lround(opt.roi.h * s)));
        }
        if (!opt.card.empty()) {
            opt.card = Rect((int)std::lround(opt.card.x * s), (int)std::lround(opt.card.y * s),
                            std::max(1, (int)std::lround(opt.card.w * s)),
                            std::max(1, (int)std::lround(opt.card.h * s)));
        }
        if (!quiet && !jsonOut)
            fprintf(stderr, "提示: 原图 %dx%d 已缩放到 %dx%d 处理\n", ow, oh, img.w, img.h);
    }



    ScenePreset sp = scenePreset(scene);
    if (!minConfSet) opt.minConf = sp.minConf;
    // 没显式指定白平衡时，跟随场景预设
    bool wbSet = false;
    for (auto& a : args) if (a == "--wb") wbSet = true;
    if (!wbSet) opt.wb = sp.defaultWb;
    opt.debug = !debugDir.empty();

    // ---- 识别
    auto t0 = std::chrono::steady_clock::now();
    AResult r = analyze(img, opt, pal);
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // ---- 调试图
    std::string dbgNote;
    if (!debugDir.empty()) {
        std::error_code ec;
        fs::path dd = wic::widen(debugDir);
        fs::create_directories(dd, ec);
        std::string e;
        fs::path roiPng = (dd / L"roi_mask.png");
        if (wic::save(roiPng.wstring(), makeMaskOverlay(img, r), e)) {
            dbgNote = wic::narrow(roiPng.wstring());
            fprintf(stderr, "调试图说明：绿框=取样区；变暗去色的区域=被剔除的像素（过曝/过黑/背景），不代表衣物真实颜色\n");
        }
        wic::save((dd / L"swatch.png").wstring(), makeSwatch(r, pal), e);
    }

    // ---- 输出
    if (jsonOut) {
        printf("{\n");
        printf("  \"image\": \"%s\",\n", jesc(srcDesc).c_str());
        printf("  \"scene\": \"%s\",\n", sp.key.c_str());
        printf("  \"decided\": %s,\n", r.decided ? "true" : "false");
        printf("  \"color\": \"%s\",\n", jesc(r.name).c_str());
        printf("  \"confidence\": %.4f,\n", r.confidence);
        printf("  \"deltaE00\": %.4f,\n", r.dE1);
        printf("  \"runnerUp\": \"%s\",\n", jesc(r.runnerUp).c_str());
        printf("  \"runnerUpDeltaE00\": %.4f,\n", r.dE2);
        printf("  \"reason\": \"%s\",\n", jesc(r.reason).c_str());
        printf("  \"lab\": {\"L\": %.3f, \"a\": %.3f, \"b\": %.3f, \"C\": %.3f, \"h\": %.3f},\n",
               r.lab.L, r.lab.a, r.lab.b, r.chroma, r.hue);
        printf("  \"relativeLightness\": %.3f,\n", r.Lrel);
        printf("  \"lightnessWithoutNorm\": %.3f,\n", r.LrelWithout);
        printf("  \"whiteRefL\": %.3f,\n", r.Lref);
        printf("  \"sampling\": {\"roiPixels\": %d, \"keptPixels\": %d, \"keptRatio\": %.4f,"
               " \"specularRatio\": %.4f, \"darkRatio\": %.4f, \"spread\": %.3f,"
               " \"distinctClusters\": %d, \"mixed\": %s},\n",
               r.totalPx, r.keptPx, r.keptRatio, r.specRatio, r.darkRatio, r.spread,
               r.distinctClusters, r.mixed ? "true" : "false");
        printf("  \"whiteBalance\": {\"mode\": \"%s\", \"desc\": \"%s\", \"gains\": [%.4f, %.4f, %.4f]},\n",
               opt.wb.c_str(), jesc(r.wbDesc).c_str(), r.gains.r, r.gains.g, r.gains.b);
        printf("  \"elapsedMs\": %.1f,\n", ms);
        printf("  \"candidates\": [");
        for (size_t i = 0; i < r.top.size(); ++i) {
            if (i) printf(", ");
            printf("{\"name\": \"%s\", \"dE\": %.3f}", jesc(r.top[i].name).c_str(), r.top[i].dE);
        }
        printf("]\n}\n");
        return r.decided ? 0 : 3;
    }

    if (quiet) {
        printf("%s %.2f\n", r.name.c_str(), r.confidence);
        return r.decided ? 0 : 3;
    }

    // ---- 人读格式
    auto line = []() { printf("────────────────────────────────────────────────────────\n"); };
    line();
    printf(" 图像      : %s  (%dx%d)\n", srcDesc.c_str(), img.w, img.h);
    printf(" 场景      : %s\n", sp.label.c_str());
    printf(" 分析区域  : %s  %dx%d @ %d,%d\n",
           opt.autoMask ? "自动（剔除背景）" : (roiSpec == "center" ? "中央" : "手动"),
           r.roiUsed.w, r.roiUsed.h, r.roiUsed.x, r.roiUsed.y);
    printf(" 白平衡    : %s  增益 R%.3f G%.3f B%.3f\n",
           r.wbDesc.c_str(), r.gains.r, r.gains.g, r.gains.b);
    printf(" 采样      : 保留 %d/%d 像素 (%.1f%%)  高光 %.1f%%  死黑 %.1f%%\n",
           r.keptPx, r.totalPx, r.keptRatio * 100, r.specRatio * 100, r.darkRatio * 100);
    printf(" 测量      : L*=%.1f  a*=%+.1f  b*=%+.1f   C*=%.1f  h=%.1f°\n",
           r.lab.L, r.lab.a, r.lab.b, r.chroma, r.hue);
    printf(" 相对明度  : %.1f / 100   (场景白参考 L*=%.1f)\n", r.Lrel, r.Lref);
    line();
    if (r.decided) {
        printf(" 判定      : 【%s】\n", r.name.c_str());
    } else {
        printf(" 判定      : 无法判定  (%s)\n", r.reason.c_str());
    }
    printf(" 色差      : ΔE00 = %.2f   次选 %s (%.2f)\n",
           r.dE1, r.runnerUp.empty() ? "-" : r.runnerUp.c_str(), r.dE2);
    printf(" 置信度    : %.2f  %s\n", r.confidence, r.decided ? "[通过]" : "[未达门槛]");
    if (!r.reason.empty() && r.decided) printf(" 备注      : %s\n", r.reason.c_str());
    // 无彩色判定依赖"画面里有一块真正的白色"当基准。很多情况下最亮的其实是
    // 被测衣物自己的反光（光滑面料尤其明显），拿它当白参考会把黑衣服算成灰。
    // 这是物理限制，不是参数没调好 —— 至少要说清楚。
    if (r.chroma < opt.achromaticC && r.decided && r.Lref < 85.0) {
        printf(" 提示      : 画面里没有独立的白色参考（最亮表面 L*%.0f 可能就来自衣物反光），\n", r.Lref);
        printf("             白/灰/黑容易判偏亮。把一张白纸、白墙或白衣一起拍进画面会更准。\n");
    }
    printf(" 耗时      : %.0f ms\n", ms);
    if (!dbgNote.empty()) printf(" 调试图    : %s\n", dbgNote.c_str());
    line();
    return r.decided ? 0 : 3;
}

// 包装层：双击（不带参数）运行时，跑完停住，别让窗口一闪就没。
int main(int, char**) {
    int argc = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool noArgs = (argc <= 1);
    if (w) LocalFree(w);

    int rc = runMain();
    if (noArgs) pauseIfInteractive();
    return rc;
}
