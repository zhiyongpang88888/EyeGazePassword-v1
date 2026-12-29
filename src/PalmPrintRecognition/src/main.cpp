#include "palmprint/ui/main_window.h"

#include <QApplication>
#include <QMessageBox>

#include <exception>

int main(int argc, char* argv[]) {
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("PalmPrintRecognition"));
    QApplication::setApplicationDisplayName(QStringLiteral("掌纹识别系统"));
    QApplication::setApplicationVersion(QStringLiteral("0.10.0"));
    QApplication::setOrganizationName(QStringLiteral("SYSU Course Design"));

    try {
        palmprint::ui::MainWindow window;
        window.show();
        return application.exec();
    } catch (const std::exception& exception) {
        QMessageBox::critical(nullptr,
                              QStringLiteral("程序启动失败"),
                              QStringLiteral("发生未处理异常：%1")
                                  .arg(QString::fromUtf8(exception.what())));
    } catch (...) {
        QMessageBox::critical(nullptr,
                              QStringLiteral("程序启动失败"),
                              QStringLiteral("发生未知的未处理异常。"));
    }
    return 1;
}
