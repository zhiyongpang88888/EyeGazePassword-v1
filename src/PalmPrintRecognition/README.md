# 非接触式掌纹识别系统

本项目用普通 RGB 图像完成掌心定位、掌纹注册和身份比对。打开图片或采集视频后，系统检测 21 个关键点并提取 256 × 256 掌心区域。PQ1.1 筛查姿态、曝光和掌纹清晰度，随后融合 LBP、Gabor 和 HOG。用户可注册左右手多模板，进行 1:1 验证、同手别 1:N 检索、查看 Top-3 与未知拒绝结果。

## Windows x64 快速复现

| 拿到的文件 | 正确入口 |
| --- | --- |
| 免安装包 PalmPrint-Portable.zip | 完整解压，确认 Start.cmd 与 PalmPrintRecognition.exe 在同一目录。双击 SelfTest.cmd 自测，双击 Start.cmd 演示。 |
| 当前源码工程 | 在本 README 所在目录先运行 Build.cmd，再运行 Run.cmd。子目录 portable 只存放制作免安装包的脚本和配置，没有可执行程序。 |

1. 安装下表中的开发组件。只想演示时直接使用独立的 PalmPrint-Portable 包。
2. 完整解压源码包到较短、可写的目录，如 `E:\Palm`。将 **PalmPrint-Assets.zip 保持压缩状态**，放在 PalmPrintRecognition 文件夹旁边。仅取得 Git 源码时，先阅读下方的“资源准备”。
3. 进入 PalmPrintRecognition，双击 **Build.cmd**。脚本查找 SDK，提取并校验公开资源，用 Ninja 构建 Release 和 Debug，各自运行 6 项 CTest。
4. 看到两次 `100% tests passed` 后双击 **Run.cmd**。在“最近导入”区域点击“检测示例左掌（非镜像）”，应出现左手骨架、绿色取样框和掌心预览。详见[演示与测试](docs/DEMO.md)。

```text
PalmPrint-Source/
    PalmPrint-Assets.zip       公开模型、样图及许可，保留在 Git 外
    PalmPrintRecognition/      独立源码工程
        Build.cmd
        Run.cmd
        CMakeLists.txt
```

| 组件 | 已验证配置 |
| --- | --- |
| Windows 与编译器 | Windows x64，Visual Studio 2022/2026 组件中的 MSVC v143 x64（推荐 14.44）及 Windows SDK |
| 构建工具 | Visual Studio 的 C++ CMake 工具，包含 CMake 3.24 或以上和 Ninja |
| Qt | Qt 6.12.0 msvc2022_64，含 Widgets、Sql、QSQLITE、qwindows 和 qoffscreen 插件 |
| OpenCV | 5.0.0 Windows x64 vc16，包含 opencv_world500 和调试库，使用 DNN classic CPU |
| 脚本 | Windows PowerShell 5.1，使用系统自带的 ZIP 和 SHA-256 接口 |

源码使用 C++17。独立工程使用 OpenCV 5 的 TFLite 接口。眼控示例工程所用的 OpenCV 4.9 缺少本工程使用的接口。运行和编译均不依赖 Python、显卡或现有用户库。

### 自定义环境

在本目录中打开 PowerShell。仅当自动查找失败时，按安装位置修改对应变量。以下路径为示例。

```powershell
$env:PALMPRINT_QT_ROOT = 'C:\Qt\6.12.0\msvc2022_64'
$env:PALMPRINT_OPENCV_ROOT = 'C:\opencv\build'
$env:PALMPRINT_VS_ROOT = 'C:\Program Files\Microsoft Visual Studio\2022\Community'
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\build-v143.ps1 -Configuration Both -Offline
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\run-v143.ps1 -Configuration Release
```

Qt 目录下应有 bin 和 plugins；OpenCV 目录下应有 OpenCVConfig.cmake 与 x64\vc16。Visual Studio 脚本优先使用 vswhere。也可以改为单独编译 Debug 或 Release。若变更 SDK 或移动已构建的源码目录，建议重新解压干净源码，避免复用带绝对路径的旧 CMake 缓存。

### 资源准备

- 完整源码包可离线准备全部运行资源。模型和样图由脚本复制到忽略的 `build/resources`，仅接受已核对的 SHA-256。构建时将运行所需文件复制到各自的构建目录。
- 仅取得 Git 源码时，可以把 PalmPrint-Portable.zip 或已解压的 PalmPrint-Portable 文件夹放在工程旁边。也可显式指定 `-AssetRoot` 为资源 ZIP、运行版 ZIP 或运行版的 assets 目录。按目录选择资源时只读取清单内的十个文件。
- 没有本地资源且未指定 `-Offline` 时，脚本从 Google 和 Wikimedia 获取公开文件。网络受限、请求被限流或哈希变化时会停止。保留本地资源包即可绕开在线依赖，遇到校验错误应重新解压可信的完整包。
- 仅从命令行复测时可运行下面的命令。首次编译仍需上述开发组件。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\build-v143.ps1 -Configuration Release -Offline -AssetRoot '..\PalmPrint-Assets.zip'
```

## 工程与数据

核心实现见 `src/landmark`、`src/roi`、`src/quality`、`src/feature`、`src/matching`、`src/service` 和 `src/storage`。界面位于 `src/ui`，回归测试位于 `tests`。模型说明见 [models/README.md](models/README.md)，样图出处见 [licenses/SAMPLES.txt](licenses/SAMPLES.txt)。

Run.cmd 在工程内的 data 目录初始化 SQLite 数据库和最近导入路径，编译和测试使用 build 目录。自测使用独立临时库。个人图片、模板、数据库、模型、压缩包及构建目录均不提交 Git。请勿将运行过的文件夹直接转发。

本复现版基于 v0.10.0，保留 schema v3、PPF1/PPF2 和原识别阈值。打包调整见[复现版说明](docs/REPRODUCTION.md)。
