# EyeGazePassword — 眼神密码（C++ / OpenCV 课设）

基于 OpenCV 的「摄像头采集 → 人脸检测 → 人眼检测 → 九宫格视线追踪 → 眼神输入密码」系统。
在原始 Demo 上完成了三项扩展：

1. **眼神标定（E1）**：9 点眼网格标定（3×3 全格，双线性反查表）+ 5 点头标定；
2. **交互防抖（E4）**：EMA / One-Euro / Kalman 三档滤波 + 迟滞 + 3 帧稳定门 + 驻留 + 眨眼确认 + 选中冷却；
3. **安卓手机 App（任务 6）**：`android/` 下 Kotlin + OpenCV 工程，既能独立用手机摄像头运行，
   也能通过局域网连接电脑端（实时画面 + 九宫格 + 密码 + 全部控制按钮）。

---

## 功能清单（对应任务书）

| # | 任务 | 实现 | 代码位置 |
|---|------|------|---------|
| 1 | 摄像头采集视频 | `VideoCapture` 打开摄像头/视频文件，镜像显示，自动挑不黑的摄像头 | `src/main.cpp` |
| 2 | 人脸检测 | Haar 级联 `haarcascade_frontalface_alt2.xml` | `src/GazeTracker.cpp` |
| 3 | 人眼检测 | 人脸**上半区域** + `haarcascade_eye_tree_eyeglasses.xml`，OTSU 暗区质心找瞳孔 | `src/GazeTracker.cpp` |
| 4 | 视线追踪 + 九宫格 | 眼通道 + 头通道（平移 0.7 + 转角 0.3）融合；**9 点眼标定 + 5 点头标定**；三档防抖 + 迟滞 + 驻留/眨眼选中 | `src/GazeTracker.*`、`src/InteractionFilter.*`、`src/main.cpp` |
| 5 | 密码输入 | 密码模式下用九宫格数字输入 4 位密码（演示密码 `1234`） | `src/PasswordGate.*` / `src/main.cpp` |
| 6 | 扩展手机 App | 安卓独立模式（Kotlin + OpenCV）＋ 远程模式（连接桌面端 HTTP 桥） | `android/`、`src/NetBridge.*` |

---

## 环境要求

- Visual Studio 2022 或 2026（含“使用 C++ 的桌面开发”工作负载）
- OpenCV 4.x
  - 本机实际布局：`D:\opencv\opencv2`（`include/`、`lib/`、`bin/`，版本 4.14.0）
  - 也兼容官方布局：`D:\opencv\build` 或 `D:\opencv\opencv\build`（`x64\vc16\...`，如 4.9.0）
  - 可用环境变量 `OPENCV_DIR` 覆盖
- 一个 USB 摄像头（没有摄像头可用 `--video` 播视频）
- 安卓 App：Android Studio + JDK 17 + Android SDK（真机需要前置摄像头）

> 工程文件 `EyeGazePassword.vcxproj` 会自动探测本机 OpenCV 根目录/版本号，并在
> `v145`（VS 2026）与 `v143`（VS 2022）之间自动选择平台工具集，无需手工改路径。

---

## 编译与运行（Windows）

1. 打开 `EyeGazePassword.sln`，选择 `Debug | x64` 或 `Release | x64`，按 `F5`。
2. 命令行等价方式（在仓库根目录执行）：

```bat
msbuild EyeGazePassword.sln -p:Configuration=Release -p:Platform=x64

x64\Release\EyeGazePassword.exe                  :: 摄像头（GUI + 默认开启手机桥 8765）
x64\Release\EyeGazePassword.exe --camera 1       :: 指定摄像头
x64\Release\EyeGazePassword.exe --video data\test.avi --loop
x64\Release\EyeGazePassword.exe --video data\headmove.avi --calibrate --frames 900 --loop
x64\Release\EyeGazePassword.exe --filter kalman  :: 选择防抖滤波 ema / oneeuro / kalman
x64\Release\EyeGazePassword.exe --selftest       :: 无界面跑防抖/网格自检（不启动摄像头）
x64\Release\EyeGazePassword.exe --no-net         :: 关闭手机远程桥
```

命令行参数：

| 参数 | 作用 |
|------|------|
| `--camera N` | 指定摄像头编号；不指定时自动挑选画面不黑的摄像头 |
| `--video 路径` | 播放视频文件（配合 `--loop` 可循环） |
| `--frames N` | 只处理 N 帧后退出（自动化测试用） |
| `--calibrate` | 启动后立即进入 9 点眼 + 5 点头标定 |
| `--loop` | 视频循环播放 |
| `--no-gui` | 不创建窗口、不初始化语音、不弹出画面（GitHub Actions 冒烟测试用） |
| `--filter ema\|oneeuro\|kalman` | 选择防抖滤波器，默认 `oneeuro` |
| `--selftest` | 运行无界面自检：驻留、迟滞、清零、眨眼、标定禁用、网格 YAML 往返、三滤波有界性 |
| `--net PORT` | 指定手机远程桥端口（`0` 表示系统分配）；GUI 默认 8765，`--no-gui` 默认关闭 |
| `--no-net` | 关闭手机远程桥 |

> 启动后控制台会打印 `[NET] phone URL: http://<电脑IP>:8765/`。
> 如果使用视频播放时提示缺少 `opencv_videoio_ffmpeg4140_64.dll`，工程生成后事件已自动从
> OpenCV `bin` 复制该 DLL（以及 `opencv_world*.dll`）到 exe 同级目录。

### 操作按键

| 键 | 作用 |
|----|------|
| `ESC` / `Q` | 退出（标定中 `ESC` 只取消标定） |
| `M` | 切换「视线演示 / 密码输入」模式 |
| `R` | 清空已输入密码 |
| `H` | 切换控制模式：**融合(头+眼)** → 纯眼 → 纯头 |
| `K` | 开始引导式标定：先 **9 点眼标定**（3×3 全格），再 5 点头标定，完成后自动保存 |
| `X` | 清除标定并删除 `data/calibration.yml`，回到自动量程 |
| `C` | 重取零位（有标定时把当前姿态设为标定中心并保存；9 点网格整体平移） |
| `P` | 开关头部「转角项」（若转头方向反了，可先关掉只留平移项） |
| `F` | 循环切换防抖滤波：EMA → One-Euro → Kalman |
| `B` | 开关眨眼确认（驻留进度过半后眨眼立即选中） |
| `V` | 开关语音指导（标定全过程中文优先播报；无中文语音时自动用英文） |

菜单栏 `模式` 中也有对应的 标定 / 清除标定 / 取零位 / 防抖滤波 / 眨眼确认 菜单项。

---

## 一、9 点眼标定 + 5 点头标定（E1）

正式使用前建议按 `K` 做一次完整标定：

1. 坐好、正对屏幕，脸占画面约 1/4~1/3，光线均匀。
2. 按 `K`（或菜单 模式 → 开始眼 9 点/头 5 点引导式标定）。
3. **EYE 1/9 ~ 9/9**：头部保持不动，只用眼睛按九宫格顺序看 **1→2→…→9**：
   - 每个点约 0.5s 准备 + 1.3s 采集，黄色圆点外圈绿色进度环走满即该点完成；
   - 每一步有语音提示（中文优先，无中文语音自动英文；按 `V` 可静音）。
4. **HEAD 1/5 ~ 5/5**：用头部跟随圆点（中心 → 左 → 右 → 上 → 下）。
5. 完成后控制台打印：

```
[CALIB] finished: eye OK, head OK
  eye  center=(...) scale=(...)  [9-point grid, quality=0.xx]
  head center=(...) scale=(...)
[CALIB] saved data/calibration.yml
```

- 眼通道的 9 个点会形成原始眼动空间的 3×3 网格，每帧用 **双线性分片 + 牛顿迭代反解**
  得到归一化视线 `[-1,1]`，比单组 `center/scale` 更能拟合个人眼球运动的非线性。
- 标定结束后自动做**单调性校验 + 采样质量门**（`eyeRms <= 0.80` 且行列单调）；
  若网格扭曲/噪声太大，会自动退回线性 `center/scale` 映射（控制台打印
  `9-point grid rejected ... using linear center/scale`），不会让坏标定把交互带偏。
- 标定结果保存在 `data/calibration.yml`（下次启动自动加载，日志显示 `eyeGrid=on/off`）。
- 标定结束有约 40 帧冷却期，先回到正前方再开始选格。
- 标定中按 `ESC` 取消；按 `X` 清除标定（删除文件）；按 `C` 以当前姿态重取零位。
- 换人/换坐姿/换摄像头建议重新标定，或删除 `data/calibration.yml` 回到自动量程。

调试行说明：

- `rawEye=(x,y)` / `rawHead=(x,y)`：未扣偏置、未量程的原始值；标定时应有明显变化；
- `eye/head/ctl`：眼通道、头通道、融合控制量；`ctl` 长期在 `(-0.15,0.15)` 说明还在待机区；
- `calib=AUTO/EYE/HEAD/EYE+HEAD`：当前标定状态；9 点网格生效时附带 `gridRms=0.xx`；
- `eScale/hScale`：标定量程，太小说明动作幅度不够。

---

## 二、交互防抖（E4）

防抖分两层，统一由 `src/InteractionFilter.*` 管理：

1. **信号层（`GazeSmoother`）**，按 `F` 循环切换：
   - **EMA**：指数滑动平均，最简单，恒定滞后；
   - **One-Euro**（默认）：自适应低通，慢速注视时强平滑压抖动，快速扫视时降低平滑减少滞后；
   - **Kalman**：匀速模型卡尔曼（x/y 各一维），利用速度先验进一步压噪声。
2. **判定层（`DwellSelector`）**：
   - **迟滞阈值**：进入左右/上下列用较大阈值 `0.38`，退出回中列用较小阈值 `0.28`，
     视线停在格子边界时不会来回跳格；
   - **3 帧稳定门**：连续 3 帧落在同一格才开始驻留计时；
   - **驻留选中**：同一格累计约 25 帧（30fps 下约 1 秒）选中，离开该格立即清零；
   - **眨眼确认**：驻留进度过半后眨眼（连续 2~12 帧找不到瞳孔再睁开）立即选中，
     按 `B` 可关闭；
   - **选中冷却**：选中后 8 帧内忽略输入，避免同一次凝视重复触发。

可复现验证：

```bat
x64\Release\EyeGazePassword.exe --selftest
```

自检覆盖：驻留选中、迟滞保持/回中、离开清零、眨眼确认、丢脸清零、标定中禁用、
9 点网格 YAML 往返、三种滤波输出有限且有界。

---

## 三、安卓手机 App（任务 6）

`android/` 是一个完整的 Android Studio 工程（Kotlin + OpenCV 4.14 Maven 依赖），提供两种模式：

### 模式 A：独立运行（手机摄像头）

手机横屏、前置摄像头对准自己：

- JavaCameraView 取帧 → 与桌面端同构的 Kotlin `GazeTracker`（Haar 人脸/人眼、OTSU 瞳孔、
  眼/头双通道融合）→ `DwellSelector`（三档滤波 + 迟滞 + 驻留 + 眨眼）→ 九宫格 + 密码校验；
- 同样支持 **9 点眼 + 5 点头** 引导式标定，结果用 `SharedPreferences + JSON` 保存；
- 底部按钮：演示/密码、开始/取消/清除标定、切换滤波、眨眼开关、取零位、重置密码、切换控制。

### 模式 B：连接电脑（远程模式）

电脑端 GUI 启动时默认开启 HTTP 桥（端口 8765），控制台打印手机可访问的地址，例如：

```
[NET] HTTP bridge listening on port 8765
[NET]   phone URL: http://192.168.1.10:8765/
```

1. 手机和电脑连接**同一个 Wi-Fi**；
2. 手机打开 App，点 **「连接电脑（远程模式）」**，输入控制台打印的地址，点「连接」；
3. 手机页面会显示电脑摄像头实时画面、九宫格高亮、PIN、标定状态，并提供：
   - 切换 演示/密码、重置密码、开始/取消/清除标定、重取零位；
   - 切换滤波、眨眼确认、切换控制模式（融合/眼/头）；
   - 数字键盘 1~9 远程输入密码（需先在密码模式）。
4. 如果打不开：确认 Windows 防火墙允许该程序访问专用网络，或临时关闭防火墙测试；
   也可以先在电脑浏览器打开 `http://127.0.0.1:8765/` 确认桥工作正常。

HTTP 接口（也可供其他手机 App / 脚本调用）：

| 接口 | 说明 |
|------|------|
| `GET /` | 手机端网页（自适应横竖屏） |
| `GET /api/status` | 当前状态 JSON：`face/eyes/pupils/gaze/cell/stable/progress/mode/pin/pw/filter/control/calib...` |
| `GET /api/cmd?c=<cmd>` | 远程指令：`mode`、`reset`、`recenter`、`calib`、`calib_cancel`、`calib_clear`、`filter`、`blink`、`control`、`voice`、`digit1`~`digit9` |
| `GET /frame.jpg` | 最新一帧 JPEG 快照（由主循环按需编码，无请求时零开销） |

> 本机开发环境未安装 JDK/Android SDK，因此 `android/` 工程未在本机生成 APK；
> 请在带有 Android Studio 的电脑上打开 `android/` 目录 Sync 后运行（详见 `android/README.md`）。
> 桌面端的远程网页可直接用手机浏览器访问，不依赖 APK 即可演示。

---

## 目录结构

```
EyeGazePassword/
├── EyeGazePassword.sln / .vcxproj    # VS 工程（自动探测 OpenCV 4.9/4.14 与 VS 2022/2026）
├── src/
│   ├── main.cpp                      # 采集、菜单、九宫格 UI、主循环、按键、--selftest、远程桥接入
│   ├── GazeTracker.h/.cpp            # 人脸+人眼+瞳孔、眼/头双通道、融合、9 点/5 点标定
│   ├── InteractionFilter.h/.cpp      # EMA/One-Euro/Kalman 平滑 + 迟滞/稳定门/驻留/眨眼/冷却
│   ├── NetBridge.h/.cpp              # WinSock HTTP 桥：手机网页、状态 JSON、远程指令、JPEG 帧
│   ├── VoiceGuide.h/.cpp             # Windows SAPI 语音指导（标定步骤播报）
│   └── PasswordGate.h/.cpp           # 密码缓冲与校验
├── android/                          # 安卓工程（Kotlin + OpenCV）：独立模式 + 连接电脑远程模式
│   └── README.md
├── data/
│   ├── haarcascades/                 # Haar 级联 xml（随仓库）
│   ├── calibration.yml               # 9 点/5 点标定结果（首次标定后生成，不提交）
│   ├── test.avi / headmove.avi       # 离线测试视频
├── tools/                            # 离线探针/评分工具（不参与主工程编译）
├── .github/workflows/                # CI 自动评分（未修改）
├── PROJECT_PLAN.md                   # 原项目规划
├── 初学者详细教程.md
├── 眼神密码系统-课设指导书.docx
└── README.md
```

---

## 常见问题

- **打不开摄像头 / 画面全黑**：换 `--camera 1`；不加参数会自动挑不黑的摄像头；
  检查 Windows 设置 → 隐私 → 相机 是否允许桌面应用访问。
- **只有 5 能选中、边缘格够不到**：先按 `K` 做 9 点标定；未标定时先上下左右环视几秒让自动量程收敛。
- **格子边界来回跳**：默认已启用迟滞 + 稳定门；可按 `F` 换 One-Euro/Kalman 对比，
  或在 `InteractionFilter.cpp` 调整 `enter_/exit_`。
- **转头时光标反向**：按 `P` 关掉头部转角项先只用平移项，或检查 `GazeTracker::estimateHead`
  中 `lastPose_` 的负号。
- **标定后打印 failed/kept 或 grid rejected**：动作幅度太小、眼睛短时丢失或采样太抖；
  看调试行 `rawEye/rawHead` 是否有明显变化，调整坐姿/光线后按 `K` 重做。
- **标定没有语音**：看控制台 `[VOICE]` 行与调试行 `voice=ON/OFF`；`English fallback` 表示
  系统没装中文语音自动改用英文；`SAPI unavailable` 表示 SAPI 不可用；也可能按了 `V` 静音。
- **手机连不上电脑**：确认同一 Wi-Fi、控制台打印的 IP 正确、Windows 防火墙已放行；
  先用电脑浏览器访问 `http://127.0.0.1:8765/` 自检；端口冲突可加 `--net 8766`。
- **安卓工程如何编译**：用 Android Studio 打开 `android/`，安装 JDK 17 与 Android SDK Platform 34，
  连接真机后 Run；详见 `android/README.md`。
