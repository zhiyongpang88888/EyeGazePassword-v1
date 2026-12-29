#include "palmprint/core/app_paths.h"
#include "palmprint/core/image_loader.h"
#include "palmprint/landmark/opencv_dnn_hand_landmark_backend.h"
#include "palmprint/quality/registration_quality.h"
#include "palmprint/roi/palm_roi_extractor.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QSettings>
#include <QTextStream>

using namespace palmprint;

// Report sample indices only. Do not save image paths, ROI pixels or templates.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);
    QTextStream err(stderr);
    auto paths = app.arguments().mid(1);
    const bool mirrored = !paths.isEmpty() && paths.first() == QStringLiteral("--mirrored");
    if (mirrored) paths.removeFirst();
    if (paths.isEmpty()) {
        err << "Usage: palmprint_quality_check [--mirrored] image ...\n";
        return 2;
    }

    const auto config = core::AppPaths::defaultConfigPath();
    QString error;
    const auto options = quality::PalmQualityEvaluator::loadOptions(config, &error);
    if (!error.isEmpty() || !QFileInfo(config).isReadable()) {
        err << "Cannot use quality configuration: " << error << '\n';
        return 2;
    }
    QSettings ini(config, QSettings::IniFormat);
    landmark::OpenCvDnnHandLandmarkBackend backend({
        core::AppPaths::palmDetectorModelPath(), core::AppPaths::handLandmarkModelPath(),
        ini.value("landmark/minimum_palm_confidence", 0.5).toFloat(),
        ini.value("landmark/minimum_presence_confidence", 0.5).toFloat(), mirrored});
    if (!backend.initialize(&error)) {
        err << "Model initialization failed: " << error << '\n';
        return 2;
    }

    int index = 0, detected = 0, cropped = 0, accepted = 0, errors = 0;
    for (const auto& path : paths) {
        out << ++index << ' ';
        try {
            const auto sample = core::ImageLoader::load(path);
            if (!sample.ok()) {
                out << "read_error\n";
                ++errors;
                continue;
            }
            const auto image = core::ImageLoader::toBgrMat(sample.image);
            const auto result = backend.infer(image);
            if (!result.ok()) {
                if (result.failure == landmark::LandmarkFailure::NoHand)
                    out << "no_hand\n";
                else if (result.failure == landmark::LandmarkFailure::LowConfidence)
                    out << "low_confidence\n";
                else {
                    out << "inference_error\n";
                    ++errors;
                }
                continue;
            }
            ++detected;
            const auto roi = palmprint::roi::PalmRoiExtractor::extract(image, result.hand);
            if (!roi.ok()) {
                out << "roi_rejected\n";
                continue;
            }
            ++cropped;
            quality::PalmQualityContext context;
            context.sourceImage = image;
            context.normalizedRoi = roi.image;
            context.landmarks = result.hand;
            context.roiCorners = roi.sourceCorners;
            context.roiGeometryAvailable = true;
            const auto report = quality::PalmQualityEvaluator::evaluate(context, options);
            if (report.acceptable) ++accepted;
            out << (report.acceptable ? "pass " : "reject ")
                << QString::number(report.overallScore, 'f', 4);
            for (const auto& issue : report.issues)
                out << ' ' << quality::qualityIssueCodeName(issue.code);
            out << '\n';
        } catch (const cv::Exception&) {
            ++errors;
            out << "opencv_error\n";
        }
    }
    out << "samples=" << index << " detected=" << detected << " roi=" << cropped
        << " accepted=" << accepted << " errors=" << errors << '\n';
    return errors == 0 ? 0 : 1;
}
