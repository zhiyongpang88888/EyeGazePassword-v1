# EyeGazePassword Android（Kotlin + OpenCV）

桌面端项目的安卓版本，提供两种使用方式：

1. **独立模式**：手机前置摄像头取帧，在手机本地完成人脸/人眼检测、视线估计、9 点标定、
   防抖、九宫格选择与密码校验（与桌面端同一套公式与流程）；
2. **远程模式**：手机连接电脑端 `EyeGazePassword.exe` 的 HTTP 桥，实时查看电脑摄像头画面、
   九宫格与 PIN，并远程点击所有控制按钮 / 数字键盘（桌面端默认监听 8765 端口）。

## 选型

- 语言：Kotlin（全部使用 OpenCV Java API，不引入 NDK/CMake，便于逐行讲解算法）；
- 依赖：`org.opencv:opencv:4.14.0`（OpenCV 官方 Maven 包，与桌面端 4.14 同版本）；
- Haar 模型：直接复用仓库 `data/haarcascades` 下的同一套 xml（已放入 `assets/haarcascades/`）；
- 远程模式：`RemoteActivity` 用系统 `WebView` 加载电脑端 `NetBridge` 提供的手机网页，
  协议只跑 HTTP，不需要在安卓端重复实现一套网络代码。

## 功能

| 功能 | 实现 |
|------|------|
| 摄像头预览 | OpenCV `JavaCameraView`（前置、横屏、镜像） |
| 人脸检测 | `CascadeClassifier` + `haarcascade_frontalface_alt2.xml` |
| 人眼检测 | 人脸上半区 + `haarcascade_eye_tree_eyeglasses.xml` |
| 瞳孔 | 眼框内高斯模糊 + OTSU 反转 + 形态学开运算 + 质心 |
| 眼通道 | 瞳孔相对眼框中心偏移（与桌面同一公式） |
| 头通道 | 脸框平移 0.7 + 眼中点相对脸框转角 0.3 |
| 融合 | `ctl = 0.55*eye + 0.55*head` |
| **9 点视线标定** | 3×3 全格采集 → 双线性反查表 + 单调性/质量校验，坏网格自动退回线性映射；随后 5 点头标定 |
| **交互防抖** | EMA / One-Euro / Kalman 三选一 + 迟滞 + 3 帧稳定门 + 驻留 + 眨眼确认 + 选中冷却 |
| 控制模式 | 融合 / 仅眼睛 / 仅头部（底部按钮切换） |
| 远程模式 | 连接电脑端 HTTP 桥：实时画面、九宫格、PIN、标定/模式/滤波/数字键盘 |
| 密码 | 4 位，演示密码 `1234` |

标定结果用 `SharedPreferences + JSON` 持久化，下次启动自动加载。

## 运行要求

- Android Studio（推荐 Ladybug/2024.2 或更新）
- JDK 17（Android Studio 自带）
- Android SDK Platform **34**（`compileSdk = 34`；没装可在 SDK Manager 里安装，
  或把 `app/build.gradle.kts` 的 `compileSdk/targetSdk` 改成本机已有版本）
- **真机**（模拟器没有真实摄像头，独立模式取不到画面；远程模式可用模拟器 + 电脑）

## 打开与运行

```bash
# 方式 A：Android Studio 打开 android/ 目录，等待 Gradle Sync，然后 Run
# 方式 B：命令行（需要本机有 JDK 17）
cd android
./gradlew :app:assembleDebug          # Windows: gradlew.bat :app:assembleDebug
./gradlew :app:installDebug           # 连真机后安装
```

Gradle wrapper 已随工程提供（Gradle 8.7）。第一次构建会从网络下载 Gradle 发行版和
OpenCV AAR，请保持网络可用。

> 本机（开发/打包环境）未安装 JDK 与 Android SDK，`android/` 工程未在本机实际编译生成 APK；
> 代码按 OpenCV 4.14 Android API 编写，需在 Android Studio 首次 Sync 验证。
> 如果离线演示不便安装 APK，可直接用手机浏览器访问电脑端的 `http://<电脑IP>:8765/`，
> 页面功能与 App 的远程模式一致。

## 使用方式

### A. 独立模式（手机摄像头）

1. 手机横屏、前置摄像头对准自己，脸占画面约 1/4~1/3；
2. 点 **开始标定**：先看 9 个格子（**头部不动，只用眼睛**，按 1→2→…→9 顺序），
   再用**头部**跟随 5 个点；每个点有黄色圆点和绿色进度环；
3. 标定完成状态栏显示 `calib 9PT`（若退回线性则显示 `LINEAR`）；
4. 默认演示模式：注视某格约 1 秒（顶部黄色进度条走满）即选中；**驻留过半后眨眼**可提前确认；
5. 点 **演示/密码** 切到密码模式，依次注视 `1 2 3 4`，状态栏显示 `ACCESS GRANTED`；
   输错显示 `WRONG PASSWORD`，点 **重置密码** 后可重输；
6. **切换滤波** 循环 EMA / One-Euro / Kalman；**眨眼开关** 控制眨眼确认；**取零位** 重置中立位；
   **切换控制** 循环 融合 / 仅眼睛 / 仅头部。

### B. 远程模式（连接电脑）

1. 电脑端以 GUI 方式启动 `EyeGazePassword.exe`（默认开启 8765 端口；
   也可 `--net 8766` 指定端口），控制台会打印：

   ```
   [NET] HTTP bridge listening on port 8765
   [NET]   phone URL: http://192.168.1.10:8765/
   ```

2. 手机与电脑连接同一 Wi-Fi，确认 Windows 防火墙允许该程序访问专用网络；
3. 手机打开 App，点 **「连接电脑（远程模式）」**，输入上方地址，点「连接」；
4. 远程页面显示：实时画面、九宫格高亮与进度、PIN、标定状态，并提供按钮：
   切换 演示/密码、重置密码、开始/取消/清除标定、重取零位、切换滤波、眨眼确认、
   切换控制、数字键盘 1~9；
5. 若电脑端端口被占用，加 `--net 8766` 启动并在手机端输入新端口；
   也可先用手机浏览器访问同一地址验证网络连通性。

## 目录结构

```
android/
├── gradlew / gradlew.bat / gradle/wrapper/     # Gradle 8.7 wrapper
├── settings.gradle.kts
├── build.gradle.kts
├── gradle.properties
├── app/
│   ├── build.gradle.kts                        # OpenCV Maven 依赖
│   ├── proguard-rules.pro
│   └── src/main/
│       ├── AndroidManifest.xml                 # CAMERA/INTERNET 权限、横屏、明文 LAN
│       ├── assets/haarcascades/*.xml           # 与桌面端同一套 Haar 模型
│       ├── res/values/strings.xml
│       └── java/com/example/eyegazepassword/
│           ├── MainActivity.kt                 # 独立模式：JavaCameraView + 九宫格 + 控制栏
│           ├── RemoteActivity.kt               # 远程模式：WebView 打开电脑端手机页面
│           ├── GazeTracker.kt                  # 眼/头通道、融合、9 点标定
│           ├── GazeTypes.kt                    # TrackResult / CalibData
│           ├── InteractionFilter.kt            # EMA/One-Euro/Kalman + 迟滞/眨眼
│           ├── CalibrationStore.kt             # SharedPreferences 持久化
│           └── PasswordGate.kt                 # 密码缓冲与校验
```

## 与桌面端的一致性

| 模块 | 桌面端（C++） | Android（Kotlin） |
|------|---------------|-------------------|
| 人脸/眼检测 | Haar 级联 | 同一套 Haar xml（OpenCV Java API） |
| 瞳孔 | OTSU + 质心 | 同公式 |
| 眼通道 | `(pupil - eyeCenter) / halfSize` | 同公式 |
| 头通道 | 平移 0.7 + 转角 0.3 | 同公式 |
| 融合 | 0.55·eye + 0.55·head | 同公式 |
| 自动量程 | 历史极值 ×0.9995 | 同公式 |
| 9 点标定 | 双线性反查 + 单调性/质量门 | 同公式 |
| 防抖 | EMA/One-Euro/Kalman + 迟滞 + 眨眼 | 同公式 |
| 密码 | `1234` | `1234` |
| 远程协议 | NetBridge HTTP 桥 | WebView 直接消费同一页面/JSON |

## 已知限制

- 本机开发环境没有 JDK/Android SDK，本工程尚未在本机实际编译 APK，需在 Android Studio 中首次 Sync；
- 前置摄像头索引按常见机型设为 `1`；少数机型可能不同，可在 `MainActivity` 里改
  `cameraView.setCameraIndex(0/1)`；
- 为降低负载，接口只在相机帧回调里做处理；如需 60fps 可考虑隔帧或降分辨率；
- 演示密码仍为明文 `1234`；密码安全（E5）不在本次三项功能范围内。
