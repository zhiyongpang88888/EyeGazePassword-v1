#pragma once

#include <QImage>
#include <QMainWindow>
#include <QStringList>

#include <deque>
#include <memory>

#include "palmprint/capture/camera_capture.h"
#include "palmprint/landmark/temporal_landmark_filter.h"
#include "palmprint/service/identity_service.h"
#include "palmprint/service/roi_feature_pipeline.h"
#include "palmprint/storage/database_manager.h"

class QCloseEvent;
class QCheckBox;
class QLabel;
class QListWidget;
class QComboBox;
class QLineEdit;
class QPushButton;
class QPlainTextEdit;
class QResizeEvent;
class QSpinBox;

namespace palmprint::landmark {
class OpenCvDnnHandLandmarkBackend;
}

namespace palmprint::ui {

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void buildUi();
    void initializeDatabase();
    void openImage();
    bool loadImagePath(const QString& path, bool rememberPath);
    void loadImportHistory();
    void rememberImportedPath(const QString& path);
    void refreshImportHistory();
    void clearImportHistory();
    void startCamera();
    void stopCamera();
    void useBestFrame();
    void analyzeCurrentImage();
    void selectMatchInput(bool first, bool directRoi);
    void useCurrentRoiForMatch(bool first);
    void setMatchRoi(bool first, const QImage& image, const QString& description);
    void runRoiMatch();
    void clearAnalysis();
    void handleCameraFrame(const QImage& image,
                           double sharpness,
                           double brightness,
                           double overallScore,
                           bool acceptable);
    void updateCaptureControls();
    void updateImagePreview();
    void updateRoiPreview();
    void updateMatchPreviews();
    void updateQualityDisplay(const quality::PalmQualityReport& report,
                              const QString& phase);
    void setDatabaseStatus(const QString& text, bool success);
    void refreshUsers();
    void populateSelectedUser();
    void refreshTemplateManagement();
    void setSelectedTemplateActive(bool active);
    void addUser();
    void updateUser();
    void deleteUserWithConfirmation();
    void registerCurrentRoi();
    void verifyCurrentRoi();
    void identifyCurrentRoi();
    void refreshRecognitionHistory();
    [[nodiscard]] qint64 selectedUserId() const;
    [[nodiscard]] service::PalmSide selectedPalmSide() const;

    QLabel* environmentLabel_ = nullptr;
    QLabel* databaseStatusLabel_ = nullptr;
    QLabel* databasePathLabel_ = nullptr;
    QLabel* imageLabel_ = nullptr;
    QLabel* imageInfoLabel_ = nullptr;
    QLabel* captureStatusLabel_ = nullptr;
    QLabel* qualityLabel_ = nullptr;
    QLabel* landmarkStatusLabel_ = nullptr;
    QLabel* roiLabel_ = nullptr;
    QLabel* matchRoiALabel_ = nullptr;
    QLabel* matchRoiBLabel_ = nullptr;
    QLabel* matchRoiAStatusLabel_ = nullptr;
    QLabel* matchRoiBStatusLabel_ = nullptr;
    QPlainTextEdit* matchResultEdit_ = nullptr;
    QPlainTextEdit* identityResultEdit_ = nullptr;
    QPlainTextEdit* recognitionHistoryEdit_ = nullptr;
    QComboBox* userComboBox_ = nullptr;
    QComboBox* handSideComboBox_ = nullptr;
    QComboBox* templateComboBox_ = nullptr;
    QLineEdit* userSearchEdit_ = nullptr;
    QLineEdit* userNameEdit_ = nullptr;
    QLineEdit* userExternalIdEdit_ = nullptr;
    QLineEdit* captureSessionEdit_ = nullptr;
    QLabel* templateSummaryLabel_ = nullptr;
    QPushButton* registerTemplateButton_ = nullptr;
    QPushButton* verifyButton_ = nullptr;
    QPushButton* identifyButton_ = nullptr;
    QPushButton* deactivateTemplateButton_ = nullptr;
    QPushButton* reactivateTemplateButton_ = nullptr;
    QPushButton* openImageButton_ = nullptr;
    QPushButton* startCameraButton_ = nullptr;
    QPushButton* stopCameraButton_ = nullptr;
    QPushButton* useBestFrameButton_ = nullptr;
    QPushButton* analyzeButton_ = nullptr;
    QCheckBox* mirroredInputCheckBox_ = nullptr;
    QPushButton* useCurrentRoiAButton_ = nullptr;
    QPushButton* useCurrentRoiBButton_ = nullptr;
    QPushButton* runMatchButton_ = nullptr;
    QSpinBox* cameraIndexSpinBox_ = nullptr;
    QListWidget* importHistoryList_ = nullptr;
    bool configurationReady_ = false;
    bool landmarkAssetsReady_ = false;
    QImage loadedImage_;
    QImage annotatedImage_;
    QImage roiImage_;
    QImage matchRoiA_;
    QImage matchRoiB_;
    QImage bestFrame_;
    double bestFrameScore_ = -1.0;
    int candidateFrameCount_ = 0;
    int acceptableFrameCount_ = 0;
    QStringList importHistory_;
    std::deque<QImage> temporalAnalysisFrames_;
    bool acceptCameraFrames_ = false;
    bool currentImageFromCamera_ = false;
    bool currentPalmSideKnown_ = false;
    service::PalmSide currentPalmSide_ = service::PalmSide::Left;
    landmark::TemporalLandmarkOptions temporalLandmarkOptions_;
    quality::PalmQualityOptions qualityOptions_;
    quality::PalmQualityContext currentQualityContext_;
    quality::PalmQualityReport currentQualityReport_;
    capture::CameraCapture cameraCapture_;
    std::unique_ptr<landmark::OpenCvDnnHandLandmarkBackend> landmarkBackend_;
    service::RoiFeaturePipeline featurePipeline_;
    storage::DatabaseManager databaseManager_;
    std::unique_ptr<service::IdentityService> identityService_;
};

}  // namespace palmprint::ui
