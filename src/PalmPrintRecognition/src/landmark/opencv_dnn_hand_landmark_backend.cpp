#include "palmprint/landmark/opencv_dnn_hand_landmark_backend.h"

#include <QFileInfo>
#include <QFile>
#include <QStringList>

#include <opencv2/imgproc.hpp>
#include <opencv2/geometry/2d.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace palmprint::landmark {
namespace {

constexpr int kPalmInputSize = 192;
constexpr int kLandmarkInputSize = 224;
constexpr int kPalmAnchorCount = 2016;
constexpr int kPalmCoordinateCount = 18;

float sigmoid(float value) {
    const float clipped = std::clamp(value, -100.0F, 100.0F);
    return 1.0F / (1.0F + std::exp(-clipped));
}

float probability(float value) {
    if (value >= 0.0F && value <= 1.0F) {
        return value;
    }
    return sigmoid(value);
}

bool isFinite(const cv::Point2f& point) {
    return std::isfinite(point.x) && std::isfinite(point.y);
}

}  // namespace

QString handSideName(HandSide side) {
    switch (side) {
    case HandSide::Left:
        return QStringLiteral("左手");
    case HandSide::Right:
        return QStringLiteral("右手");
    case HandSide::Unknown:
    default:
        return QStringLiteral("未知");
    }
}

OpenCvDnnHandLandmarkBackend::OpenCvDnnHandLandmarkBackend(
    OpenCvDnnHandLandmarkOptions options)
    : options_(std::move(options)), anchors_(generateAnchors()) {}

bool OpenCvDnnHandLandmarkBackend::initialize(QString* errorMessage) {
    ready_ = false;
    palmDetector_ = {};
    handLandmarkDetector_ = {};

    if (!QFileInfo::exists(options_.palmDetectorPath) ||
        !QFileInfo::exists(options_.handLandmarkPath)) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "手部关键点模型缺失。请检查以下模型路径：\n%1\n%2")
                                .arg(options_.palmDetectorPath,
                                     options_.handLandmarkPath);
        }
        return false;
    }

    try {
        // OpenCV 5's new graph engine currently retains only one TFLite graph
        // output for these multi-output models. The classic engine exposes all
        // official MediaPipe outputs and remains the supported CPU fallback.
        // OpenCV's narrow Windows path cannot represent every extraction folder.
        const auto readModel = [](const QString& path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 ||
                file.size() > 64 * 1024 * 1024) {
                throw std::runtime_error("Cannot read TFLite model");
            }
            const QByteArray bytes = file.readAll();
            if (bytes.size() != file.size()) throw std::runtime_error("Incomplete TFLite model");
            return cv::dnn::readNetFromTFLite(bytes.constData(),
                static_cast<std::size_t>(bytes.size()), cv::dnn::ENGINE_CLASSIC);
        };
        palmDetector_ = readModel(options_.palmDetectorPath);
        handLandmarkDetector_ = readModel(options_.handLandmarkPath);
        if (palmDetector_.empty() || handLandmarkDetector_.empty()) {
            throw std::runtime_error("OpenCV DNN returned an empty network");
        }
        palmDetector_.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
        palmDetector_.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
        handLandmarkDetector_.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
        handLandmarkDetector_.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
        ready_ = true;
        return true;
    } catch (const cv::Exception& exception) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("OpenCV DNN 无法加载 TFLite 模型：%1")
                                .arg(QString::fromUtf8(exception.what()));
        }
    } catch (const std::exception& exception) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("关键点模型加载失败：%1")
                                .arg(QString::fromUtf8(exception.what()));
        }
    }
    return false;
}

bool OpenCvDnnHandLandmarkBackend::isReady() const noexcept {
    return ready_;
}

QString OpenCvDnnHandLandmarkBackend::name() const {
    return QStringLiteral("OpenCV DNN / MediaPipe Hand Landmarker Full FP16");
}

void OpenCvDnnHandLandmarkBackend::setInputImageMirrored(bool mirrored) noexcept {
    options_.inputImageMirrored = mirrored;
}

bool OpenCvDnnHandLandmarkBackend::inputImageMirrored() const noexcept {
    return options_.inputImageMirrored;
}

LandmarkResult OpenCvDnnHandLandmarkBackend::infer(const cv::Mat& bgrImage) {
    if (bgrImage.empty()) {
        return fail(LandmarkFailure::EmptyImage, QStringLiteral("无法检测：输入图像为空。"));
    }
    if (!ready_) {
        QString error;
        if (!initialize(&error)) {
            const bool missing = !QFileInfo::exists(options_.palmDetectorPath) ||
                                 !QFileInfo::exists(options_.handLandmarkPath);
            return fail(missing ? LandmarkFailure::ModelMissing
                                : LandmarkFailure::ModelLoadFailed,
                        error);
        }
    }

    PalmDetection detection;
    LandmarkResult failureResult;
    if (!runPalmDetector(bgrImage, &detection, &failureResult)) {
        return failureResult;
    }

    HandLandmarks landmarks;
    landmarks.detectionConfidence = detection.confidence;
    if (!runLandmarkModel(bgrImage, detection, &landmarks, &failureResult)) {
        return failureResult;
    }

    return {landmarks,
            LandmarkFailure::None,
            QStringLiteral("检测成功：21 个关键点，%1，presence %2。")
                .arg(handSideName(landmarks.side))
                .arg(landmarks.presenceConfidence, 0, 'f', 3)};
}

std::vector<OpenCvDnnHandLandmarkBackend::Anchor>
OpenCvDnnHandLandmarkBackend::generateAnchors() {
    constexpr int strides[] = {8, 16, 16, 16};
    constexpr int layerCount = 4;
    std::vector<Anchor> anchors;
    anchors.reserve(kPalmAnchorCount);

    int layer = 0;
    while (layer < layerCount) {
        int lastSameStrideLayer = layer;
        int anchorsPerCell = 0;
        while (lastSameStrideLayer < layerCount &&
               strides[lastSameStrideLayer] == strides[layer]) {
            // One square anchor plus one interpolated-scale square anchor.
            anchorsPerCell += 2;
            ++lastSameStrideLayer;
        }

        const int featureMapSize =
            static_cast<int>(std::ceil(static_cast<float>(kPalmInputSize) /
                                       static_cast<float>(strides[layer])));
        for (int y = 0; y < featureMapSize; ++y) {
            for (int x = 0; x < featureMapSize; ++x) {
                const float xCenter = (static_cast<float>(x) + 0.5F) /
                                      static_cast<float>(featureMapSize);
                const float yCenter = (static_cast<float>(y) + 0.5F) /
                                      static_cast<float>(featureMapSize);
                for (int index = 0; index < anchorsPerCell; ++index) {
                    anchors.push_back({xCenter, yCenter});
                }
            }
        }
        layer = lastSameStrideLayer;
    }
    return anchors;
}

LandmarkResult OpenCvDnnHandLandmarkBackend::fail(
    LandmarkFailure failure,
    const QString& message) const {
    return {{}, failure, message};
}

bool OpenCvDnnHandLandmarkBackend::runPalmDetector(
    const cv::Mat& image,
    PalmDetection* detection,
    LandmarkResult* failureResult) {
    const float scale = std::min(
        static_cast<float>(kPalmInputSize) / static_cast<float>(image.cols),
        static_cast<float>(kPalmInputSize) / static_cast<float>(image.rows));
    const int resizedWidth = std::max(1, static_cast<int>(std::lround(image.cols * scale)));
    const int resizedHeight = std::max(1, static_cast<int>(std::lround(image.rows * scale)));
    const int padX = (kPalmInputSize - resizedWidth) / 2;
    const int padY = (kPalmInputSize - resizedHeight) / 2;

    cv::Mat resized;
    cv::resize(image, resized, cv::Size(resizedWidth, resizedHeight));
    cv::Mat letterboxed(kPalmInputSize, kPalmInputSize, CV_8UC3, cv::Scalar::all(0));
    resized.copyTo(letterboxed(cv::Rect(padX, padY, resizedWidth, resizedHeight)));

    try {
        const cv::Mat blob = cv::dnn::blobFromImage(
            letterboxed, 1.0 / 255.0, cv::Size(), cv::Scalar(), true, false, CV_32F);
        palmDetector_.setInput(blob);
        std::vector<cv::String> names;
        if (palmDetector_.getLayerId("Identity") >= 0 &&
            palmDetector_.getLayerId("Identity_1") >= 0) {
            names = {"Identity", "Identity_1"};
        } else {
            names = palmDetector_.getUnconnectedOutLayersNames();
        }
        std::vector<cv::Mat> outputs;
        outputs.reserve(names.size());
        for (const cv::String& name : names) {
            outputs.push_back(palmDetector_.forward(name));
        }

        const cv::Mat* rawBoxes = nullptr;
        const cv::Mat* rawScores = nullptr;
        for (const cv::Mat& output : outputs) {
            if (output.total() == static_cast<std::size_t>(kPalmAnchorCount *
                                                           kPalmCoordinateCount)) {
                rawBoxes = &output;
            } else if (output.total() == static_cast<std::size_t>(kPalmAnchorCount)) {
                rawScores = &output;
            }
        }
        if (rawBoxes == nullptr || rawScores == nullptr ||
            anchors_.size() != static_cast<std::size_t>(kPalmAnchorCount)) {
            QStringList descriptions;
            for (std::size_t index = 0; index < outputs.size(); ++index) {
                QStringList dimensions;
                for (int dimension = 0; dimension < outputs[index].dims; ++dimension) {
                    dimensions.append(QString::number(outputs[index].size[dimension]));
                }
                descriptions.append(
                    QStringLiteral("%1=[%2], total=%3")
                        .arg(index < names.size()
                                 ? QString::fromStdString(names[index])
                                 : QStringLiteral("unnamed"),
                             dimensions.join(QStringLiteral("×")))
                        .arg(static_cast<qulonglong>(outputs[index].total())));
            }
            *failureResult = fail(
                LandmarkFailure::InvalidOutput,
                QStringLiteral("掌部检测模型输出形状无效；期望 2016×18 和 2016×1，实际：%1")
                    .arg(descriptions.join(QStringLiteral("；"))));
            return false;
        }

        const cv::Mat boxes = rawBoxes->reshape(1, kPalmAnchorCount);
        const cv::Mat scores = rawScores->reshape(1, kPalmAnchorCount);
        int bestIndex = -1;
        float bestScore = options_.minimumPalmConfidence;
        for (int index = 0; index < kPalmAnchorCount; ++index) {
            const float score = sigmoid(scores.at<float>(index, 0));
            if (score > bestScore) {
                bestScore = score;
                bestIndex = index;
            }
        }
        if (bestIndex < 0) {
            *failureResult = fail(
                LandmarkFailure::NoHand,
                QStringLiteral("未检测到手掌：最高候选低于掌部检测阈值 %1。请将完整手掌置于画面中央。")
                    .arg(options_.minimumPalmConfidence, 0, 'f', 2));
            return false;
        }

        const float* raw = boxes.ptr<float>(bestIndex);
        const Anchor& anchor = anchors_[static_cast<std::size_t>(bestIndex)];
        // MediaPipe maps reverse_output_order=true to the XYWH box format.
        // Keypoint coordinate pairs use the same x,y order.
        const float centerX = raw[0] / kPalmInputSize + anchor.xCenter;
        const float centerY = raw[1] / kPalmInputSize + anchor.yCenter;
        const float width = raw[2] / kPalmInputSize;
        const float height = raw[3] / kPalmInputSize;

        auto toSource = [scale, padX, padY](float normalizedX,
                                             float normalizedY) {
            return cv::Point2f(
                (normalizedX * kPalmInputSize - static_cast<float>(padX)) / scale,
                (normalizedY * kPalmInputSize - static_cast<float>(padY)) / scale);
        };

        const cv::Point2f topLeft =
            toSource(centerX - width * 0.5F, centerY - height * 0.5F);
        const cv::Point2f bottomRight =
            toSource(centerX + width * 0.5F, centerY + height * 0.5F);
        detection->box = cv::Rect2f(topLeft, bottomRight);
        detection->confidence = bestScore;
        for (int keypoint = 0; keypoint < 7; ++keypoint) {
            const int offset = 4 + keypoint * 2;
            const float keypointX = raw[offset] / kPalmInputSize + anchor.xCenter;
            const float keypointY = raw[offset + 1] / kPalmInputSize + anchor.yCenter;
            detection->keypoints[static_cast<std::size_t>(keypoint)] =
                toSource(keypointX, keypointY);
        }
        return true;
    } catch (const cv::Exception& exception) {
        *failureResult = fail(
            LandmarkFailure::InferenceFailed,
            QStringLiteral("掌部检测推理失败：%1").arg(QString::fromUtf8(exception.what())));
        return false;
    }
}

bool OpenCvDnnHandLandmarkBackend::runLandmarkModel(
    const cv::Mat& image,
    const PalmDetection& detection,
    HandLandmarks* landmarks,
    LandmarkResult* failureResult) {
    const cv::Point2f wrist = detection.keypoints[0];
    const cv::Point2f middleMcp = detection.keypoints[2];
    cv::Point2f up = middleMcp - wrist;
    const float upLength = std::sqrt(up.dot(up));
    if (upLength < 1.0F || !isFinite(up)) {
        *failureResult = fail(LandmarkFailure::InvalidOutput,
                              QStringLiteral("掌部检测方向关键点退化，无法构造手部裁剪区域。"));
        return false;
    }
    up *= 1.0F / upLength;
    const cv::Point2f right(-up.y, up.x);
    const cv::Point2f palmCenter(
        detection.box.x + detection.box.width * 0.5F,
        detection.box.y + detection.box.height * 0.5F);
    const cv::Point2f handCenter =
        palmCenter + up * (detection.box.height * 0.5F);
    const float cropSize =
        std::max(detection.box.width, detection.box.height) * 2.6F;
    if (!std::isfinite(cropSize) || cropSize < 16.0F) {
        *failureResult = fail(LandmarkFailure::InvalidOutput,
                              QStringLiteral("掌部检测框过小或无效，无法运行关键点模型。"));
        return false;
    }

    const float half = cropSize * 0.5F;
    const std::vector<cv::Point2f> sourceCorners = {
        handCenter + up * half - right * half,
        handCenter + up * half + right * half,
        handCenter - up * half + right * half,
        handCenter - up * half - right * half
    };
    const std::vector<cv::Point2f> destinationCorners = {
        {0.0F, 0.0F},
        {static_cast<float>(kLandmarkInputSize - 1), 0.0F},
        {static_cast<float>(kLandmarkInputSize - 1),
         static_cast<float>(kLandmarkInputSize - 1)},
        {0.0F, static_cast<float>(kLandmarkInputSize - 1)}
    };
    const cv::Mat sourceToCrop =
        cv::getPerspectiveTransform(sourceCorners, destinationCorners);
    const cv::Mat cropToSource = sourceToCrop.inv();
    cv::Mat crop;
    cv::warpPerspective(image,
                        crop,
                        sourceToCrop,
                        cv::Size(kLandmarkInputSize, kLandmarkInputSize),
                        cv::INTER_LINEAR,
                        cv::BORDER_CONSTANT,
                        cv::Scalar::all(0));

    try {
        const cv::Mat blob = cv::dnn::blobFromImage(
            crop, 1.0 / 255.0, cv::Size(), cv::Scalar(), true, false, CV_32F);
        handLandmarkDetector_.setInput(blob);
        std::vector<cv::String> names;
        if (handLandmarkDetector_.getLayerId("Identity_shared_input_slice") >= 0 &&
            handLandmarkDetector_.getLayerId("Identity_3_shared_input_slice") >= 0 &&
            handLandmarkDetector_.getLayerId("Identity_1") >= 0 &&
            handLandmarkDetector_.getLayerId("Identity_2") >= 0) {
            names = {"Identity_shared_input_slice",
                     "Identity_1",
                     "Identity_2",
                     "Identity_3_shared_input_slice"};
        } else if (handLandmarkDetector_.getLayerId("Identity") >= 0 &&
            handLandmarkDetector_.getLayerId("Identity_1") >= 0 &&
            handLandmarkDetector_.getLayerId("Identity_2") >= 0 &&
            handLandmarkDetector_.getLayerId("Identity_3") >= 0) {
            names = {"Identity", "Identity_1", "Identity_2", "Identity_3"};
        } else {
            names = handLandmarkDetector_.getUnconnectedOutLayersNames();
        }
        std::vector<cv::Mat> outputs;
        outputs.reserve(names.size());
        for (const cv::String& name : names) {
            outputs.push_back(handLandmarkDetector_.forward(name));
        }

        std::vector<const cv::Mat*> coordinateOutputs;
        std::vector<const cv::Mat*> scalarOutputs;
        for (const cv::Mat& output : outputs) {
            if (output.total() == 63U) {
                coordinateOutputs.push_back(&output);
            } else if (output.total() == 1U) {
                scalarOutputs.push_back(&output);
            }
        }
        if (coordinateOutputs.size() != 2U || scalarOutputs.size() != 2U) {
            QStringList descriptions;
            for (std::size_t index = 0; index < outputs.size(); ++index) {
                QStringList dimensions;
                for (int dimension = 0; dimension < outputs[index].dims; ++dimension) {
                    dimensions.append(QString::number(outputs[index].size[dimension]));
                }
                descriptions.append(
                    QStringLiteral("%1=[%2], total=%3")
                        .arg(index < names.size()
                                 ? QString::fromStdString(names[index])
                                 : QStringLiteral("unnamed"),
                             dimensions.join(QStringLiteral("×")))
                        .arg(static_cast<qulonglong>(outputs[index].total())));
            }
            QStringList identityLayers;
            for (const cv::String& layerName : handLandmarkDetector_.getLayerNames()) {
                if (layerName.find("Identity") != cv::String::npos) {
                    identityLayers.append(QString::fromStdString(layerName));
                }
            }
            *failureResult = fail(
                LandmarkFailure::InvalidOutput,
                QStringLiteral("关键点模型输出形状无效；期望两个 1×63 与两个标量输出。实际：%1；可用 Identity 层：%2")
                    .arg(descriptions.join(QStringLiteral("；")),
                         identityLayers.join(QStringLiteral(", "))));
            return false;
        }

        // The official model output order is: screen landmarks, presence,
        // handedness, world landmarks. OpenCV preserves this output-layer order.
        const cv::Mat screen = coordinateOutputs[0]->reshape(1, 1);
        const cv::Mat presenceTensor = scalarOutputs[0]->reshape(1, 1);
        const cv::Mat handednessTensor = scalarOutputs[1]->reshape(1, 1);
        const float presence = probability(presenceTensor.at<float>(0, 0));
        if (presence < options_.minimumPresenceConfidence) {
            *failureResult = fail(
                LandmarkFailure::LowConfidence,
                QStringLiteral("已定位手部，但关键点置信度过低：%1 < %2。请保持手掌完整、正对镜头并改善光线。")
                    .arg(presence, 0, 'f', 3)
                    .arg(options_.minimumPresenceConfidence, 0, 'f', 2));
            return false;
        }

        std::vector<cv::Point2f> cropPoints;
        cropPoints.reserve(21);
        for (int index = 0; index < 21; ++index) {
            cropPoints.emplace_back(screen.at<float>(0, index * 3),
                                    screen.at<float>(0, index * 3 + 1));
            landmarks->depth[static_cast<std::size_t>(index)] =
                screen.at<float>(0, index * 3 + 2) /
                static_cast<float>(kLandmarkInputSize);
        }
        std::vector<cv::Point2f> sourcePoints;
        cv::perspectiveTransform(cropPoints, sourcePoints, cropToSource);
        if (sourcePoints.size() != 21U) {
            *failureResult = fail(LandmarkFailure::InvalidOutput,
                                  QStringLiteral("关键点坐标反变换未产生 21 个点。"));
            return false;
        }
        for (std::size_t index = 0; index < sourcePoints.size(); ++index) {
            if (!isFinite(sourcePoints[index])) {
                *failureResult = fail(LandmarkFailure::InvalidOutput,
                                      QStringLiteral("关键点坐标包含 NaN 或无穷值。"));
                return false;
            }
            landmarks->points[index] = sourcePoints[index];
            landmarks->confidence[index] = presence;
        }

        // The scalar is the probability of class 1 (Left) in the official
        // graph, whose handedness convention assumes a horizontally mirrored
        // input. ImageLoader and OpenCV VideoCapture provide unmirrored frames,
        // so swap the class unless the caller explicitly supplies mirrored
        // pixels. This converts the result to the subject's anatomical side.
        const float modelLeftProbability =
            probability(handednessTensor.at<float>(0, 0));
        const float anatomicalLeftProbability = options_.inputImageMirrored
                                                    ? modelLeftProbability
                                                    : 1.0F - modelLeftProbability;
        landmarks->side = anatomicalLeftProbability >= 0.5F
                              ? HandSide::Left
                              : HandSide::Right;
        landmarks->handednessConfidence =
            std::max(anatomicalLeftProbability,
                     1.0F - anatomicalLeftProbability);
        landmarks->presenceConfidence = presence;
        return true;
    } catch (const cv::Exception& exception) {
        *failureResult = fail(
            LandmarkFailure::InferenceFailed,
            QStringLiteral("21 点关键点推理失败：%1")
                .arg(QString::fromUtf8(exception.what())));
        return false;
    }
}

}  // namespace palmprint::landmark
