#include "palmprint/ui/main_window.h"
#include "palmprint/core/app_paths.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QSettings>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QMessageBox>
#include <QSqlDatabase>
#include <QFileInfo>
#include <QPushButton>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication application(argc, argv);
    QTemporaryDir temporaryDirectory(
        QDir::current().filePath(QStringLiteral("palmprint-gui-smoke-XXXXXX")));
    if (!temporaryDirectory.isValid()) {
        std::cerr << "FAILED: GUI smoke temporary directory is unavailable.\n";
        return 1;
    }
    // The temp directory is a direct child of the working directory. Pass only
    // its ASCII leaf to the narrow CRT environment, keeping Unicode parents in Qt.
    const auto leaf = QFileInfo(temporaryDirectory.path()).fileName().toLatin1();
    if (!qputenv("PALMPRINT_DATA_DIR", leaf) ||
        QDir(palmprint::core::AppPaths::dataRoot()).canonicalPath() !=
            QDir(temporaryDirectory.path()).canonicalPath()) {
        std::cerr << "FAILED: cannot isolate the temporary GUI database.\n";
        return 1;
    }

    // A startup error must fail this test instead of hanging on a modal dialog.
    bool expectingBadImage = false;
    bool sawBadImageWarning = false;
    bool unexpectedDialog = false;
    QTimer guard;
    QObject::connect(&guard, &QTimer::timeout, [&]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (expectingBadImage && box->windowTitle() == QStringLiteral("图片加载失败")) {
                sawBadImageWarning = true;
            } else {
                unexpectedDialog = true;
                std::cerr << "Unexpected dialog: " << box->text().toStdString() << '\n';
            }
            box->reject();
        }
    });
    guard.start(100);
    const QString badPath = temporaryDirectory.filePath(QStringLiteral("broken.jpg"));
    {
        QFile badFile(badPath);
        if (!badFile.open(QIODevice::WriteOnly) || badFile.write("bad") != 3) return 1;
        QSettings settings(temporaryDirectory.filePath("recent.ini"), QSettings::IniFormat);
        settings.setValue(QStringLiteral("capture/importHistory"), QStringList{badPath});
        settings.sync();
        if (settings.status() != QSettings::NoError) return 1;
    }
    palmprint::ui::MainWindow window;
    auto* db = window.findChild<QLabel*>(QStringLiteral("databaseStatus"));
    if (!QSqlDatabase::isDriverAvailable("QSQLITE") || !db ||
        !db->text().contains(QStringLiteral("schema v3 就绪")) ||
        !QFileInfo::exists(temporaryDirectory.filePath("database/palmprint.db"))) {
        std::cerr << "FAILED: new SQLite database not ready.\n";
        return 1;
    }
    if (!window.windowTitle().contains(QStringLiteral("v0.10.0"))) {
        std::cerr << "FAILED: main window title does not report v0.10.0.\n";
        return 1;
    }
    if (window.findChild<QScrollArea*>(QStringLiteral("mainPageScrollArea")) == nullptr ||
        window.findChild<QLabel*>(QStringLiteral("startupDependencyStatusLabel")) == nullptr ||
        window.findChild<QPushButton*>(QStringLiteral("clearImportHistoryButton")) == nullptr) {
        std::cerr << "FAILED: delivery layout, startup diagnostics, or privacy control is missing.\n";
        return 1;
    }
    auto* mirroredInput =
        window.findChild<QCheckBox*>(QStringLiteral("mirroredInputCheckBox"));
    if (mirroredInput == nullptr || mirroredInput->isChecked()) {
        std::cerr << "FAILED: mirrored-input control is missing or not safe-defaulted.\n";
        return 1;
    }
    mirroredInput->setChecked(true);
    if (!mirroredInput->isChecked()) {
        std::cerr << "FAILED: mirrored-input control cannot be enabled.\n";
        return 1;
    }
    auto* demo = window.findChild<QPushButton*>(QStringLiteral("demoPalmButton"));
    auto* identify = window.findChild<QPushButton*>(QStringLiteral("identifyButton"));
    auto* status = window.findChild<QLabel*>(QStringLiteral("landmarkStatus"));
    if (!demo || !demo->isEnabled() || !identify || !status) return 1;
    demo->click();
    if (mirroredInput->isChecked() || !identify->isEnabled() ||
        !status->text().contains(QStringLiteral("成功 — 左手")) ||
        !status->text().contains(QStringLiteral("256 × 256"))) {
        std::cerr << "FAILED: public palm demo did not pass detection and quality.\n";
        return 1;
    }
    // Exercise the actual UI wiring in a fresh, disposable database.
    auto* name = window.findChild<QLineEdit*>(QStringLiteral("userNameEdit"));
    auto* externalId = window.findChild<QLineEdit*>(QStringLiteral("userExternalIdEdit"));
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addUserButton"));
    auto* session = window.findChild<QLineEdit*>(QStringLiteral("captureSessionEdit"));
    auto* enroll = window.findChild<QPushButton*>(QStringLiteral("registerTemplateButton"));
    auto* verify = window.findChild<QPushButton*>(QStringLiteral("verifyButton"));
    auto* result = window.findChild<QPlainTextEdit*>(QStringLiteral("identityResultEdit"));
    auto* history = window.findChild<QPlainTextEdit*>(QStringLiteral("recognitionHistoryEdit"));
    if (!name || !externalId || !add || !session || !enroll || !verify || !result || !history) {
        std::cerr << "FAILED: missing enrollment controls.\n";
        return 1;
    }
    name->setText(QStringLiteral("Demo"));
    externalId->setText(QStringLiteral("demo-01"));
    add->click();
    session->setText(QStringLiteral("session-1"));
    enroll->click();
    if (!result->toPlainText().startsWith(QStringLiteral("注册成功"))) {
        std::cerr << "FAILED: demo enrollment.\n";
        return 1;
    }
    verify->click();
    if (!result->toPlainText().startsWith(QStringLiteral("1:1 声明身份验证：接受"))) {
        std::cerr << "FAILED: same-image verification.\n";
        return 1;
    }
    identify->click();
    if (!result->toPlainText().startsWith(QStringLiteral("1:N 识别结果：识别为 Demo")) ||
        !history->toPlainText().contains(QStringLiteral("1:1")) ||
        !history->toPlainText().contains(QStringLiteral("1:N"))) {
        std::cerr << "FAILED: same-image identification or missing history.\n";
        return 1;
    }
    const auto previousHistory = history->toPlainText();
    if (!previousHistory.contains(QStringLiteral("1 位候选用户 / 1 个模板")) ||
        previousHistory.contains(QStringLiteral("0 users"))) {
        std::cerr << "FAILED: misleading verification or identification counts.\n";
        return 1;
    }
    auto* recent = window.findChild<QListWidget*>(QStringLiteral("importHistoryList"));
    if (!recent || recent->count() != 1) return 1;
    expectingBadImage = true;
    recent->itemDoubleClicked(recent->item(0));
    expectingBadImage = false;
    if (!sawBadImageWarning || identify->isEnabled() || enroll->isEnabled() ||
        verify->isEnabled() || !result->toPlainText().isEmpty() ||
        history->toPlainText() != previousHistory) {
        std::cerr << "FAILED: invalid import retained stale ROI or changed history.\n";
        return 1;
    }
    demo->click();
    if (!identify->isEnabled() || !enroll->isEnabled() || !verify->isEnabled()) {
        std::cerr << "FAILED: valid re-import did not restore controls.\n";
        return 1;
    }
    verify->click();
    if (!result->toPlainText().startsWith(QStringLiteral("1:1 声明身份验证：接受"))) return 1;
    mirroredInput->setChecked(true);
    if (identify->isEnabled() || enroll->isEnabled() || verify->isEnabled()) {
        std::cerr << "FAILED: stale ROI after mirror change.\n";
        return 1;
    }
    window.show();
    QTimer::singleShot(300, &window, &QWidget::close);
    QTimer::singleShot(600, &application, &QCoreApplication::quit);
    const int exitCode = application.exec();
    if (unexpectedDialog) return 1;
    if (exitCode == 0) {
        std::cout << "PASS: SQLite v3, left palm demo, ROI, PQ1.1, enrollment, 1:1, 1:N, history, corrupt input recovery, mirror reset, "
                     "entered the offscreen event loop, and closed normally.\n";
    }
    return exitCode;
}
