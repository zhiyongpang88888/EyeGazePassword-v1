# 手部定位与身份特征

掌部定位使用 Google MediaPipe Hand Landmarker Full FP16。两个 TFLite 模型只负责掌部检测与 21 点定位。掌纹比对使用 LBP、Gabor、HOG。身份嵌入模型未启用，清单中的 active_model 为 null。

[官方文档](https://ai.google.dev/edge/mediapipe/solutions/vision/hand_landmarker) · [模型包版本 1](https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task) · [模型卡](https://storage.googleapis.com/mediapipe-assets/Model%20Card%20Hand%20Tracking%20%28Lite_Full%29%20with%20Fairness%20Oct%202021.pdf) · [Apache License 2.0](../licenses/Apache-2.0.txt)

| 文件 | SHA-256 |
| --- | --- |
| hand_landmarker.task | FBC2A30080C3C557093B5DDFC334698132EB341044CCEE322CCF8BCF3607CDE1 |
| hand_detector.tflite | 945F713BC23570BD4ED60F848C401DC8EAF95713183D43BA14CF12E467D27A7D |
| hand_landmarks_detector.tflite | 6ACDA74AF3FBF40E68265C20C7394B2BAD81A16A481DCD79AD7A081887C3D6B9 |

两个模型文件从官方任务包原样提取。程序从可执行文件旁的 assets/models/landmark/bundle 读取，使用 OpenCV DNN classic CPU。模型输出的 presence 反映整手置信度。
