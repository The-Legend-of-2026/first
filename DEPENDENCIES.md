# 依赖清单（D1 要求）

> 任务书 D1 原文：「提交完整源码、**依赖清单**、必要资源文件及可运行程序。」
> 本文件就是这个依赖清单。分三层写：**运行时依赖**、**编译期依赖**、**测试工具链依赖**，
> 每一条都注明「怎么验证」，可当场核对。

---

## 一、结论先写在前面

| 层级 | 第三方依赖 | 说明 |
|---|---|---|
| **运行时**（`build/colorrec.exe`） | **0 个** | 只依赖 Windows 10/11 自带的系统 DLL |
| **编译期** | **1 个**：MinGW-w64 g++（C++17） | 仅开发机需要，目标机器不需要 |
| **测试工具链** | **2 个**：Python 3 + numpy + Pillow | 仅跑测试集/自检时需要 |

`colorrec.exe` 是 **3.4 MB 的单文件、静态链接、零第三方运行时**，
拷到任何一台 Windows 10/11 上双击就能跑，不用装任何东西。

---

## 二、运行时依赖（`build/colorrec.exe`）

### 2.1 实测导入表

用 `objdump -p build\colorrec.exe` 读出 PE 导入表，共 **20 个 DLL，全部是 Windows 系统自带**：

| DLL | 用途 | 来源 |
|---|---|---|
| `KERNEL32.dll` | 进程/内存/文件基础 API | 系统 |
| `USER32.dll` | 窗口、消息循环（取景窗） | 系统 |
| `GDI32.dll` | 取景窗绘图、`GdiFlush` | 系统 |
| `MF.dll` `MFPlat.DLL` `MFReadWrite.dll` | 摄像头抓帧（Media Foundation） | 系统 |
| `SHELL32.dll` | 打开文件夹（抓拍图所在目录） | 系统 |
| `ole32.dll` | COM 初始化（Media Foundation 前置） | 系统 |
| `api-ms-win-crt-*.dll`（11 个） | UCRT（Universal C Runtime） | 系统（Win10 起内置） |

> **没有** OpenCV、没有 OpenGL、没有 Qt、没有 .NET、没有 Python 运行时。
> 摄像头用的是 Windows 原生 Media Foundation，图片读写用的是原生 WIC，
> 色彩空间与 CIEDE2000 全部自己实现（见 `src/color.h`）。

**怎么验证**（开发机执行）：

```bat
objdump -p build\colorrec.exe | findstr "DLL Name"
```

### 2.2 静态链接说明

`build.bat` 第 21 行加了 `-static`：

```
g++ -std=c++17 -O2 -DNDEBUG src\main.cpp src\analyze.cpp src\camera.cpp src\palette.cpp ^
    src\wic_io.cpp src\picker.cpp src\body.cpp -o build\colorrec.exe ^
    -lole32 -lmf -lmfplat -lmfreadwrite -lmfuuid -lwindowscodecs -luuid -lshell32 -lgdi32 -luser32 -static
```

`-static` 把 `libgcc` / `libstdc++` / `libwinpthread` **链进 exe 内部**，
所以目标机器不需要装 MinGW，也不会出现「缺少 libstdc++-6.dll」这类报错。

### 2.3 操作系统要求

| 项目 | 要求 |
|---|---|
| 操作系统 | Windows 10 / 11（64 位） |
| 摄像头 | 可选。没有摄像头时自动退回内置示例图，程序仍能给出结果 |
| 运行库 | 无额外要求（UCRT 是 Win10 起系统自带） |

---

## 三、编译期依赖

| 依赖 | 版本（实测） | 用途 | 是否必需 |
|---|---|---|---|
| **MinGW-w64 g++** | 16.2.0（x86_64-ucrt-posix-seh） | 编译 C++17 源码 | 是（仅开发机） |
| CMake | ≥ 3.10（可选） | 走 `CMakeLists.txt` 备选构建路径 | 否，`build.bat` 不需要 |

**安装**：<https://www.mingw-w64.org/downloads/>，把 `...\mingw64\bin` 加进 `PATH`。
`build.bat` 会先 `where g++`，找不到就打印：

```
[ERROR] g++ not found in PATH.
```

并给下载链接，不会吐一堆看不懂的编译错误。

**为什么是 C++17**：用到了 `std::filesystem`、`std::optional`、结构化绑定。
`build.bat` 里已写死 `-std=c++17`。

---

## 四、测试工具链依赖（不影响交付程序）

只有 `tests\` 和 `tools\` 下的脚本需要，**`colorrec.exe` 本身不需要**。

| 依赖 | 版本（实测） | 用途 |
|---|---|---|
| **Python** | 3.12.14（≥ 3.8 均可） | 跑测试生成器、评测脚本、自检脚本 |
| **numpy** | 2.3.5 | 合成样本的光源/噪声/暗角建模 |
| **Pillow** | 12.3.0 | 图片读写与拼接 |
| g++ | 同上 | `tests\test_ciede2000.py --cpp` 交叉验证色差公式时需要；缺了会自动降级为 WARN，不算失败 |

**安装**：

```bat
pip install -r requirements.txt
```

或手动：

```bat
pip install numpy pillow
```

**不装会怎样**：`colorrec.exe` 照常运行，只是跑不了 `tests\gen_scenes.py`、
`tests\run_eval.py`、`tools\selfcheck.py` 这三个脚本。
此时可以直接用包里已生成好的 `.review_gen\std` 与 `.review_gen\hard` 跑评测。

---

## 五、数据/资源依赖

| 资源 | 路径 | 说明 |
|---|---|---|
| 颜色字典 | `data\palette.csv` | 17 种衣物色，可现场改，改完立即生效（D1 验收要点） |
| 预览样张 | `tests\samples\` | 6 张，`run_demo.bat` 用 |
| 合成测试集 | `tests\samples\{outdoor,indoor,night}\` | 51 张标准集，由 `gen_scenes.py` 生成 |
| 合成挑战集 | `tests\samples\hard\` | 51 张挑战集，由 `gen_scenes.py --hard` 生成 |
| 实拍原图 | `tests\实拍\` | 10 张摄像头抓拍，文件名即抓拍时间 |
| 评测原始输出 | `tests\results\` | 历次评测的 txt / csv |

> 以上资源全部随包提交，不需要联网下载任何模型或权重文件。

---

## 六、自查命令

一条命令核对上面所有依赖声明：

```bat
python tools\selfcheck.py --quick
```

其中第 1 项「交付物文件齐全」会把本文件 `DEPENDENCIES.md` 与 `requirements.txt`
一起纳入检查；第 2 项会实际启动 `build\colorrec.exe` 验证它真能跑。

再单独核一次运行时依赖是否只有系统 DLL：

```bat
objdump -p build\colorrec.exe | findstr "DLL Name"
```

---

## 七、一句话总结（答辩可以直接念）

> 本程序的运行时第三方依赖为 **0**：摄像头走 Windows Media Foundation，
> 图片读写走 WIC，色彩空间与 CIEDE2000 自己实现，用 `-static` 静态链接，
> 产出一个 3.4 MB 的单文件 exe，拷到任何 Windows 10/11 上双击即用。
> 编译只需一个 MinGW-w64 g++；测试脚本另需 Python + numpy + Pillow，与交付程序无关。
