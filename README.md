# EyeGazePassword — 眼神密码（C++ 课设 Demo）

基于 OpenCV 的最小可运行框架：**摄像头采集 → 人脸检测 → 人眼检测 → 九宫格视线追踪 → 眼神输入密码**。
故意做得很"糙"，留出大量改进空间，供同学在此基础上扩展（含手机 App 方向）。

## 功能清单（对应任务书）

| # | 任务 | 现状（demo） | 代码位置 |
|---|------|-------------|---------|
| 1 | 摄像头采集视频 | `VideoCapture` 打开摄像头/视频文件，镜像显示 | `src/main.cpp` |
| 2 | 人脸检测 | Haar 级联 `haarcascade_frontalface_alt2.xml` | `src/GazeTracker.cpp` |
| 3 | 人眼检测 | 人脸**上半区域**内用 `haarcascade_eye_tree_eyeglasses.xml` | `src/GazeTracker.cpp` |
| 4 | 视线追踪 + 九宫格 | 瞳孔质心（眼通道）+ 脸框平移/转角（头通道）**融合** → 映射 3×3 格，凝视约 1s 选中；按 `K` 可做 5 点眼 + 5 点头引导式标定 | `src/GazeTracker.cpp` / `main.cpp` |
| 5 | 密码输入 | 模式下用九宫格数字输入 4 位密码（默认 `1234`，保存的是 `data/password.txt` 里的加盐哈希）；满 4 位后按回车或**眨眼**确认；连续错 3 次锁定 30 秒 | `src/PasswordGate.*` / `src/BlinkDetector.h` / `main.cpp` |
| 6 | 扩展手机 App | **未实现**，见 `PROJECT_PLAN.md` 扩展方向 | — |
| + | 眨眼确认（扩展） | 有脸但瞳孔短暂丢失（闭眼）后恢复 = 回车/确认；时长、冷却、开关可在 `data/config.ini` 调整 | `src/BlinkDetector.h` / `main.cpp` |

## 提交你的改进（学生必读：Fork + Pull Request）

本仓库采用 **Fork + Pull Request** 协作方式：你不能直接改主仓库，所有改动必须经教师 Review 后合并。

**提交步骤：**

1. 打开本仓库页面，点右上角 **Fork**，复制一份到你自己的账号；
2. clone 你自己的 fork，新建分支，分支名用 `学号-姓名-改进点`（如 `2024001-张三-kalman`）；
3. 在分支上修改代码，本地确认 `Debug | x64`、`Release | x64` 都能编译通过；
4. push 到你的 fork，回到**你的 fork** 页面按提示 **Compare & pull request**，向原仓库 `main` 发起 PR；
5. PR 标题写清改了什么，正文按模板勾选提交；
6. 提交后 **自动评分机器人** 会在 PR 下评论分数；根据评论里的提示继续改进并 push，分数评论会**自动更新**。

> 只有 PR 里的改动参与评分——把文件直接发给老师或用邮箱传代码一律不算。

### 自动评分规则（每次 push 自动运行）

| 评分项 | 满分 | 判定方式 |
|---|---|---|
| 编译通过 | 30 | GitHub Actions 上 `Release x64` 编译成功 |
| 编译警告 | 10 | 0~5 个警告得满分，之后每个扣 1 分 |
| 冒烟测试 | 30 | `--video data\test.avi --frames 120 --no-gui` 无界面跑通：级联加载成功、处理 ≥10 帧、无 `[ERROR]` |
| 扩展代码 | 20 | `src/`、`tools/` 新增代码行数（120 行满分，按比例给分） |
| 文档 | 10 | 更新 README（+5）+ 新增说明/报告类 Markdown（+5） |

- **排行榜**：根目录 [`SCOREBOARD.md`](SCOREBOARD.md) 每天自动更新，按自动分从高到低排名（也可在 Actions → 排行榜 手动刷新）；
- 自动分只覆盖**客观可测**的部分，建议占总评 **70%**；报告质量、演示、创新性由教师人工评审（30%）；
- 无意义灌水代码刷行数会在人工 Review 时扣分——PR 里每一行改动教师都能逐行看到；
- **学生第一个 PR 需要教师在 Checks 页点一次 "Approve and run"**（GitHub 对外部贡献者的默认保护，每个学生只此一次）；
- **不要修改 `.github/workflows/` 和 `tools/grade.py`**：改动会被评分评论自动标记「分数仅供参考」，并作为重点人工核对对象。

## 环境要求

- Visual Studio 2022/2026（含"使用 C++ 的桌面开发"工作负载）
- OpenCV 4.x（本机默认路径 `D:\opencv\build`，可用环境变量 `OPENCV_DIR` 覆盖）
- 一个 USB 摄像头（没有摄像头可用 `--video 文件` 代替）

## 编译运行

1. 打开 `EyeGazePassword.sln`
2. 选择 `Debug | x64`（或 Release），`F5` 运行
3. 命令行等价方式：

```bat
msbuild EyeGazePassword.sln -p:Configuration=Debug -p:Platform=x64
x64\Debug\EyeGazePassword.exe            :: 打开摄像头 0
x64\Debug\EyeGazePassword.exe --camera 1 :: 摄像头 1
x64\Debug\EyeGazePassword.exe --video data\test.avi
x64\Debug\EyeGazePassword.exe --video data\headmove.avi --calibrate --frames 700 --loop
x64\Debug\EyeGazePassword.exe --set-password 5678   :: 修改密码后退出（写入 data\password.txt）
x64\Debug\EyeGazePassword.exe --config data\config.ini :: 指定配置文件（默认就找 data/config.ini）
```

> `--calibrate`：启动即进入引导式标定；`--frames N`：只处理 N 帧后退出；
> `--loop`：循环播放视频（无摄像头时验证标定流程用）；
> `--no-gui`：不创建窗口、不渲染，只跑算法管线（GitHub Actions 冒烟测试用）；
> `--set-password NEW`：改密码（生成新盐并写回 `data/password.txt`），不需要摄像头；
> `--config PATH`：指定配置文件（默认依次找 `data/config.ini`、`../data/config.ini`、`../../data/config.ini`）。
> 用视频播放时若提示缺少 `opencv_videoio_ffmpeg490_64.dll`，把 OpenCV `bin` 下的该 DLL
> 复制到 exe 同级目录即可。

### 操作按键

| 键 | 作用 |
|----|------|
| `ESC` / `Q` | 退出（标定中 `ESC` 只取消标定） |
| `M` | 切换「视线演示 / 密码输入」模式 |
| `R` | 清空已输入密码 |
| `Enter` | 密码模式下确认（与**眨眼**同一个入口）：校验已输入的 4 位密码；已有结果时清空重输 |
| `Backspace` | 密码模式下删除最后一位 |
| `H` | 切换控制模式：**融合(头+眼)** → 纯眼 → 纯头 |
| `K` | 开始引导式标定：先眼 5 点、再头 5 点，完成后自动保存 |
| `X` | 清除标定并删除 `data/calibration.yml`，回到自动量程 |
| `C` | 重取零位（有标定时把当前姿态设为标定中心并保存） |
| `P` | 开关头部「转角项」（若转头方向反了，可先关掉只留平移项） |
| `[` / `]` | 降低 / 提高视线灵敏度（步进 0.1，范围 0.5~4.0；调试行 `sens=` 显示当前值） |
| `V` | 开关语音指导（标定全过程中文优先播报；无中文语音时自动用英文） |

### 引导式眼/头标定（推荐先做一次）

自动量程只适合快速演示；正式使用建议先按 `K` 做一次 10 点标定：

1. 坐好、正对屏幕，脸占画面约 1/4~1/3，按 `K`（或菜单 模式 → 开始眼/头引导式标定）。
2. 准备阶段结束后，按提示分两阶段跟随目标圆点：
   - **EYE 1/5 ~ 5/5**：头部保持不动，只用眼睛依次看 **中心 → 左 → 右 → 上 → 下**；
   - **HEAD 1/5 ~ 5/5**：眼睛盯住圆点，用**头部**跟随圆点（转头/俯仰）。
   每一步都有语音提示（中文优先，无中文语音时自动英文），按 `V` 可随时静音。
3. 每个点约 0.5s 准备 + 1.3s 采集；圆点外圈的绿色进度环走满即该点完成。
4. 完成后控制台打印 eye/head 的 center/scale，并自动保存到 `data/calibration.yml`；
   下次启动自动加载，屏幕左上角调试行显示 `calib=EYE+HEAD`。
   标定结束有约 1.3s 冷却期，先回到正前方再开始选格，避免残留视线误选。
5. 标定中按 `ESC` 取消；按 `V` 静音；按 `X` 清除标定并删除文件；按 `C` 以当前姿态重取零位。
6. 若控制台打印 `failed/kept`，说明该通道幅度太小或眼睛短时丢失：确认按提示动作、
   光线均匀、脸不要太小，再按 `K` 重做；失败时不会覆盖原有的该通道标定。

调试行说明（标定时重点看）：

- `rawEye=(x,y)` / `rawHead=(x,y)`：未扣偏置、未量程的原始值；标定时应有明显变化；
- `eScale=(x,y)` / `hScale=(x,y)`：本次标定得到的量程；太小说明动作幅度不够；
- `calib=AUTO/EYE/HEAD/EYE+HEAD`：当前使用的标定状态。

标定结果与用户、坐姿、摄像头位置相关；换人或换机器建议重新标定，或删除
`data/calibration.yml` 回到自动量程。

### 窗口菜单（Win32 菜单栏）

| 菜单项 | 作用 |
|--------|------|
| 文件 → 退出 | 关闭程序（等价 ESC） |
| 模式 → 切换 视线/密码 模式 | 等价 `M` 键 |
| 模式 → 重置密码 | 等价 `R` 键 |
| 模式 → 切换控制模式 | 等价 `H` 键（融合 / 纯眼 / 纯头） |
| 模式 → 重置零位/中立位 | 等价 `C` 键 |
| 模式 → 开始眼/头引导式标定 | 等价 `K` 键 |
| 模式 → 清除标定，回到自动量程 | 等价 `X` 键 |
| 帮助 → 语音指导开关 | 等价 `V` 键 |
| 帮助 → 关于 | 显示操作提示 |

菜单在 `src/main.cpp` 顶部 `installMenu()` 中用 Win32 API 创建，并子类化
OpenCV 窗口过程接管 `WM_COMMAND`——扩展菜单项可作为课设的入门练习。

### 界面与玩法

界面为**单栏**：整块是视频画面，3×3 九宫格**半透明覆盖在画面正中央**
（看正前稍偏 = 5，看左上 = 1，方向与屏幕位置一致，所见即所得）。

**控制量 = 头动 + 眼动融合**（默认 `Fused`，`H` 可切换三种模式）：

- **头通道**：脸框中心相对中立位的**平移**（主力，权重 0.7）+ 眼中点相对脸框的**转角**
  （转头方向推断，权重 0.3，`P` 可关）；两项各自做自动量程（有标定时改用标定 center/scale），
  再按 0.7/0.3 合成为头通道；
- **眼通道**：瞳孔暗像素质心相对眼框的偏移，同样自动量程（有标定时改用标定 center/scale）；
- **融合**：`ctl = 0.55 * eye + 0.55 * head`（小角度下世界视线 ≈ 头姿角 + 眼球角），
  所以"平移头部但眼睛仍盯着同一点"时两通道反向抵消，光标不跑；
- 画面上从脸框中心射出三条向量：**绿=眼、橙=头、品红=融合**，`C` 重取中立位后全部归零；
- 调试行依次为：`eyes/pupil` 计数；`eye/head/ctl`；`cell/Ctrl/pose/sens`；
  `rawEye/rawHead + calib` 状态；已标定时再显示 `eScale/hScale`。

1. 启动后坐在屏幕正前方，保证光线均匀、脸占画面约 1/4~1/3；
2. **先上下左右多看几圈"热身"**——眼/头通道各带自动量程（历史极值拉伸到 ±1），
   环视几秒后边缘格子才够得着；`ctl=(x,y)` 长期落在 (-0.15,0.15) 内说明还在待机区。
   **够不到边缘格时按 `]` 提高灵敏度（`sens=` 显示在当前值），按 `[` 降低**；
3. **盯住某个数字约 1 秒**，格子变绿、进度条走满即选中（控制台打印 `[GAZE] looking at N`）；
4. 按 `M` 切到密码模式，依次盯 `1 2 3 4`（演示密码），输对显示 `ACCESS GRANTED`；
5. 视线精度目前很一般——这是故意的，见下方"改进方向"。

> 未指定 `--camera` 时程序会自动挑选画面不黑的摄像头（0 号常是红外/虚拟摄像头）。
> 摄像头启动时控制台会打印每个号的亮度，`<- use` 即最终使用的。

### 眼控输入密码测试步骤（演示用）

> 若已按 `K` 完成引导式标定，可跳过第 1 步“热身”；未标定时才依赖自动量程收敛。

1. **热身**：启动后先上下左右环视几秒，让自动量程生效（看 `gaze=(x,y)` 能到 ±0.4 以上即可）；
   如果边缘格还是够不到，按 `]` 把灵敏度调大（`sens=` 会显示），或按 `K` 做一次标定；
2. **进入密码模式**：按 `M` 键（或菜单 模式 → 切换），底部状态栏变为
   `Mode: PASSWORD`；
3. **校准坐姿**：正视屏幕中央，绿色视线十字应落在画面中心附近；
   如果十字偏得远，先左右微调坐姿/距离（脸占画面 1/4~1/3 最稳）；
4. **逐位注视**：把目光依次移到九宫格数字 **1 → 2 → 3 → 4**，每位盯约 1 秒：
   - 该格变绿、顶部黄色进度条走满；
   - 控制台打印 `[KEY] 1  password=1`，底部 `PIN: *___` 依次增加；
5. **确认**：输满 4 位后状态栏出现 `(Enter / blink to confirm)`：
   - 按 `Enter`，或**眨一下眼**（闭眼约 0.15~0.5 秒再睁开）确认；
   - 正确 → 状态栏 `ACCESS GRANTED`（绿色）；
   - 错误 → `WRONG PASSWORD (1/3)`；连续错 3 次进入锁定，状态栏 `LOCKED Ns`，
     锁定期间输入无效，满 30 秒自动解除（次数/秒数可在 `data/config.ini` 调整）；
6. **输错/改错**：`Backspace` 删除最后一位，`R` 清空重输；
7. **对照键盘路**：密码模式下直接按键盘 `1`~`9` 也能输入（同一入口），
   便于对比"眼神 vs 键盘"两条路径是否都通。

**常见现象**：
- 只有中间 5 有反应、边缘格够不到 → 没热身/自动量程还没收敛，环视几秒再试；
  也可以按 `]` 提高灵敏度（看调试行 `sens=`），或按 `K` 做一次标定；
- 绿色十字在两格之间抖动 → 按 `[` 降低灵敏度，或把 `data/config.ini` 的 `gaze.dead` 调大、坐远一点减少头动；
- 转头时光标**反向**移动 → 转角项符号问题，按 `P` 关掉转角项（只剩平移项，方向必对），
  或把 `GazeTracker.cpp` 里 `lastPose_` 的取负号去掉；
- 十字一直压在最上面一行 → 按 `C` 重新取零位（也可能是真的在往下看）；
- 想对比头/眼各自贡献 → 按 `H` 在 融合/纯眼/纯头 之间切换，看调试行 `ctl=` 的差异；
- 以上都是报告里"标定、防抖"改进项（E1/E4）的素材。

### 密码安全、眨眼确认与运行参数（本次改进）

三项改进的配置都在 `data/config.ini`（首次运行若没有该文件，会自动生成一份带注释的默认文件）。

**1. 密码不再写死在源码里**

- 首次运行若没有 `data/password.txt`，会用默认密码 `1234` 生成一份：
  ```
  salt=<32 位十六进制随机盐>
  hash=<SHA-256(salt + 密码)，64 位十六进制>
  ```
  只保存加盐哈希，不存明文；
- 修改密码：`x64\Debug\EyeGazePassword.exe --set-password 新密码`（重新生成盐并写回文件后退出，不需要摄像头）；
- 连续输错 `password.lockAttempts` 次后锁定 `password.lockSeconds` 秒（默认 3 次 / 30 秒），
  状态栏显示 `LOCKED Ns`，锁定期间拒绝输入，锁满后错误计数清零；
- 输满 4 位后不再自动校验，需要回车或眨眼确认，避免视线误选直接提交；支持 Backspace 退格。
- 忘记密码：删除 `data/password.txt`，下次启动恢复默认 `1234`。

**2. 眨眼确认（闭眼 = 回车）**

- 判定：`faceFound` 且本帧找到的瞳孔数为 0，连续出现 `blink.minClosedFrames` 帧（默认 4），
  随后瞳孔重新出现，并且距上次触发超过 `blink.cooldownMs`（默认 700ms）→ 触发一次确认；
- 连续闭眼超过 `blink.maxClosedFrames`（默认 30 帧）视为长时间闭眼/检测丢失，不触发；
  脸丢失会重置计数；标定中不触发；
- 触发时控制台打印 `[BLINK] blink detected`，画面右上角显示 `BLINK = CONFIRM`，
  密码模式下等价于按 Enter；
- 依赖瞳孔检测，强光/反光/戴眼镜时可能不稳定，可调 `minClosedFrames`；`blink.enabled=false` 可关闭。

**3. 九宫格与交互参数可配置（`data/config.ini`）**

| 配置项 | 默认 | 含义 |
|---|---|---|
| `gaze.dead` | 0.35 | 左右/上下分界，调大更不容易选到边缘格 |
| `gaze.idle` | 0.15 | 中央待机区，两个轴都小于它不算在看格子 |
| `gaze.sensitivity` | 2.0 | 灵敏度倍率：控制量乘以它再判格；越大越容易够到边缘格（运行时按 `[` / `]` 可调） |
| `gaze.dwellFrames` | 25 | 凝视多少帧选中（约 1 秒） |
| `gaze.stableFrames` | 3 | 连续同格多少帧才算稳定 |
| `blink.enabled` | true | 眨眼确认开关 |
| `blink.minClosedFrames` | 4 | 判定眨眼的最少闭眼帧数 |
| `blink.maxClosedFrames` | 30 | 超过则不算眨眼 |
| `blink.cooldownMs` | 700 | 两次眨眼的间隔（毫秒） |
| `password.lockAttempts` | 3 | 连续输错几次锁定 |
| `password.lockSeconds` | 30 | 锁定秒数 |
| `password.file` | data/password.txt | 密码文件路径 |

- 改完配置需重新运行程序；非法值会被忽略（控制台有 `[CFG]` 提示），其余项照常生效；
- 离线自测（不依赖 OpenCV / 摄像头）：运行 `tools\build_selftest.bat` 编译后执行 `tools\selftest.exe`，
  覆盖密码校验/锁定/改密、配置解析、眨眼判定等 23 项断言。

## 目录结构

```
EyeGazePassword/
├── EyeGazePassword.sln          # VS 解决方案
├── EyeGazePassword.vcxproj      # 工程（已配好 OpenCV 头文件/库/DLL）
├── data/haarcascades/           # Haar 级联 xml（从 OpenCV 复制，保证可移植）
├── data/test.avi                # 无摄像头时的测试视频
├── data/headmove.avi            # 真实人脸 + 平移动作的录像（离线回归用）
├── data/calibration.yml         # 引导式标定结果（首次按 K 后生成，可删除）
├── data/config.ini              # 运行参数（九宫格 / 眨眼 / 密码锁定）
├── data/password.txt            # 密码加盐哈希（首次运行自动生成，可删除以恢复默认 1234）
├── .github/
│   ├── workflows/grade.yml       # 自动评分：PR 上编译+冒烟+打分并评论
│   ├── workflows/leaderboard.yml # 每日生成 SCOREBOARD.md 排行榜
│   └── pull_request_template.md  # PR 模板（学生提交时填写）
├── tools/                       # 离线验证 / 评分工具（不参与主工程编译）
│   ├── probe.cpp                #   跑视频/摄像头，导出 eye/head/ctl 时序 CSV + 统计
│   ├── build_probe.bat          #   单独编译 probe（ASCII 脚本，注意 /MDd 要与调试版 OpenCV 一致）
│   ├── grade.py                 #   CI 自动评分脚本（编译/警告/冒烟/扩展/文档）
│   ├── leaderboard.py           #   汇总各 PR 分数 → SCOREBOARD.md
│   ├── make_test_video.py       #   兜底：仓库缺测试视频时生成随机噪声视频
│   ├── selftest.cpp             #   离线自测（密码/配置/眨眼），不依赖 OpenCV
│   └── build_selftest.bat       #   编译 selftest 的脚本
├── src/
│   ├── main.cpp                 # 采集、菜单、九宫格 UI、主循环、按键（含 --no-gui）
│   ├── GazeTracker.h/.cpp       # 人脸 + 眼睛 + 瞳孔 + 眼/头双通道 + 融合 + 引导式标定
│   ├── VoiceGuide.h/.cpp        # Windows SAPI 语音指导（标定步骤播报）
│   ├── PasswordGate.h/.cpp      # 密码输入、加盐 SHA-256 校验、错误锁定
│   ├── AppConfig.h/.cpp         # data/config.ini 读取与默认值
│   └── BlinkDetector.h          # 眨眼判定（闭眼=回车）
├── PROJECT_PLAN.md              # 项目规划 / 评分点 / 扩展方向（含手机 App）
├── SCOREBOARD.md                # 自动评分排行榜（GitHub Actions 每日自动更新）
├── 眼神密码系统-课设指导书.docx  # 学生指导书（任务书+评分+报告要求）
└── README.md
```

## 改进方向（挑 2~3 个做进报告即可）

1. **标定**：已实现 5 点眼 + 5 点头的引导式标定（按 `K`，结果存 `data/calibration.yml`，启动自动加载）；
   进一步可升级为 9 点/16 点网格标定 + 多项式或查表插值，并区分用户与使用距离；
2. **视线算法**：~~头部姿态补偿~~（**已做**：脸框平移 + 眼中点转角的简化头通道，与眼通道融合，
   见 `GazeTracker::estimateHead`）；进一步可改用 dlib 68 点 landmark / MediaPipe FaceMesh
   或 solvePnP 估计 yaw/pitch 精确补偿；
3. **防抖与交互**：~~眨眼确认（闭眼=回车）~~（**已做**：`BlinkDetector.h` + `main.cpp`，阈值在 `data/config.ini`）；
   进一步可做卡尔曼滤波、长凝视取消；
4. **密码安全**：~~密码改存文件 + SHA-256 加盐哈希、支持修改密码、错误次数锁定~~（**已做**：`PasswordGate.*`，
   `--set-password` 改密、连续 3 次错误锁定 30 秒）；
   进一步可做 PBKDF2/Argon2 慢哈希、图形界面改密、密码长度可配；
5. **UI**：Qt/ImGui 重写界面，支持中文、数字键盘鼠标混合输入；
6. **手机 App**（任务 6）：算法核心已与 UI 解耦（`GazeTracker` 只吃 `cv::Mat`），可按 `PROJECT_PLAN.md` 中的思路移植到安卓 NDK / 鸿蒙 / iOS。

## 常见问题

- **打开摄像头失败**：换 `--camera 1`；检查摄像头是否被其他软件占用。
- **画面全黑但程序没报错**：多半是摄像头号不对（笔记本常有红外/虚拟摄像头占 0 号）。不加参数启动会自动挑不黑的；也可手动 `--camera 1`；Windows 设置 → 隐私 → 相机 也要允许桌面应用访问。
- **只有 5 能选中、其他数字没反应**：常见原因是视线控制量太小（融合后的 `ctl` 达不到 `dead`）。按 `]` 提高灵敏度（`sens=` 会增加，够了就停），或按 `K` 做一次标定；按 `H` 切到纯眼/纯头对比哪条通道更强；确认 `ctl=(x,y)` 能超过 `±0.35 / sens`。
- **转头时光标朝反方向走**：转角项符号问题，按 `P` 关掉转角项先只用平移项，或去掉 `GazeTracker.cpp` 里 `lastPose_ = -(rel - poseBias_)` 的负号。
- **光标慢慢漂、坐姿一变就不准**：按 `C` 重新取中立位/零位（脸位置、眼中点结构偏置、瞳孔零位一起重取）。
- **找不到级联 xml**：把 `data\haarcascades` 拷到 exe 同级目录，或设置 `OPENCV_DIR=D:\opencv\build`。
- **链接错误 LNK2019 opencv_world…**：确认工程是 **x64**，且 `D:\opencv\build\x64\vc16\lib` 下有对应 `.lib`（改 `vc15`/`vc16` 视你的 OpenCV 而定）。
- **工具集不匹配**：VS 版本不同可在工程属性 → 常规 → 平台工具集中"重定向解决方案"。
- **按 K 标定后打印 failed/kept**：该通道动作幅度太小或眼睛/脸短时丢失。
  看调试行 `rawEye/rawHead` 是否有明显变化、`eScale/hScale` 是否太小；按提示重做。
- **想恢复自动量程/换人使用**：按 `X` 清除标定（会删除 `data/calibration.yml`），
  或直接删除该文件后重启。
- **标定时没有声音**：看控制台 `[VOICE]` 行和调试行 `voice=ON/OFF`。
  `English fallback` 表示系统没装中文语音、自动改用英文；`SAPI unavailable` 表示
  SAPI 初始化失败；也可能是按了 `V` 静音。Windows 语音/音频设备正常即可播报。
- **密码输满 4 位后一直没反应**：需要再按回车或眨一下眼确认；状态栏会提示 `(Enter / blink to confirm)`。
- **眨眼没反应**：看控制台是否有 `[BLINK]` 行、调试行 `pupil=` 是否为 0；确认 `data/config.ini` 中
  `blink.enabled=true`，可把 `blink.minClosedFrames` 调到 3，`blink.cooldownMs` 调小后重试。
- **密码错 3 次被锁**：等状态栏 `LOCKED Ns` 走完（默认 30 秒，可在 `data/config.ini` 改）；
  忘记密码可删除 `data/password.txt`，恢复默认 `1234`。
