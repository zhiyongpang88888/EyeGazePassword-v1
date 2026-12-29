#include "palmprint/ui/main_window.h"

#include "palmprint/core/app_paths.h"
#include "palmprint/core/image_loader.h"
#include "palmprint/landmark/opencv_dnn_hand_landmark_backend.h"
#include "palmprint/landmark/temporal_landmark_filter.h"
#include "palmprint/landmark/visualization.h"
#include "palmprint/roi/palm_roi_extractor.h"

#include <QCloseEvent>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QEventLoop>
#include <QFont>
#include <QFrame>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QSqlDatabase>
#include <QStatusBar>
#include <QVBoxLayout>
#include <QWidget>
#include <QtGlobal>

#include <opencv2/core/version.hpp>

#include <algorithm>
#include <vector>

namespace palmprint::ui {

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      temporalLandmarkOptions_(landmark::TemporalLandmarkFilter::loadOptions(
          core::AppPaths::defaultConfigPath())),
      qualityOptions_(quality::PalmQualityEvaluator::loadOptions(
          core::AppPaths::defaultConfigPath())),
      landmarkBackend_(std::make_unique<landmark::OpenCvDnnHandLandmarkBackend>(
          landmark::OpenCvDnnHandLandmarkOptions{
              core::AppPaths::palmDetectorModelPath(),
              core::AppPaths::handLandmarkModelPath(),
              0.5F,
              0.5F})),
      featurePipeline_(service::RoiFeaturePipeline::loadOptions(
          core::AppPaths::defaultConfigPath())) {
    buildUi();
    loadImportHistory();
    initializeDatabase();
    updateCaptureControls();
}

MainWindow::~MainWindow() {
    cameraCapture_.stopCapture();
}

void MainWindow::buildUi() {
    setWindowTitle(QStringLiteral("掌纹识别系统 v0.10.0"));
    resize(1500, 1080);
    setMinimumSize(980, 700);

    auto* centralWidget = new QWidget(this);
    auto* rootLayout = new QVBoxLayout(centralWidget);
    rootLayout->setContentsMargins(20, 16, 20, 16);
    rootLayout->setSpacing(10);

    auto* titleLabel = new QLabel(QStringLiteral("掌纹识别系统 v0.10.0"), centralWidget);
    QFont titleFont = titleLabel->font();
    titleFont.setPointSize(18);
    titleFont.setBold(true);
    titleLabel->setFont(titleFont);

    environmentLabel_ = new QLabel(
        QStringLiteral("环境状态：Qt %1（运行时）  |  OpenCV %2  |  SQLite 驱动 %3")
            .arg(QString::fromLatin1(qVersion()),
                 QString::fromLatin1(CV_VERSION),
                 QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))
                     ? QStringLiteral("可用")
                     : QStringLiteral("不可用")),
        centralWidget);
    if (featurePipeline_.options().mode == feature::FeatureMode::TraditionalOnly) {
        environmentLabel_->setText(
            environmentLabel_->text() +
            QStringLiteral("\n交付模式：traditional-only（LBP / Gabor / HOG）。"
                           "深度识别未交付：无合法权重和真实校准，界面不提供启用入口。"));
    } else {
        const auto& deepStatus = featurePipeline_.deepStatus();
        const auto& lifecycle = featurePipeline_.modelLifecycleStatus();
        const auto& calibration = featurePipeline_.calibrationStatus();
        environmentLabel_->setText(
            environmentLabel_->text() +
            QStringLiteral("\n高级本地配置：%1 | 深度后端：%2 | 生命周期：%3 | 状态：%4 | 校准：%5")
                .arg(feature::featureModeDisplayName(featurePipeline_.options().mode),
                     deepStatus.backendName,
                     feature::modelLifecycleStateKey(lifecycle.state),
                     deepStatus.ready ? QStringLiteral("就绪")
                                      : QStringLiteral("未就绪：%1").arg(deepStatus.errorMessage),
                     calibration.message));
    }
    environmentLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    const QString configPath = core::AppPaths::defaultConfigPath();
    configurationReady_ = QFileInfo(configPath).isFile() && QFileInfo(configPath).isReadable();
    const QStringList requiredFiles = {configPath, core::AppPaths::palmDetectorModelPath(),
                                       core::AppPaths::handLandmarkModelPath()};
    QStringList missingFiles;
    for (const QString& path : requiredFiles) {
        const QFileInfo file(path);
        if (!file.isFile() || !file.isReadable()) {
            missingFiles << QDir::toNativeSeparators(path);
        }
    }
    landmarkAssetsReady_ = missingFiles.isEmpty();
    auto* dependencyLabel = new QLabel(centralWidget);
    dependencyLabel->setObjectName(QStringLiteral("startupDependencyStatusLabel"));
    dependencyLabel->setWordWrap(true);
    dependencyLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dependencyLabel->setText(
        landmarkAssetsReady_
            ? QStringLiteral("启动检查：配置、掌部检测模型和 21 点模型均可读。")
            : QStringLiteral("启动检查失败：下列必需文件不可读，关键点/ROI 操作已禁用：\n%1")
                  .arg(missingFiles.join(QLatin1Char('\n'))));
    dependencyLabel->setStyleSheet(
        landmarkAssetsReady_
            ? QStringLiteral("QLabel { color: #16863a; font-weight: 600; }")
            : QStringLiteral("QLabel { color: #b42318; font-weight: 600; }"));

    databaseStatusLabel_ = new QLabel(centralWidget);
    databaseStatusLabel_->setObjectName(QStringLiteral("databaseStatus"));
    databasePathLabel_ = new QLabel(centralWidget);
    databasePathLabel_->setWordWrap(true);
    databasePathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* controlsLayout = new QHBoxLayout;
    openImageButton_ = new QPushButton(QStringLiteral("打开图片"), centralWidget);
    openImageButton_->setMinimumHeight(36);
    openImageButton_->setToolTip(QStringLiteral("选择 JPG、PNG、BMP、TIFF 或 WebP 图片"));

    auto* cameraIndexLabel = new QLabel(QStringLiteral("摄像头："), centralWidget);
    cameraIndexSpinBox_ = new QSpinBox(centralWidget);
    cameraIndexSpinBox_->setRange(0, 9);
    cameraIndexSpinBox_->setValue(0);
    cameraIndexSpinBox_->setToolTip(QStringLiteral("摄像头设备索引，通常内置摄像头为 0"));

    startCameraButton_ = new QPushButton(QStringLiteral("启动摄像头"), centralWidget);
    stopCameraButton_ = new QPushButton(QStringLiteral("停止摄像头"), centralWidget);
    useBestFrameButton_ = new QPushButton(QStringLiteral("使用最佳帧"), centralWidget);
    analyzeButton_ = new QPushButton(QStringLiteral("检测关键点与 ROI"), centralWidget);
    mirroredInputCheckBox_ = new QCheckBox(
        QStringLiteral("输入为镜像（自拍/前置相机）"), centralWidget);
    mirroredInputCheckBox_->setObjectName(QStringLiteral("mirroredInputCheckBox"));
    mirroredInputCheckBox_->setToolTip(QStringLiteral(
        "若本人使用左手，但画面检测为右手（或相反），图片可能已被水平镜像。"
        "勾选后请重新检测；此选项不会放宽质量门控或注册保护。"));

    for (QPushButton* button :
         {startCameraButton_, stopCameraButton_, useBestFrameButton_, analyzeButton_}) {
        button->setMinimumHeight(36);
    }

    controlsLayout->addWidget(openImageButton_);
    controlsLayout->addWidget(mirroredInputCheckBox_);
    controlsLayout->addSpacing(12);
    controlsLayout->addWidget(cameraIndexLabel);
    controlsLayout->addWidget(cameraIndexSpinBox_);
    controlsLayout->addWidget(startCameraButton_);
    controlsLayout->addWidget(stopCameraButton_);
    controlsLayout->addWidget(useBestFrameButton_);
    controlsLayout->addWidget(analyzeButton_);
    controlsLayout->addStretch(1);

    captureStatusLabel_ = new QLabel(QStringLiteral("采集状态：未启动摄像头"), centralWidget);
    qualityLabel_ = new QLabel(
        QStringLiteral("PQ1.1 质量：等待图像；实时预览先显示清晰度/亮度，检测后检查掌纹证据、展开姿态和完整六项质量。"), centralWidget);
    qualityLabel_->setWordWrap(true);
    qualityLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    landmarkStatusLabel_ = new QLabel(
        QStringLiteral("关键点与 ROI：等待选择图片或最佳帧。"), centralWidget);
    landmarkStatusLabel_->setWordWrap(true);
    landmarkStatusLabel_->setObjectName(QStringLiteral("landmarkStatus"));
    imageInfoLabel_ = new QLabel(QStringLiteral("尚未加载图片。"), centralWidget);
    imageInfoLabel_->setWordWrap(true);
    imageInfoLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    imageLabel_ = new QLabel(centralWidget);
    imageLabel_->setAlignment(Qt::AlignCenter);
    imageLabel_->setMinimumSize(420, 300);
    imageLabel_->setText(QStringLiteral("图片 / 摄像头预览区域"));
    imageLabel_->setStyleSheet(
        QStringLiteral("QLabel { background: #20242a; color: #aeb7c2; "
                       "border: 1px solid #4c5663; padding: 8px; }"));

    auto* scrollArea = new QScrollArea(centralWidget);
    scrollArea->setWidget(imageLabel_);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);

    auto* historyGroup = new QGroupBox(QStringLiteral("最近导入"), centralWidget);
    auto* historyLayout = new QVBoxLayout(historyGroup);
    auto* historyHint = new QLabel(QStringLiteral("双击路径可重新加载，最多保留 10 项。"), historyGroup);
    historyHint->setWordWrap(true);
    importHistoryList_ = new QListWidget(historyGroup);
    importHistoryList_->setObjectName(QStringLiteral("importHistoryList"));
    importHistoryList_->setMinimumWidth(260);
    auto* clearImportHistoryButton = new QPushButton(QStringLiteral("清除最近导入路径"), historyGroup);
    clearImportHistoryButton->setObjectName(QStringLiteral("clearImportHistoryButton"));
    clearImportHistoryButton->setToolTip(
        QStringLiteral("仅清除本机设置中的路径记录，不删除原图片。"));
    auto* demo = new QPushButton(QStringLiteral("检测示例左掌（非镜像）"), historyGroup);
    demo->setObjectName(QStringLiteral("demoPalmButton"));
    demo->setToolTip(QStringLiteral("使用公开样图 01，关闭镜像并检测。不会自动注册或保存路径。"));
    connect(demo, &QPushButton::clicked, this, [this]() {
        if (cameraCapture_.isRunning()) return;
        const auto file = QDir(core::AppPaths::assetsRoot()).filePath(
            QStringLiteral("samples/01_clear_left_palm.jpg"));
        mirroredInputCheckBox_->setChecked(false);
        if (loadImagePath(file, false)) analyzeCurrentImage();
    });
    historyLayout->addWidget(demo);
    historyLayout->addWidget(historyHint);
    historyLayout->addWidget(importHistoryList_, 1);
    historyLayout->addWidget(clearImportHistoryButton);

    auto* roiGroup = new QGroupBox(QStringLiteral("256 × 256 归一化掌心 ROI"), centralWidget);
    auto* roiLayout = new QVBoxLayout(roiGroup);
    roiLabel_ = new QLabel(QStringLiteral("等待关键点检测"), roiGroup);
    roiLabel_->setAlignment(Qt::AlignCenter);
    roiLabel_->setMinimumSize(256, 256);
    roiLabel_->setStyleSheet(
        QStringLiteral("QLabel { background: #20242a; color: #aeb7c2; "
                       "border: 1px solid #4c5663; padding: 4px; }"));
    roiLayout->addWidget(roiLabel_);

    auto* sideLayout = new QVBoxLayout;
    sideLayout->addWidget(roiGroup, 0);
    sideLayout->addWidget(historyGroup, 1);

    auto* contentLayout = new QHBoxLayout;
    contentLayout->addWidget(scrollArea, 1);
    contentLayout->addLayout(sideLayout, 0);

    auto* matchGroup = new QGroupBox(QStringLiteral("v0.10.0 两 ROI 传统特征匹配"), centralWidget);
    auto* matchLayout = new QHBoxLayout(matchGroup);
    auto makeMatchPanel = [matchGroup](const QString& title,
                                       QLabel*& imageLabel,
                                       QLabel*& statusLabel) {
        auto* panel = new QVBoxLayout;
        auto* titleLabel = new QLabel(title, matchGroup);
        QFont font = titleLabel->font();
        font.setBold(true);
        titleLabel->setFont(font);
        imageLabel = new QLabel(QStringLiteral("尚未选择"), matchGroup);
        imageLabel->setAlignment(Qt::AlignCenter);
        imageLabel->setFixedSize(180, 180);
        imageLabel->setStyleSheet(
            QStringLiteral("QLabel { background: #20242a; color: #aeb7c2; "
                           "border: 1px solid #4c5663; padding: 4px; }"));
        statusLabel = new QLabel(QStringLiteral("等待 ROI"), matchGroup);
        statusLabel->setWordWrap(true);
        panel->addWidget(titleLabel);
        panel->addWidget(imageLabel);
        panel->addWidget(statusLabel);
        return panel;
    };
    auto* panelA = makeMatchPanel(QStringLiteral("ROI A"),
                                  matchRoiALabel_, matchRoiAStatusLabel_);
    auto* panelB = makeMatchPanel(QStringLiteral("ROI B"),
                                  matchRoiBLabel_, matchRoiBStatusLabel_);
    auto* selectImageAButton = new QPushButton(QStringLiteral("选择手掌图片 A"), matchGroup);
    auto* selectRoiAButton = new QPushButton(QStringLiteral("选择 ROI 文件 A"), matchGroup);
    useCurrentRoiAButton_ = new QPushButton(QStringLiteral("当前 ROI → A"), matchGroup);
    panelA->addWidget(selectImageAButton);
    panelA->addWidget(selectRoiAButton);
    panelA->addWidget(useCurrentRoiAButton_);
    auto* selectImageBButton = new QPushButton(QStringLiteral("选择手掌图片 B"), matchGroup);
    auto* selectRoiBButton = new QPushButton(QStringLiteral("选择 ROI 文件 B"), matchGroup);
    useCurrentRoiBButton_ = new QPushButton(QStringLiteral("当前 ROI → B"), matchGroup);
    panelB->addWidget(selectImageBButton);
    panelB->addWidget(selectRoiBButton);
    panelB->addWidget(useCurrentRoiBButton_);

    auto* resultLayout = new QVBoxLayout;
    runMatchButton_ = new QPushButton(QStringLiteral("开始 LBP / Gabor / HOG 匹配"), matchGroup);
    runMatchButton_->setMinimumHeight(36);
    matchResultEdit_ = new QPlainTextEdit(matchGroup);
    matchResultEdit_->setReadOnly(true);
    matchResultEdit_->setMinimumWidth(560);
    matchResultEdit_->setPlainText(QStringLiteral(
        "选择两张手掌图片自动提取 ROI，或直接选择/复用两个 ROI。\n"
        "结果将显示各特征距离、归一化分数、融合前后结果与耗时。"));
    resultLayout->addWidget(runMatchButton_);
    resultLayout->addWidget(matchResultEdit_, 1);
    matchLayout->addLayout(panelA);
    matchLayout->addLayout(panelB);
    matchLayout->addLayout(resultLayout, 1);

    auto* identityGroup = new QGroupBox(
        QStringLiteral("v0.10.0 PQ1.1、PPF1/PPF2、多模板、1:1、1:N 与未知拒绝"), centralWidget);
    auto* identityLayout = new QHBoxLayout(identityGroup);
    auto* userLayout = new QFormLayout;
    userSearchEdit_ = new QLineEdit(identityGroup);
    userSearchEdit_->setPlaceholderText(QStringLiteral("姓名或外部编号"));
    auto* searchButton = new QPushButton(QStringLiteral("查询 / 刷新"), identityGroup);
    auto* searchRow = new QHBoxLayout;
    searchRow->addWidget(userSearchEdit_, 1);
    searchRow->addWidget(searchButton);
    userComboBox_ = new QComboBox(identityGroup);
    userNameEdit_ = new QLineEdit(identityGroup);
    userNameEdit_->setObjectName(QStringLiteral("userNameEdit"));
    userExternalIdEdit_ = new QLineEdit(identityGroup);
    userExternalIdEdit_->setObjectName(QStringLiteral("userExternalIdEdit"));
    userExternalIdEdit_->setPlaceholderText(QStringLiteral("可选；必须唯一"));
    auto* userButtons = new QHBoxLayout;
    auto* addUserButton = new QPushButton(QStringLiteral("新增"), identityGroup);
    addUserButton->setObjectName(QStringLiteral("addUserButton"));
    auto* updateUserButton = new QPushButton(QStringLiteral("保存编辑"), identityGroup);
    auto* deleteUserButton = new QPushButton(QStringLiteral("删除…"), identityGroup);
    userButtons->addWidget(addUserButton);
    userButtons->addWidget(updateUserButton);
    userButtons->addWidget(deleteUserButton);
    userLayout->addRow(QStringLiteral("查询："), searchRow);
    userLayout->addRow(QStringLiteral("声明用户："), userComboBox_);
    userLayout->addRow(QStringLiteral("姓名："), userNameEdit_);
    userLayout->addRow(QStringLiteral("外部编号："), userExternalIdEdit_);
    userLayout->addRow(QStringLiteral("用户操作："), userButtons);

    auto* operationLayout = new QFormLayout;
    handSideComboBox_ = new QComboBox(identityGroup);
    handSideComboBox_->addItem(QStringLiteral("左手"), QStringLiteral("left"));
    handSideComboBox_->addItem(QStringLiteral("右手"), QStringLiteral("right"));
    captureSessionEdit_ = new QLineEdit(identityGroup);
    captureSessionEdit_->setObjectName(QStringLiteral("captureSessionEdit"));
    captureSessionEdit_->setPlaceholderText(QStringLiteral("必填，例如 session-1"));
    templateSummaryLabel_ = new QLabel(QStringLiteral("模板：等待选择用户"), identityGroup);
    templateSummaryLabel_->setWordWrap(true);
    templateComboBox_ = new QComboBox(identityGroup);
    deactivateTemplateButton_ = new QPushButton(QStringLiteral("停用模板…"), identityGroup);
    reactivateTemplateButton_ = new QPushButton(QStringLiteral("恢复模板"), identityGroup);
    auto* templateButtons = new QHBoxLayout;
    templateButtons->addWidget(deactivateTemplateButton_);
    templateButtons->addWidget(reactivateTemplateButton_);
    registerTemplateButton_ = new QPushButton(QStringLiteral("注册当前 ROI 为独立模板"), identityGroup);
    registerTemplateButton_->setObjectName(QStringLiteral("registerTemplateButton"));
    verifyButton_ = new QPushButton(QStringLiteral("以当前 ROI 做 1:1 验证"), identityGroup);
    verifyButton_->setObjectName(QStringLiteral("verifyButton"));
    identifyButton_ = new QPushButton(QStringLiteral("以当前 ROI 做 1:N 识别"), identityGroup);
    identifyButton_->setObjectName(QStringLiteral("identifyButton"));
    operationLayout->addRow(QStringLiteral("手别："), handSideComboBox_);
    operationLayout->addRow(QStringLiteral("采集 session（注册必填）："), captureSessionEdit_);
    operationLayout->addRow(templateSummaryLabel_);
    operationLayout->addRow(QStringLiteral("当前手模板："), templateComboBox_);
    operationLayout->addRow(QStringLiteral("模板状态："), templateButtons);
    operationLayout->addRow(registerTemplateButton_);
    operationLayout->addRow(verifyButton_);
    operationLayout->addRow(identifyButton_);

    auto* identityResultLayout = new QVBoxLayout;
    identityResultEdit_ = new QPlainTextEdit(identityGroup);
    identityResultEdit_->setObjectName(QStringLiteral("identityResultEdit"));
    identityResultEdit_->setReadOnly(true);
    identityResultEdit_->setMinimumWidth(430);
    identityResultEdit_->setPlainText(QStringLiteral(
        "先选择用户和手别，并从上方 21 点流程取得当前 ROI。\n"
        "注册质量、1:1/1:N 阈值均为工程默认值，不是安全认证标准。\n"
        "1:N 会严格按当前手别搜索，显示 Top-1/Top-3，并在低分时返回未知用户。"));
    auto* historyHeader = new QHBoxLayout;
    auto* historyLabel = new QLabel(QStringLiteral("最近验证历史"), identityGroup);
    auto* refreshHistoryButton = new QPushButton(QStringLiteral("刷新历史"), identityGroup);
    historyHeader->addWidget(historyLabel);
    historyHeader->addStretch(1);
    historyHeader->addWidget(refreshHistoryButton);
    recognitionHistoryEdit_ = new QPlainTextEdit(identityGroup);
    recognitionHistoryEdit_->setObjectName(QStringLiteral("recognitionHistoryEdit"));
    recognitionHistoryEdit_->setReadOnly(true);
    recognitionHistoryEdit_->setMaximumHeight(130);
    identityResultLayout->addWidget(identityResultEdit_, 1);
    identityResultLayout->addLayout(historyHeader);
    identityResultLayout->addWidget(recognitionHistoryEdit_);
    identityLayout->addLayout(userLayout);
    identityLayout->addLayout(operationLayout);
    identityLayout->addLayout(identityResultLayout, 1);

    rootLayout->addWidget(titleLabel);
    rootLayout->addWidget(environmentLabel_);
    rootLayout->addWidget(dependencyLabel);
    rootLayout->addWidget(databaseStatusLabel_);
    rootLayout->addWidget(databasePathLabel_);
    rootLayout->addLayout(controlsLayout);
    rootLayout->addWidget(captureStatusLabel_);
    rootLayout->addWidget(qualityLabel_);
    rootLayout->addWidget(landmarkStatusLabel_);
    rootLayout->addWidget(imageInfoLabel_);
    rootLayout->addLayout(contentLayout, 1);
    rootLayout->addWidget(matchGroup, 0);
    rootLayout->addWidget(identityGroup, 0);

    auto* pageScrollArea = new QScrollArea(this);
    pageScrollArea->setObjectName(QStringLiteral("mainPageScrollArea"));
    pageScrollArea->setWidgetResizable(true);
    pageScrollArea->setFrameShape(QFrame::NoFrame);
    pageScrollArea->setWidget(centralWidget);
    setCentralWidget(pageScrollArea);
    statusBar()->showMessage(QStringLiteral("系统已启动。"));

    connect(openImageButton_, &QPushButton::clicked, this, [this]() { openImage(); });
    connect(startCameraButton_, &QPushButton::clicked, this, [this]() { startCamera(); });
    connect(stopCameraButton_, &QPushButton::clicked, this, [this]() { stopCamera(); });
    connect(useBestFrameButton_, &QPushButton::clicked, this, [this]() { useBestFrame(); });
    connect(analyzeButton_, &QPushButton::clicked, this,
            [this]() { analyzeCurrentImage(); });
    connect(mirroredInputCheckBox_, &QCheckBox::toggled, this,
            [this](bool mirrored) {
                landmarkBackend_->setInputImageMirrored(mirrored);
                clearAnalysis();
                if (!loadedImage_.isNull()) {
                    landmarkStatusLabel_->setText(
                        QStringLiteral("关键点与 ROI：输入解释已切换为%1；请重新检测。")
                            .arg(mirrored ? QStringLiteral("镜像")
                                          : QStringLiteral("非镜像")));
                    qualityLabel_->setText(QStringLiteral(
                        "PQ1.1 当前采集：镜像解释已改变，旧 ROI 已清除；请重新检测。"));
                }
                updateCaptureControls();
                statusBar()->showMessage(
                    mirrored ? QStringLiteral("已按镜像输入解释左右手，请重新检测。")
                             : QStringLiteral("已按非镜像输入解释左右手，请重新检测。"),
                    5000);
            });
    connect(selectImageAButton, &QPushButton::clicked, this,
            [this]() { selectMatchInput(true, false); });
    connect(selectRoiAButton, &QPushButton::clicked, this,
            [this]() { selectMatchInput(true, true); });
    connect(useCurrentRoiAButton_, &QPushButton::clicked, this,
            [this]() { useCurrentRoiForMatch(true); });
    connect(selectImageBButton, &QPushButton::clicked, this,
            [this]() { selectMatchInput(false, false); });
    connect(selectRoiBButton, &QPushButton::clicked, this,
            [this]() { selectMatchInput(false, true); });
    connect(useCurrentRoiBButton_, &QPushButton::clicked, this,
            [this]() { useCurrentRoiForMatch(false); });
    connect(runMatchButton_, &QPushButton::clicked, this,
            [this]() { runRoiMatch(); });
    connect(searchButton, &QPushButton::clicked, this, [this]() { refreshUsers(); });
    connect(userSearchEdit_, &QLineEdit::returnPressed, this, [this]() { refreshUsers(); });
    connect(userComboBox_, &QComboBox::currentIndexChanged, this,
            [this](int) { populateSelectedUser(); });
    connect(addUserButton, &QPushButton::clicked, this, [this]() { addUser(); });
    connect(updateUserButton, &QPushButton::clicked, this, [this]() { updateUser(); });
    connect(deleteUserButton, &QPushButton::clicked, this,
            [this]() { deleteUserWithConfirmation(); });
    connect(registerTemplateButton_, &QPushButton::clicked, this,
            [this]() { registerCurrentRoi(); });
    connect(verifyButton_, &QPushButton::clicked, this,
            [this]() { verifyCurrentRoi(); });
    connect(identifyButton_, &QPushButton::clicked, this,
            [this]() { identifyCurrentRoi(); });
    connect(refreshHistoryButton, &QPushButton::clicked, this,
            [this]() { refreshRecognitionHistory(); });
    connect(importHistoryList_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) {
                if (item != nullptr) {
                    stopCamera();
                    loadImagePath(item->data(Qt::UserRole).toString(), true);
                }
            });
    connect(clearImportHistoryButton, &QPushButton::clicked, this,
            [this]() { clearImportHistory(); });
    connect(handSideComboBox_, &QComboBox::currentIndexChanged, this,
            [this](int) { refreshTemplateManagement(); });
    connect(templateComboBox_, &QComboBox::currentIndexChanged, this,
            [this](int) { refreshTemplateManagement(); });
    connect(deactivateTemplateButton_, &QPushButton::clicked, this,
            [this]() { setSelectedTemplateActive(false); });
    connect(reactivateTemplateButton_, &QPushButton::clicked, this,
            [this]() { setSelectedTemplateActive(true); });

    connect(&cameraCapture_, &capture::CameraCapture::cameraOpened, this,
            [this](int width, int height, double framesPerSecond) {
                captureStatusLabel_->setText(
                    QStringLiteral("采集状态：摄像头已打开，%1 × %2，设备报告 %3 FPS")
                        .arg(width)
                        .arg(height)
                        .arg(framesPerSecond, 0, 'f', 1));
                statusBar()->showMessage(QStringLiteral("摄像头已启动。"), 3000);
                updateCaptureControls();
            },
            Qt::QueuedConnection);
    connect(&cameraCapture_, &capture::CameraCapture::frameReady, this,
            [this](const QImage& image,
                   double sharpness,
                   double brightness,
                   double overallScore,
                   bool acceptable) {
                handleCameraFrame(image, sharpness, brightness, overallScore, acceptable);
            },
            Qt::QueuedConnection);
    connect(&cameraCapture_, &capture::CameraCapture::captureError, this,
            [this](const QString& message) {
                acceptCameraFrames_ = false;
                captureStatusLabel_->setText(QStringLiteral("采集状态：错误"));
                QMessageBox::warning(this, QStringLiteral("摄像头错误"), message);
                statusBar()->showMessage(QStringLiteral("摄像头采集失败。"), 5000);
            },
            Qt::QueuedConnection);
    connect(&cameraCapture_, &capture::CameraCapture::cameraStopped, this,
            [this]() {
                acceptCameraFrames_ = false;
                captureStatusLabel_->setText(
                    QStringLiteral("采集状态：已停止；共评价 %1 帧，最佳分 %2")
                        .arg(candidateFrameCount_)
                        .arg(bestFrameScore_ < 0.0 ? QStringLiteral("无")
                                                   : QString::number(bestFrameScore_, 'f', 3)));
                updateCaptureControls();
            },
            Qt::QueuedConnection);
}

void MainWindow::initializeDatabase() {
    const QString path = core::AppPaths::databasePath();
    databasePathLabel_->setText(QStringLiteral("数据库路径：%1").arg(path));

    QString errorMessage;
    if (databaseManager_.initialize(path, &errorMessage)) {
        if (!configurationReady_) {
            setDatabaseStatus(
                QStringLiteral("数据库状态：schema v%1 就绪；默认配置不可读，注册/匹配已禁用")
                    .arg(databaseManager_.schemaVersion()),
                false);
            refreshUsers();
            refreshRecognitionHistory();
            return;
        }
        auto identityOptions = service::IdentityService::loadOptions(
            core::AppPaths::defaultConfigPath());
        const auto& calibration = featurePipeline_.calibrationStatus();
        if (calibration.valid) {
            identityOptions.verificationThreshold = calibration.config.verificationThreshold;
            identityOptions.identificationThreshold = calibration.config.identificationThreshold;
        }
        identityService_ = std::make_unique<service::IdentityService>(
            databaseManager_, featurePipeline_, identityOptions);
        setDatabaseStatus(
            QStringLiteral("数据库状态：schema v%1 就绪；1:1/1:N 与 Top-K 日志可用")
                .arg(databaseManager_.schemaVersion()),
            true);
        refreshUsers();
        refreshRecognitionHistory();
        return;
    }

    setDatabaseStatus(QStringLiteral("数据库状态：初始化失败"), false);
    QMessageBox::critical(this,
                          QStringLiteral("数据库初始化失败"),
                          QStringLiteral("本地数据库无法初始化。\n\n%1\n\n数据库路径：%2")
                              .arg(errorMessage, path));
}

void MainWindow::openImage() {
    stopCamera();
    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("选择掌纹图片"),
        importHistory_.isEmpty() ? QDir(core::AppPaths::assetsRoot()).filePath(QStringLiteral("samples"))
                                 : QFileInfo(importHistory_.front()).absolutePath(),
        QStringLiteral("图片文件 (*.jpg *.jpeg *.png *.bmp *.tif *.tiff *.webp);;所有文件 (*.*)"));
    if (path.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("已取消选择图片。"), 3000);
        return;
    }
    loadImagePath(path, true);
}

bool MainWindow::loadImagePath(const QString& path, bool rememberPath) {
    // Invalidate the previous capture even if decoding the new file fails.
    temporalAnalysisFrames_.clear();
    acceptCameraFrames_ = false;
    currentImageFromCamera_ = false;
    clearAnalysis();
    const core::ImageLoadResult result = core::ImageLoader::load(path);
    if (!result.ok()) {
        loadedImage_ = {};
        qualityLabel_->setText(QStringLiteral("PQ1.1 当前采集：图片加载失败，请重新选择图片。"));
        imageLabel_->setPixmap({});
        imageLabel_->setText(QStringLiteral("图片加载失败"));
        imageInfoLabel_->setText(QStringLiteral("加载失败：%1").arg(path));
        updateCaptureControls();
        QMessageBox::warning(this, QStringLiteral("图片加载失败"), result.errorMessage);
        statusBar()->showMessage(QStringLiteral("图片加载失败。"), 5000);
        return false;
    }

    loadedImage_ = result.image;
    updateImagePreview();
    const QFileInfo fileInfo(path);
    imageInfoLabel_->setText(
        QStringLiteral("已导入：%1  |  %2 × %3  |  输入解释：%4  |  %5")
            .arg(fileInfo.fileName())
            .arg(loadedImage_.width())
            .arg(loadedImage_.height())
            .arg(mirroredInputCheckBox_ != nullptr && mirroredInputCheckBox_->isChecked()
                     ? QStringLiteral("镜像")
                     : QStringLiteral("非镜像"))
            .arg(QDir::toNativeSeparators(fileInfo.absoluteFilePath())));
    qualityLabel_->setText(QStringLiteral(
        "PQ1.1 当前采集：图片已加载；请点击“检测关键点与 ROI”取得掌面、展开姿态与完整六项质量报告。"));
    statusBar()->showMessage(QStringLiteral("图片加载成功。"), 5000);
    if (rememberPath) {
        rememberImportedPath(fileInfo.absoluteFilePath());
    }
    updateCaptureControls();
    return true;
}

void MainWindow::loadImportHistory() {
    QSettings settings(QDir(core::AppPaths::dataRoot()).filePath(QStringLiteral("recent.ini")),
                       QSettings::IniFormat);
    importHistory_ = settings.value(QStringLiteral("capture/importHistory")).toStringList();
    importHistory_.removeDuplicates();
    while (importHistory_.size() > 10) {
        importHistory_.removeLast();
    }
    refreshImportHistory();
}

void MainWindow::rememberImportedPath(const QString& path) {
    const QString normalized = QFileInfo(path).absoluteFilePath();
    importHistory_.removeAll(normalized);
    importHistory_.prepend(normalized);
    while (importHistory_.size() > 10) {
        importHistory_.removeLast();
    }
    QSettings settings(QDir(core::AppPaths::dataRoot()).filePath(QStringLiteral("recent.ini")),
                       QSettings::IniFormat);
    settings.setValue(QStringLiteral("capture/importHistory"), importHistory_);
    refreshImportHistory();
}

void MainWindow::refreshImportHistory() {
    importHistoryList_->clear();
    for (const QString& path : importHistory_) {
        auto* item = new QListWidgetItem(QDir::toNativeSeparators(path), importHistoryList_);
        item->setData(Qt::UserRole, path);
        item->setToolTip(QFile::exists(path)
                             ? QDir::toNativeSeparators(path)
                             : QStringLiteral("文件已不存在：%1").arg(QDir::toNativeSeparators(path)));
        if (!QFile::exists(path)) {
            item->setForeground(Qt::gray);
        }
    }
}

void MainWindow::clearImportHistory() {
    importHistory_.clear();
    QSettings settings(QDir(core::AppPaths::dataRoot()).filePath(QStringLiteral("recent.ini")),
                       QSettings::IniFormat);
    settings.remove(QStringLiteral("capture/importHistory"));
    settings.sync();
    refreshImportHistory();
    statusBar()->showMessage(
        QStringLiteral("已清除本机最近导入路径；原图片未被删除。"), 5000);
}

void MainWindow::startCamera() {
    if (cameraCapture_.isRunning()) {
        return;
    }

    bestFrame_ = {};
    temporalAnalysisFrames_.clear();
    acceptCameraFrames_ = true;
    clearAnalysis();
    bestFrameScore_ = -1.0;
    candidateFrameCount_ = 0;
    acceptableFrameCount_ = 0;
    qualityLabel_->setText(QStringLiteral("PQ1.1 实时基础质量：等待摄像头帧……"));
    captureStatusLabel_->setText(
        QStringLiteral("采集状态：正在打开摄像头 %1……").arg(cameraIndexSpinBox_->value()));

    if (!cameraCapture_.startCapture(cameraIndexSpinBox_->value())) {
        acceptCameraFrames_ = false;
        QMessageBox::warning(this,
                             QStringLiteral("摄像头忙"),
                             QStringLiteral("摄像头采集线程已经在运行。"));
    }
    updateCaptureControls();
}

void MainWindow::stopCamera() {
    if (!cameraCapture_.isRunning()) {
        acceptCameraFrames_ = false;
        return;
    }
    acceptCameraFrames_ = false;
    captureStatusLabel_->setText(QStringLiteral("采集状态：正在停止……"));
    cameraCapture_.stopCapture();
    updateCaptureControls();
}

void MainWindow::useBestFrame() {
    if (bestFrame_.isNull()) {
        QMessageBox::information(this,
                                 QStringLiteral("暂无最佳帧"),
                                 QStringLiteral("尚未采集到满足基础清晰度和亮度条件的帧。"));
        return;
    }

    stopCamera();
    loadedImage_ = bestFrame_;
    currentImageFromCamera_ = true;
    clearAnalysis();
    updateImagePreview();
    imageInfoLabel_->setText(
        QStringLiteral("已选择本次采集最佳帧：%1 × %2，综合分 %3")
            .arg(loadedImage_.width())
            .arg(loadedImage_.height())
            .arg(bestFrameScore_, 0, 'f', 3));
    updateCaptureControls();
    statusBar()->showMessage(QStringLiteral("已使用最佳帧。"), 5000);
}

void MainWindow::handleCameraFrame(const QImage& image,
                                   double sharpness,
                                   double brightness,
                                   double overallScore,
                                   bool acceptable) {
    if (!acceptCameraFrames_) return;
    ++candidateFrameCount_;
    loadedImage_ = image;
    currentImageFromCamera_ = true;
    annotatedImage_ = {};
    roiImage_ = {};
    updateRoiPreview();
    updateImagePreview();

    if (acceptable) {
        ++acceptableFrameCount_;
        if (overallScore > bestFrameScore_) {
            bestFrame_ = image;
            bestFrameScore_ = overallScore;
        }
        if (acceptableFrameCount_ % temporalLandmarkOptions_.frameSamplingInterval == 0) {
            temporalAnalysisFrames_.push_back(image);
            while (temporalAnalysisFrames_.size() > temporalLandmarkOptions_.windowSize) {
                temporalAnalysisFrames_.pop_front();
            }
        }
    }

    qualityLabel_->setText(
        QStringLiteral("PQ1.1 实时基础质量：清晰度 %1 | 亮度 %2 | 候选分 %3 | %4 | 最佳 %5\n"
                       "建议：%6；检测后显示纹理/光照/覆盖/完整/姿态/置信度六项分数。")
            .arg(sharpness, 0, 'f', 1)
            .arg(brightness, 0, 'f', 1)
            .arg(overallScore, 0, 'f', 3)
            .arg(acceptable ? QStringLiteral("可用") : QStringLiteral("暂不合格"))
            .arg(bestFrameScore_ < 0.0 ? QStringLiteral("无")
                                       : QString::number(bestFrameScore_, 'f', 3))
            .arg(sharpness < 20.0
                     ? QStringLiteral("稳定手掌并等待对焦")
                     : (brightness < 35.0
                            ? QStringLiteral("改善光线")
                            : (brightness > 220.0 ? QStringLiteral("降低曝光")
                                                  : QStringLiteral("保持正对并稳定手掌")))));
    imageInfoLabel_->setText(
        QStringLiteral("摄像头实时帧：%1 × %2，已评价 %3 帧")
            .arg(image.width())
            .arg(image.height())
            .arg(candidateFrameCount_));
    updateCaptureControls();
}

void MainWindow::updateCaptureControls() {
    const bool running = cameraCapture_.isRunning();
    startCameraButton_->setEnabled(!running && landmarkAssetsReady_);
    stopCameraButton_->setEnabled(running);
    cameraIndexSpinBox_->setEnabled(!running);
    openImageButton_->setEnabled(!running);
    if (auto* demo = findChild<QPushButton*>(QStringLiteral("demoPalmButton"))) {
        demo->setEnabled(!running && landmarkAssetsReady_);
    }
    if (mirroredInputCheckBox_ != nullptr) {
        mirroredInputCheckBox_->setEnabled(!running);
    }
    useBestFrameButton_->setEnabled(!bestFrame_.isNull());
    analyzeButton_->setEnabled(!running && !loadedImage_.isNull() && landmarkAssetsReady_);
    if (useCurrentRoiAButton_ != nullptr) {
        useCurrentRoiAButton_->setEnabled(!roiImage_.isNull());
    }
    if (useCurrentRoiBButton_ != nullptr) {
        useCurrentRoiBButton_->setEnabled(!roiImage_.isNull());
    }
    if (runMatchButton_ != nullptr) {
        runMatchButton_->setEnabled(configurationReady_ && !matchRoiA_.isNull() &&
                                    !matchRoiB_.isNull());
    }
    const bool queryReady = configurationReady_ && identityService_ != nullptr &&
                            !roiImage_.isNull() &&
                            currentPalmSideKnown_ && currentQualityReport_.acceptable;
    const bool declaredIdentityReady = queryReady && selectedUserId() > 0;
    if (registerTemplateButton_ != nullptr) {
        registerTemplateButton_->setEnabled(declaredIdentityReady);
    }
    if (verifyButton_ != nullptr) verifyButton_->setEnabled(declaredIdentityReady);
    if (identifyButton_ != nullptr) {
        identifyButton_->setEnabled(queryReady);
    }
}

void MainWindow::updateImagePreview() {
    if (loadedImage_.isNull() || imageLabel_ == nullptr) {
        return;
    }

    const QSize availableSize = imageLabel_->size() - QSize(20, 20);
    if (availableSize.width() <= 0 || availableSize.height() <= 0) {
        return;
    }

    const QImage& preview = annotatedImage_.isNull() ? loadedImage_ : annotatedImage_;
    imageLabel_->setPixmap(QPixmap::fromImage(preview).scaled(
        availableSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void MainWindow::updateRoiPreview() {
    if (roiLabel_ == nullptr) {
        return;
    }
    if (roiImage_.isNull()) {
        roiLabel_->setPixmap({});
        roiLabel_->setText(QStringLiteral("等待关键点检测"));
        return;
    }
    roiLabel_->setText({});
    roiLabel_->setPixmap(QPixmap::fromImage(roiImage_).scaled(
        roiLabel_->size() - QSize(8, 8),
        Qt::KeepAspectRatio,
        Qt::SmoothTransformation));
}

void MainWindow::updateMatchPreviews() {
    auto update = [](QLabel* label, const QImage& image) {
        if (label == nullptr) {
            return;
        }
        if (image.isNull()) {
            label->setPixmap({});
            label->setText(QStringLiteral("尚未选择"));
            return;
        }
        label->setText({});
        label->setPixmap(QPixmap::fromImage(image).scaled(
            label->size() - QSize(8, 8),
            Qt::KeepAspectRatio,
            Qt::SmoothTransformation));
    };
    update(matchRoiALabel_, matchRoiA_);
    update(matchRoiBLabel_, matchRoiB_);
}

void MainWindow::clearAnalysis() {
    if (identityResultEdit_) identityResultEdit_->clear();
    if (qualityLabel_) {
        qualityLabel_->setStyleSheet({});
        qualityLabel_->setText(QStringLiteral("PQ1.1 当前采集：等待检测。"));
    }
    annotatedImage_ = {};
    roiImage_ = {};
    currentPalmSideKnown_ = false;
    currentQualityContext_ = {};
    currentQualityReport_ = {};
    if (landmarkStatusLabel_ != nullptr) {
        landmarkStatusLabel_->setText(
            QStringLiteral("关键点与 ROI：等待检测。模型资产目录：%1")
                .arg(QDir::toNativeSeparators(core::AppPaths::landmarkModelDirectory())));
        landmarkStatusLabel_->setStyleSheet({});
    }
    updateRoiPreview();
}

void MainWindow::updateQualityDisplay(const quality::PalmQualityReport& report,
                                      const QString& phase) {
    const QString advice = report.suggestions().isEmpty()
                               ? QStringLiteral("保持当前距离、光线、正对姿态和稳定性。")
                               : report.suggestions().join(QStringLiteral("；"));
    qualityLabel_->setText(
        QStringLiteral("%1 %2：总分 %3 | %4 | 硬失败 %5\n"
                       "纹理 %6（锐度 %7 / 对比度 %8） | 光照 %9（亮度 %10，暗/亮截断 %11%/%12%）\n"
                       "覆盖 %13（画面占比 %14%） | 完整 %15 | 姿态 %16 | 置信度 %17\n"
                       "掌面证据 %18（线密度 %19 / 脊线均值 %20 / 脊线占比 %21） | 最小手指伸展 %22\n"
                       "建议：%23\n诊断：%24")
            .arg(report.diagnosticVersion)
            .arg(phase)
            .arg(report.overallScore, 0, 'f', 3)
            .arg(report.acceptable ? QStringLiteral("合格") : QStringLiteral("不合格"))
            .arg(report.hardFailure ? QStringLiteral("是") : QStringLiteral("否"))
            .arg(report.textureScore, 0, 'f', 3)
            .arg(report.sharpness, 0, 'f', 1)
            .arg(report.localContrast, 0, 'f', 2)
            .arg(report.illuminationScore, 0, 'f', 3)
            .arg(report.brightness, 0, 'f', 1)
            .arg(report.darkPixelRatio * 100.0, 0, 'f', 1)
            .arg(report.brightPixelRatio * 100.0, 0, 'f', 1)
            .arg(report.coverageScore, 0, 'f', 3)
            .arg(report.palmCoverage * 100.0, 0, 'f', 1)
            .arg(report.completenessScore, 0, 'f', 3)
            .arg(report.poseScore, 0, 'f', 3)
            .arg(report.confidenceScore, 0, 'f', 3)
            .arg(report.palmSurfaceScore, 0, 'f', 3)
            .arg(report.palmLineDensity, 0, 'f', 3)
            .arg(report.palmRidgeMean, 0, 'f', 2)
            .arg(report.palmRidgePixelRatio, 0, 'f', 3)
            .arg(report.minimumFingerExtension, 0, 'f', 3)
            .arg(advice)
            .arg(report.diagnosticSummary()));
    qualityLabel_->setStyleSheet(
        report.acceptable ? QStringLiteral("QLabel { color: #16863a; font-weight: 600; }")
                          : QStringLiteral("QLabel { color: #b42318; font-weight: 600; }"));
}

void MainWindow::analyzeCurrentImage() {
    if (loadedImage_.isNull()) {
        landmarkStatusLabel_->setText(QStringLiteral("关键点与 ROI：失败，当前没有图像。"));
        return;
    }

    identityResultEdit_->clear();
    auto showDetectionFailure = [this](const QString& message) {
        annotatedImage_ = {};
        roiImage_ = {};
        currentPalmSideKnown_ = false;
        currentQualityContext_ = {};
        currentQualityContext_.sourceImage = core::ImageLoader::toBgrMat(loadedImage_);
        currentQualityContext_.upstreamFailure = message;
        currentQualityReport_ = quality::PalmQualityEvaluator::evaluate(
            currentQualityContext_, qualityOptions_);
        updateQualityDisplay(currentQualityReport_, QStringLiteral("当前采集"));
        landmarkStatusLabel_->setText(
            QStringLiteral("关键点与 ROI：失败 — %1").arg(message));
        landmarkStatusLabel_->setStyleSheet(
            QStringLiteral("QLabel { color: #b42318; font-weight: 600; }"));
        updateImagePreview();
        updateRoiPreview();
        updateCaptureControls();
        QMessageBox::warning(this, QStringLiteral("关键点检测失败"), message);
    };

    cv::Mat source;
    landmark::HandLandmarks analyzedHand;
    QString temporalSummary = QStringLiteral("单帧");
    double temporalJitter = -1.0;

    if (currentImageFromCamera_) {
        if (temporalAnalysisFrames_.size() <
            temporalLandmarkOptions_.minimumStableFrames) {
            showDetectionFailure(
                QStringLiteral("合格的时序采样帧只有 %1 帧，至少需要 %2 帧。"
                               "请保持完整手掌稳定约一秒后再停止采集。")
                    .arg(temporalAnalysisFrames_.size())
                    .arg(temporalLandmarkOptions_.minimumStableFrames));
            return;
        }
        struct AnalyzedFrame {
            QImage image;
            cv::Mat source;
            landmark::HandLandmarks hand;
        };
        std::vector<AnalyzedFrame> analyzedFrames;
        landmark::TemporalLandmarkFilter filter(temporalLandmarkOptions_);
        landmark::TemporalLandmarkResult filtered;
        QString lastFailure;

        for (const QImage& frame : temporalAnalysisFrames_) {
            cv::Mat frameSource = core::ImageLoader::toBgrMat(frame);
            const landmark::LandmarkResult frameResult = landmarkBackend_->infer(frameSource);
            if (!frameResult.ok()) {
                lastFailure = frameResult.message;
                continue;
            }
            filtered = filter.update(frameResult.hand);
            if (filtered.sampleAccepted) {
                analyzedFrames.push_back({frame, frameSource, frameResult.hand});
            }
        }

        if (filtered.acceptedFrameCount < temporalLandmarkOptions_.minimumStableFrames ||
            analyzedFrames.size() < temporalLandmarkOptions_.minimumStableFrames) {
            showDetectionFailure(QStringLiteral(
                "时序序列中只有 %1/%2 帧得到可信关键点；请保持完整手掌稳定约一秒后重试。%3")
                                     .arg(filtered.acceptedFrameCount)
                                     .arg(temporalAnalysisFrames_.size())
                                     .arg(lastFailure.isEmpty()
                                              ? QString()
                                              : QStringLiteral(" 最近错误：%1").arg(lastFailure)));
            return;
        }
        if (!filtered.stable) {
            showDetectionFailure(
                QStringLiteral("关键点时序仍不稳定：归一化抖动 %1，高于工程上限 %2。"
                               "请保持手掌正对镜头并静止约一秒。")
                    .arg(filtered.normalizedJitter, 0, 'f', 3)
                    .arg(temporalLandmarkOptions_.maximumNormalizedJitter, 0, 'f', 3));
            return;
        }

        const auto closest = std::min_element(
            analyzedFrames.begin(), analyzedFrames.end(),
            [&filtered](const AnalyzedFrame& first, const AnalyzedFrame& second) {
                return landmark::normalizedStructuralDistance(first.hand, filtered.hand) <
                       landmark::normalizedStructuralDistance(second.hand, filtered.hand);
            });
        loadedImage_ = closest->image;
        source = closest->source;
        analyzedHand = filtered.hand;
        temporalSummary = QStringLiteral("时序平滑 %1/%2 帧，抖动 %3")
                              .arg(filtered.acceptedFrameCount)
                              .arg(temporalAnalysisFrames_.size())
                              .arg(filtered.normalizedJitter, 0, 'f', 3);
        temporalJitter = filtered.normalizedJitter;
        imageInfoLabel_->setText(
            QStringLiteral("摄像头稳定参考帧：%1 × %2；%3")
                .arg(loadedImage_.width())
                .arg(loadedImage_.height())
                .arg(temporalSummary));
    } else {
        source = core::ImageLoader::toBgrMat(loadedImage_);
        const landmark::LandmarkResult landmarkResult = landmarkBackend_->infer(source);
        if (!landmarkResult.ok()) {
            showDetectionFailure(landmarkResult.message);
            return;
        }
        analyzedHand = landmarkResult.hand;
    }

    const roi::NormalizedPalmRoi roiResult =
        roi::PalmRoiExtractor::extract(source, analyzedHand);
    const cv::Mat overlay = landmark::drawHandLandmarks(
        source,
        analyzedHand,
        roiResult.ok() ? &roiResult.sourceCorners : nullptr);
    const core::ImageLoadResult overlayImage = core::ImageLoader::fromCvMat(overlay);
    if (overlayImage.ok()) {
        annotatedImage_ = overlayImage.image;
    }

    if (!roiResult.ok()) {
        roiImage_ = {};
        landmarkStatusLabel_->setText(
            QStringLiteral("已检测 21 点（%1，presence %2），但 %3")
                .arg(landmark::handSideName(analyzedHand.side))
                .arg(analyzedHand.presenceConfidence, 0, 'f', 3)
                .arg(roiResult.failureReason));
        landmarkStatusLabel_->setStyleSheet(
            QStringLiteral("QLabel { color: #b42318; font-weight: 600; }"));
        currentQualityContext_ = {};
        currentQualityContext_.sourceImage = source.clone();
        currentQualityContext_.landmarks = analyzedHand;
        currentQualityContext_.upstreamFailure = roiResult.failureReason;
        currentQualityContext_.temporalJitter = temporalJitter;
        currentQualityReport_ = quality::PalmQualityEvaluator::evaluate(
            currentQualityContext_, qualityOptions_);
        updateQualityDisplay(currentQualityReport_, QStringLiteral("当前采集"));
        updateImagePreview();
        updateRoiPreview();
        QMessageBox::warning(this, QStringLiteral("掌心 ROI 失败"), roiResult.failureReason);
        return;
    }

    const core::ImageLoadResult roiImage = core::ImageLoader::fromCvMat(roiResult.image);
    roiImage_ = roiImage.ok() ? roiImage.image : QImage{};
    currentPalmSide_ = analyzedHand.side == landmark::HandSide::Left
                           ? service::PalmSide::Left
                           : service::PalmSide::Right;
    currentPalmSideKnown_ = true;
    currentQualityContext_ = {};
    currentQualityContext_.sourceImage = source.clone();
    currentQualityContext_.normalizedRoi = roiResult.image.clone();
    currentQualityContext_.landmarks = analyzedHand;
    currentQualityContext_.roiCorners = roiResult.sourceCorners;
    currentQualityContext_.roiGeometryAvailable = true;
    currentQualityContext_.temporalJitter = temporalJitter;
    currentQualityContext_.temporalFrameCount = currentImageFromCamera_
                                                    ? static_cast<int>(temporalAnalysisFrames_.size())
                                                    : 1;
    currentQualityReport_ = quality::PalmQualityEvaluator::evaluate(
        currentQualityContext_, qualityOptions_);
    updateQualityDisplay(currentQualityReport_, QStringLiteral("当前采集"));
    if (handSideComboBox_ != nullptr) {
        handSideComboBox_->setCurrentIndex(currentPalmSide_ == service::PalmSide::Left ? 0 : 1);
    }
    landmarkStatusLabel_->setText(
        QStringLiteral("关键点与 ROI：成功 — %1，掌部 %2，presence %3，手别 %4；输入解释：%5；%6；输出 256 × 256；质量门控 %7。")
            .arg(landmark::handSideName(analyzedHand.side))
            .arg(analyzedHand.detectionConfidence, 0, 'f', 3)
            .arg(analyzedHand.presenceConfidence, 0, 'f', 3)
            .arg(analyzedHand.handednessConfidence, 0, 'f', 3)
            .arg(landmarkBackend_->inputImageMirrored() ? QStringLiteral("镜像")
                                                        : QStringLiteral("非镜像"))
            .arg(temporalSummary)
            .arg(currentQualityReport_.acceptable ? QStringLiteral("合格") : QStringLiteral("拒绝")));
    landmarkStatusLabel_->setStyleSheet(
        currentQualityReport_.acceptable
            ? QStringLiteral("QLabel { color: #16863a; font-weight: 600; }")
            : QStringLiteral("QLabel { color: #b42318; font-weight: 600; }"));
    updateImagePreview();
    updateRoiPreview();
    updateCaptureControls();
    statusBar()->showMessage(QStringLiteral("21 点检测与掌心 ROI 归一化完成。"), 5000);
}

void MainWindow::selectMatchInput(bool first, bool directRoi) {
    stopCamera();
    const QString title = directRoi
                              ? QStringLiteral("选择已裁剪的掌心 ROI")
                              : QStringLiteral("选择包含手掌的图片");
    const QString path = QFileDialog::getOpenFileName(
        this,
        title,
        importHistory_.isEmpty() ? QDir(core::AppPaths::assetsRoot()).filePath(QStringLiteral("samples"))
                                 : QFileInfo(importHistory_.front()).absolutePath(),
        QStringLiteral("图片文件 (*.jpg *.jpeg *.png *.bmp *.tif *.tiff *.webp);;所有文件 (*.*)"));
    if (path.isEmpty()) {
        return;
    }

    const core::ImageLoadResult loaded = core::ImageLoader::load(path);
    if (!loaded.ok()) {
        QMessageBox::warning(this, QStringLiteral("匹配输入加载失败"), loaded.errorMessage);
        return;
    }
    const QFileInfo fileInfo(path);
    if (directRoi) {
        setMatchRoi(first,
                    loaded.image,
                    QStringLiteral("ROI 文件：%1（%2 × %3，管线统一到 256 × 256）")
                        .arg(fileInfo.fileName())
                        .arg(loaded.image.width())
                        .arg(loaded.image.height()));
        return;
    }

    QLabel* statusLabel = first ? matchRoiAStatusLabel_ : matchRoiBStatusLabel_;
    statusLabel->setText(QStringLiteral("正在检测 21 点并提取 ROI……"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const cv::Mat source = core::ImageLoader::toBgrMat(loaded.image);
    const landmark::LandmarkResult landmarks = landmarkBackend_->infer(source);
    if (!landmarks.ok()) {
        statusLabel->setText(QStringLiteral("图片 ROI 提取失败：%1").arg(landmarks.message));
        QMessageBox::warning(this, QStringLiteral("匹配图片关键点检测失败"), landmarks.message);
        return;
    }
    const roi::NormalizedPalmRoi extracted =
        roi::PalmRoiExtractor::extract(source, landmarks.hand);
    if (!extracted.ok()) {
        statusLabel->setText(QStringLiteral("图片 ROI 提取失败：%1").arg(extracted.failureReason));
        QMessageBox::warning(this, QStringLiteral("匹配图片 ROI 提取失败"),
                             extracted.failureReason);
        return;
    }
    const core::ImageLoadResult converted = core::ImageLoader::fromCvMat(extracted.image);
    if (!converted.ok()) {
        statusLabel->setText(converted.errorMessage);
        return;
    }
    setMatchRoi(first,
                converted.image,
                QStringLiteral("手掌图片：%1 → %2，256 × 256 ROI")
                    .arg(fileInfo.fileName(), landmark::handSideName(landmarks.hand.side)));
}

void MainWindow::useCurrentRoiForMatch(bool first) {
    if (roiImage_.isNull()) {
        QMessageBox::information(this,
                                 QStringLiteral("当前没有 ROI"),
                                 QStringLiteral("请先对主预览执行“检测关键点与 ROI”。"));
        return;
    }
    setMatchRoi(first, roiImage_, QStringLiteral("来自主预览的当前 256 × 256 ROI"));
}

void MainWindow::setMatchRoi(bool first,
                             const QImage& image,
                             const QString& description) {
    if (first) {
        matchRoiA_ = image;
        matchRoiAStatusLabel_->setText(description);
    } else {
        matchRoiB_ = image;
        matchRoiBStatusLabel_->setText(description);
    }
    updateMatchPreviews();
    updateCaptureControls();
    matchResultEdit_->setPlainText(QStringLiteral("输入已更新，点击“开始匹配”计算三路特征。"));
}

void MainWindow::runRoiMatch() {
    if (matchRoiA_.isNull() || matchRoiB_.isNull()) {
        return;
    }
    matchResultEdit_->setPlainText(QStringLiteral("正在预处理并提取 LBP / Gabor / HOG……"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const service::RoiMatchResult result = featurePipeline_.compare(
        core::ImageLoader::toBgrMat(matchRoiA_),
        core::ImageLoader::toBgrMat(matchRoiB_));
    if (!result.ok()) {
        matchResultEdit_->setPlainText(QStringLiteral("匹配失败：%1").arg(result.errorMessage));
        QMessageBox::warning(this, QStringLiteral("ROI 匹配失败"), result.errorMessage);
        return;
    }

    const auto& first = result.first.features;
    const auto& scores = result.scores;
    const auto& traditional = scores.traditional;
    const auto& weights = featurePipeline_.options().matching;
    const QString scoreReport =
        scores.mode == feature::FeatureMode::TraditionalOnly
            ? QStringLiteral("交付模式：traditional-only | 传统最终分：%1\n"
                             "深度特征：未启用（v0.10.0 无合法权重/真实校准，不提供 GUI 入口）")
                  .arg(scores.finalScore, 0, 'f', 6)
            : QStringLiteral("高级本地模式：%1 | 传统/深度/最终分：%2 / %3 / %4")
                  .arg(feature::featureModeDisplayName(scores.mode))
                  .arg(scores.normalizedTraditionalScore, 0, 'f', 6)
                  .arg(scores.normalizedDeepScore, 0, 'f', 6)
                  .arg(scores.finalScore, 0, 'f', 6);
    const QString report = QStringLiteral(
        "算法管线 v%1（预处理 v%2；匹配 v%3）\n"
        "LBP v%4 | %5 维 | %6 distance = %7 | score = %8\n"
        "Gabor v%9 | %10 维 | %11 distance = %12 | score = %13\n"
        "HOG v%14 | %15 维 | %16 distance = %17 | score = %18\n\n"
        "传统等权分 = %19\n"
        "传统加权分（LBP %20 / Gabor %21 / HOG %22） = %23\n"
        "%24\n\n"
        "耗时：A 总计 %25 ms；B 总计 %26 ms；距离/融合 %27 ms；总计 %28 ms")
        .arg(service::RoiFeaturePipeline::AlgorithmVersion)
        .arg(preprocess::PalmPreprocessor::AlgorithmVersion)
        .arg(matching::FeatureMatcher::AlgorithmVersion)
        .arg(first.lbp.algorithmVersion)
        .arg(first.lbp.values.size())
        .arg(traditional.lbp.metricName)
        .arg(traditional.lbp.rawDistance, 0, 'f', 6)
        .arg(traditional.lbp.similarity, 0, 'f', 6)
        .arg(first.gabor.algorithmVersion)
        .arg(first.gabor.values.size())
        .arg(traditional.gabor.metricName)
        .arg(traditional.gabor.rawDistance, 0, 'f', 6)
        .arg(traditional.gabor.similarity, 0, 'f', 6)
        .arg(first.hog.algorithmVersion)
        .arg(first.hog.values.size())
        .arg(traditional.hog.metricName)
        .arg(traditional.hog.rawDistance, 0, 'f', 6)
        .arg(traditional.hog.similarity, 0, 'f', 6)
        .arg(traditional.unweightedScore, 0, 'f', 6)
        .arg(weights.lbpWeight, 0, 'f', 2)
        .arg(weights.gaborWeight, 0, 'f', 2)
        .arg(weights.hogWeight, 0, 'f', 2)
        .arg(traditional.weightedScore, 0, 'f', 6)
        .arg(scoreReport)
        .arg(result.first.elapsedMilliseconds, 0, 'f', 2)
        .arg(result.second.elapsedMilliseconds, 0, 'f', 2)
        .arg(scores.elapsedMilliseconds, 0, 'f', 3)
        .arg(result.elapsedMilliseconds, 0, 'f', 2);
    matchResultEdit_->setPlainText(report);
    statusBar()->showMessage(QStringLiteral("两 ROI 可配置特征匹配完成。"), 5000);
}

qint64 MainWindow::selectedUserId() const {
    return userComboBox_ == nullptr ? 0 : userComboBox_->currentData().toLongLong();
}

service::PalmSide MainWindow::selectedPalmSide() const {
    return handSideComboBox_ != nullptr &&
                   handSideComboBox_->currentData().toString() == QStringLiteral("right")
               ? service::PalmSide::Right
               : service::PalmSide::Left;
}

void MainWindow::refreshUsers() {
    if (!databaseManager_.isOpen() || userComboBox_ == nullptr) return;
    const qint64 previousId = selectedUserId();
    QString error;
    const auto users = databaseManager_.listUsers(
        userSearchEdit_ == nullptr ? QString{} : userSearchEdit_->text(), &error);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("查询用户失败"), error);
        return;
    }
    userComboBox_->blockSignals(true);
    userComboBox_->clear();
    userComboBox_->addItem(QStringLiteral("请选择用户"), QVariant::fromValue<qint64>(0));
    int selectedIndex = 0;
    for (const auto& user : users) {
        const QString label = user.externalId.isEmpty()
                                  ? QStringLiteral("%1  (#%2)").arg(user.name).arg(user.id)
                                  : QStringLiteral("%1  [%2]  (#%3)")
                                        .arg(user.name, user.externalId).arg(user.id);
        userComboBox_->addItem(label, QVariant::fromValue(user.id));
        if (user.id == previousId) selectedIndex = userComboBox_->count() - 1;
    }
    userComboBox_->setCurrentIndex(selectedIndex);
    userComboBox_->blockSignals(false);
    populateSelectedUser();
}

void MainWindow::populateSelectedUser() {
    const qint64 userId = selectedUserId();
    if (userId <= 0) {
        if (userNameEdit_ != nullptr) userNameEdit_->clear();
        if (userExternalIdEdit_ != nullptr) userExternalIdEdit_->clear();
        if (templateSummaryLabel_ != nullptr) {
            templateSummaryLabel_->setText(QStringLiteral("模板：等待选择用户"));
        }
        refreshTemplateManagement();
        updateCaptureControls();
        return;
    }
    QString error;
    const auto user = databaseManager_.userById(userId, &error);
    if (!user) {
        if (!error.isEmpty()) QMessageBox::warning(this, QStringLiteral("读取用户失败"), error);
        return;
    }
    userNameEdit_->setText(user->name);
    userExternalIdEdit_->setText(user->externalId);
    const auto left = databaseManager_.listTemplates(userId, QStringLiteral("left"), true, &error);
    const auto right = databaseManager_.listTemplates(userId, QStringLiteral("right"), true, &error);
    templateSummaryLabel_->setText(
        QStringLiteral("有效模板：左手 %1 个，右手 %2 个；每次采集独立保存。")
            .arg(left.size()).arg(right.size()));
    refreshTemplateManagement();
    updateCaptureControls();
}

void MainWindow::refreshTemplateManagement() {
    if (templateComboBox_ == nullptr) return;
    const qint64 previousTemplateId = templateComboBox_->currentData().toLongLong();
    templateComboBox_->blockSignals(true);
    templateComboBox_->clear();
    templateComboBox_->addItem(QStringLiteral("请选择模板"), QVariant::fromValue<qint64>(0));

    const qint64 userId = selectedUserId();
    QString error;
    std::vector<storage::PalmTemplateRecord> templates;
    if (databaseManager_.isOpen() && userId > 0) {
        templates = databaseManager_.listTemplates(
            userId, service::palmSideKey(selectedPalmSide()), false, &error);
    }
    int selectedIndex = 0;
    int activeCount = 0;
    for (const auto& record : templates) {
        if (record.active) ++activeCount;
        const QString session = record.captureSession.isEmpty()
                                    ? QStringLiteral("未记录")
                                    : record.captureSession;
        templateComboBox_->addItem(
            QStringLiteral("#%1 | %2 | session %3 | 质量 %4 | PPF%5 | %6")
                .arg(record.id)
                .arg(record.active ? QStringLiteral("有效") : QStringLiteral("已停用"))
                .arg(session)
                .arg(record.qualityScore, 0, 'f', 3)
                .arg(record.featureFormatVersion)
                .arg(record.createdAt),
            QVariant::fromValue(record.id));
        const int index = templateComboBox_->count() - 1;
        templateComboBox_->setItemData(index, record.active, Qt::UserRole + 1);
        if (record.id == previousTemplateId) selectedIndex = index;
    }
    templateComboBox_->setCurrentIndex(selectedIndex);
    templateComboBox_->blockSignals(false);
    if (!error.isEmpty()) {
        templateSummaryLabel_->setText(QStringLiteral("读取模板失败：%1").arg(error));
    } else if (userId > 0) {
        templateSummaryLabel_->setText(
            QStringLiteral("当前%1模板：有效 %2 个，已停用 %3 个。停用后不参与 1:1/1:N，可恢复或重采。")
                .arg(service::palmSideDisplayName(selectedPalmSide()))
                .arg(activeCount)
                .arg(static_cast<int>(templates.size()) - activeCount));
    }

    const qint64 templateId = templateComboBox_->currentData().toLongLong();
    const bool active = templateComboBox_->currentData(Qt::UserRole + 1).toBool();
    deactivateTemplateButton_->setEnabled(templateId > 0 && active);
    reactivateTemplateButton_->setEnabled(templateId > 0 && !active);
}

void MainWindow::setSelectedTemplateActive(bool active) {
    const qint64 userId = selectedUserId();
    const qint64 templateId = templateComboBox_ == nullptr
                                  ? 0
                                  : templateComboBox_->currentData().toLongLong();
    if (userId <= 0 || templateId <= 0) {
        QMessageBox::information(this, QStringLiteral("未选择模板"),
                                 QStringLiteral("请先选择要管理的模板。"));
        return;
    }
    if (!active) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("确认停用模板"),
            QStringLiteral("确定停用模板 #%1 吗？\n停用后它不会参与 1:1 或 1:N，"
                           "但数据会保留，可随时恢复；随后可注册新的独立采集。")
                .arg(templateId),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }
    QString error;
    if (!databaseManager_.setTemplateActive(templateId, userId, active, &error)) {
        QMessageBox::warning(this,
                             active ? QStringLiteral("恢复模板失败")
                                    : QStringLiteral("停用模板失败"),
                             error);
        return;
    }
    refreshTemplateManagement();
    statusBar()->showMessage(
        active ? QStringLiteral("模板已恢复并重新加入匹配。")
               : QStringLiteral("模板已停用；可重采新模板或稍后恢复。"),
        5000);
}

void MainWindow::addUser() {
    qint64 userId = 0;
    QString error;
    if (!databaseManager_.createUser(userNameEdit_->text(), userExternalIdEdit_->text(),
                                     &userId, &error)) {
        QMessageBox::warning(this, QStringLiteral("新增用户失败"), error);
        return;
    }
    userSearchEdit_->clear();
    refreshUsers();
    const int index = userComboBox_->findData(QVariant::fromValue(userId));
    if (index >= 0) userComboBox_->setCurrentIndex(index);
    statusBar()->showMessage(QStringLiteral("用户新增成功。"), 4000);
}

void MainWindow::updateUser() {
    const qint64 userId = selectedUserId();
    if (userId <= 0) {
        QMessageBox::information(this, QStringLiteral("未选择用户"),
                                 QStringLiteral("请先选择要编辑的用户。"));
        return;
    }
    QString error;
    if (!databaseManager_.updateUser(userId, userNameEdit_->text(),
                                     userExternalIdEdit_->text(), &error)) {
        QMessageBox::warning(this, QStringLiteral("保存用户失败"), error);
        return;
    }
    refreshUsers();
    const int index = userComboBox_->findData(QVariant::fromValue(userId));
    if (index >= 0) userComboBox_->setCurrentIndex(index);
    statusBar()->showMessage(QStringLiteral("用户资料已更新。"), 4000);
}

void MainWindow::deleteUserWithConfirmation() {
    const qint64 userId = selectedUserId();
    if (userId <= 0) return;
    const QString userName = userNameEdit_->text();
    const auto answer = QMessageBox::question(
        this, QStringLiteral("确认删除用户"),
        QStringLiteral("确定删除用户“%1”吗？\n其左右手模板会由外键级联删除；"
                       "日志中的用户关联将清空，历史分数和候选内部编号仍会保留。")
            .arg(userName),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;
    QString error;
    if (!databaseManager_.deleteUser(userId, &error)) {
        QMessageBox::warning(this, QStringLiteral("删除用户失败"), error);
        return;
    }
    userNameEdit_->clear();
    userExternalIdEdit_->clear();
    refreshUsers();
    identityResultEdit_->clear();
    refreshRecognitionHistory();
    statusBar()->showMessage(QStringLiteral("用户及其模板已删除。"), 4000);
}

void MainWindow::registerCurrentRoi() {
    if (identityService_ == nullptr || roiImage_.isNull() || !currentPalmSideKnown_ ||
        !currentQualityReport_.acceptable) {
        identityResultEdit_->setPlainText(QStringLiteral(
            "当前状态不能注册：请先完成关键点/ROI 检测，并确保 PQ1.1 质量门控合格。\n%1")
            .arg(currentQualityReport_.failureReason));
        return;
    }
    if (captureSessionEdit_ == nullptr || captureSessionEdit_->text().trimmed().isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("需要采集 session"),
            QStringLiteral("注册前请填写采集 session（例如 session-1）。"
                           "它用于区分独立采集批次，不会保存原图路径。"));
        captureSessionEdit_->setFocus();
        return;
    }
    if (selectedPalmSide() != currentPalmSide_) {
        QMessageBox::warning(
            this, QStringLiteral("手别不一致"),
            QStringLiteral("当前 21 点结果为%1，请勿将该 ROI 注册到另一手别。")
                .arg(service::palmSideDisplayName(currentPalmSide_)));
        return;
    }
    identityResultEdit_->setPlainText(QStringLiteral("正在通过共享 ROI 管线提取并检查模板……"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const auto result = identityService_->registerTemplate(
        selectedUserId(), selectedPalmSide(), core::ImageLoader::toBgrMat(roiImage_),
        captureSessionEdit_->text().trimmed(), &currentQualityContext_);
    if (!result.success) {
        identityResultEdit_->setPlainText(
            QStringLiteral("注册拒绝 / 失败\n%1\n质量分：%2\n"
                           "掌纹锐度：%3；局部对比度：%4；亮度：%5；过曝/欠曝：%6%\n"
                           "最高已有模板分：%7")
                .arg(result.errorMessage)
                .arg(result.qualityScore, 0, 'f', 6)
                .arg(result.quality.sharpness, 0, 'f', 2)
                .arg(result.quality.localContrast, 0, 'f', 2)
                .arg(result.quality.brightness, 0, 'f', 1)
                .arg(result.quality.clippedPixelRatio * 100.0, 0, 'f', 1)
                .arg(result.highestExistingScore, 0, 'f', 6));
        QMessageBox::warning(this, QStringLiteral("模板未入库"), result.errorMessage);
        return;
    }
    identityResultEdit_->setPlainText(
        QStringLiteral("注册成功\n模板 ID：%1\n手别：%2\n质量分：%3\n"
                       "掌纹锐度：%4；局部对比度：%5；亮度：%6；过曝/欠曝：%7%\n"
                       "注册前该手已有模板：%8\n最高已有模板分：%9\n"
                       "质量和重复阈值为工程默认值。")
            .arg(result.templateId)
            .arg(service::palmSideDisplayName(selectedPalmSide()))
            .arg(result.qualityScore, 0, 'f', 6)
            .arg(result.quality.sharpness, 0, 'f', 2)
            .arg(result.quality.localContrast, 0, 'f', 2)
            .arg(result.quality.brightness, 0, 'f', 1)
            .arg(result.quality.clippedPixelRatio * 100.0, 0, 'f', 1)
            .arg(result.existingTemplateCount)
            .arg(result.highestExistingScore, 0, 'f', 6));
    populateSelectedUser();
    statusBar()->showMessage(QStringLiteral("掌纹模板已保存。"), 5000);
}

void MainWindow::verifyCurrentRoi() {
    if (identityService_ == nullptr || roiImage_.isNull() || !currentPalmSideKnown_ ||
        !currentQualityReport_.acceptable) {
        identityResultEdit_->setPlainText(QStringLiteral(
            "当前状态不能做 1:1：请先完成关键点/ROI 检测，并确保 PQ1.1 质量门控合格。\n%1")
            .arg(currentQualityReport_.failureReason));
        return;
    }
    if (selectedPalmSide() != currentPalmSide_) {
        QMessageBox::warning(
            this, QStringLiteral("手别不一致"),
            QStringLiteral("当前 21 点结果为%1，1:1 验证不会跨左右手比较。")
                .arg(service::palmSideDisplayName(currentPalmSide_)));
        return;
    }
    identityResultEdit_->setPlainText(QStringLiteral("正在执行声明用户 1:1 验证……"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const auto result = identityService_->verify(
        selectedUserId(), selectedPalmSide(), core::ImageLoader::toBgrMat(roiImage_),
        &currentQualityContext_);
    const QString conclusion = result.accepted ? QStringLiteral("接受") : QStringLiteral("拒绝");
    const QString scoreBreakdown =
        identityService_->featureMode() == feature::FeatureMode::TraditionalOnly
            ? QStringLiteral("传统分：%1（深度未启用）")
                  .arg(result.traditionalScore, 0, 'f', 6)
            : QStringLiteral("传统 / 深度分：%1 / %2")
                  .arg(result.traditionalScore, 0, 'f', 6)
                  .arg(result.deepScore, 0, 'f', 6);
    identityResultEdit_->setPlainText(
        QStringLiteral("1:1 声明身份验证：%1\n模式：%2\n用户级最终分：%3\n"
                       "%4\n工程默认阈值：%5\nPQ1.1 查询质量：%6\n"
                       "参与模板：%7\n最佳模板 ID：%8\n总耗时：%9 ms\n%10\n\n"
                       "该阈值尚未通过 FAR/FRR 安全标定。")
            .arg(conclusion)
            .arg(feature::featureModeDisplayName(identityService_->featureMode()))
            .arg(result.userScore, 0, 'f', 6)
            .arg(scoreBreakdown)
            .arg(result.threshold, 0, 'f', 6)
            .arg(result.qualityScore, 0, 'f', 3)
            .arg(result.templateCount)
            .arg(result.bestTemplateId)
            .arg(result.elapsedMilliseconds, 0, 'f', 2)
            .arg(result.errorMessage));
    refreshRecognitionHistory();
    statusBar()->showMessage(QStringLiteral("1:1 验证完成：%1").arg(conclusion), 5000);
}

void MainWindow::identifyCurrentRoi() {
    if (identityService_ == nullptr || roiImage_.isNull() || !currentPalmSideKnown_ ||
        !currentQualityReport_.acceptable) {
        identityResultEdit_->setPlainText(QStringLiteral(
            "当前状态不能做 1:N：请先完成关键点/ROI 检测，并确保 PQ1.1 质量门控合格。\n%1")
            .arg(currentQualityReport_.failureReason));
        return;
    }
    if (selectedPalmSide() != currentPalmSide_) {
        QMessageBox::warning(
            this, QStringLiteral("手别不一致"),
            QStringLiteral("当前 21 点结果为%1，1:N 识别严格隔离左右手，请切换手别。")
                .arg(service::palmSideDisplayName(currentPalmSide_)));
        return;
    }
    identityResultEdit_->setPlainText(QStringLiteral("正在执行同手别全部有效模板的 1:N 识别……"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const auto result = identityService_->identify(
        selectedPalmSide(), core::ImageLoader::toBgrMat(roiImage_),
        &currentQualityContext_);

    QStringList candidateLines;
    int rank = 1;
    for (const auto& candidate : result.topCandidates) {
        const QString scoreBreakdown =
            identityService_->featureMode() == feature::FeatureMode::TraditionalOnly
                ? QStringLiteral("传统 %1")
                      .arg(candidate.traditionalScore, 0, 'f', 6)
                : QStringLiteral("传统/深度 %1/%2")
                      .arg(candidate.traditionalScore, 0, 'f', 6)
                      .arg(candidate.deepScore, 0, 'f', 6);
        candidateLines << QStringLiteral(
            "Top-%1  %2（用户 ID %3）  最终 %4  %5  最佳模板 #%6  模板数 %7")
                              .arg(rank++)
                              .arg(candidate.userName)
                              .arg(candidate.userId)
                              .arg(candidate.userScore, 0, 'f', 6)
                              .arg(scoreBreakdown)
                              .arg(candidate.bestTemplateId)
                              .arg(candidate.templateCount);
    }
    if (candidateLines.isEmpty()) candidateLines << QStringLiteral("无候选用户");
    const QString conclusion = result.identified
                                   ? QStringLiteral("识别为 %1")
                                         .arg(result.topCandidates.front().userName)
                                   : (result.completed ? QStringLiteral("未知用户（阈值拒绝）")
                                                       : QStringLiteral("识别失败"));
    identityResultEdit_->setPlainText(
        QStringLiteral("1:N 识别结果：%1\n手别：%2\n工程默认阈值：%3\nPQ1.1 查询质量：%4\n"
                       "参与用户 / 模板：%5 / %6\n总耗时：%7 ms\n\nTop-1 / Top-3：\n%8\n\n%9\n"
                       "聚合策略：每个用户取其同手别有效模板的最高融合分。\n"
                       "识别阈值尚未通过 FAR/FRR/EER 标定。")
            .arg(conclusion)
            .arg(service::palmSideDisplayName(selectedPalmSide()))
            .arg(result.threshold, 0, 'f', 6)
            .arg(result.qualityScore, 0, 'f', 3)
            .arg(result.candidateUserCount)
            .arg(result.templateCount)
            .arg(result.elapsedMilliseconds, 0, 'f', 2)
            .arg(candidateLines.join(QLatin1Char('\n')))
            .arg(result.errorMessage));
    refreshRecognitionHistory();
    statusBar()->showMessage(QStringLiteral("1:N 识别完成：%1").arg(conclusion), 5000);
}

void MainWindow::refreshRecognitionHistory() {
    if (!databaseManager_.isOpen() || recognitionHistoryEdit_ == nullptr) return;
    QString error;
    const auto logs = databaseManager_.listRecognitionLogs(30, &error);
    if (!error.isEmpty()) {
        recognitionHistoryEdit_->setPlainText(QStringLiteral("读取历史失败：%1").arg(error));
        return;
    }
    QStringList lines;
    for (const auto& log : logs) {
        const bool identification = log.mode == QStringLiteral("identification");
        QString identity = identification ? log.matchedUserName : log.claimedUserName;
        if (identification && !log.accepted) {
            identity = QStringLiteral("未知用户");
        } else if (identity.isEmpty()) {
            identity = QStringLiteral("已删除用户");
        }
        const QString scope = identification
            ? QStringLiteral("%1 位候选用户 / ").arg(log.candidateUserCount)
            : QString{};
        lines << QStringLiteral("#%1  %2  %3  %4/%5  score %6  threshold %7  %8  "
                                "%9%10 个模板  %11 ms%12")
                     .arg(log.id)
                     .arg(log.createdAt)
                     .arg(identification ? QStringLiteral("1:N") : QStringLiteral("1:1"))
                     .arg(identity, log.handSide)
                     .arg(log.score, 0, 'f', 4)
                     .arg(log.threshold, 0, 'f', 4)
                     .arg(log.accepted ? QStringLiteral("接受") : QStringLiteral("拒绝"))
                     .arg(scope)
                     .arg(log.templateCount)
                     .arg(log.elapsedMilliseconds, 0, 'f', 1)
                     .arg(log.failureReason.isEmpty()
                              ? QString{}
                              : QStringLiteral("  — %1").arg(log.failureReason));
    }
    recognitionHistoryEdit_->setPlainText(
        lines.isEmpty() ? QStringLiteral("暂无验证历史。") : lines.join(QLatin1Char('\n')));
}

void MainWindow::setDatabaseStatus(const QString& text, bool success) {
    databaseStatusLabel_->setText(text);
    databaseStatusLabel_->setStyleSheet(
        success ? QStringLiteral("QLabel { color: #16863a; font-weight: 600; }")
                : QStringLiteral("QLabel { color: #b42318; font-weight: 600; }"));
}

void MainWindow::closeEvent(QCloseEvent* event) {
    cameraCapture_.stopCapture();
    QMainWindow::closeEvent(event);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    updateImagePreview();
    updateRoiPreview();
    updateMatchPreviews();
}

}  // namespace palmprint::ui
