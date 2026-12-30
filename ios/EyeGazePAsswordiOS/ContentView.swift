//
//  ContentView.swift
//  EyeGazePasswordiOS
//
//  Created by 嘻嘻 on 2026/12/30.
//

import SwiftUI
import UIKit
import AVFoundation
import Vision
import Combine

final class GazeCameraManager: NSObject, ObservableObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    let session = AVCaptureSession()
    private let queue = DispatchQueue(label: "eyegaze.camera.queue")
    private let videoOutput = AVCaptureVideoDataOutput()
    private var isConfigured = false

    @Published var faceFound = false
    @Published var faceBox: CGRect = .zero
    @Published var leftPupil: CGPoint? = nil
    @Published var rightPupil: CGPoint? = nil
    @Published var gaze: CGPoint = .zero
    @Published var rawGaze: CGPoint = .zero
    @Published var eyeCount = 0
    @Published var pupilCount = 0
    @Published var currentCell = 0
    @Published var dwellProgress: Double = 0
    @Published var lastPickedCell = 0
    @Published var pickCount = 0

    @Published var invertX = false
    @Published var invertY = false

    private var smoothX: CGFloat = 0
    private var smoothY: CGFloat = 0

    private var zeroRawX: CGFloat = 0
    private var zeroRawY: CGFloat = 0
    private var zeroSamples: [(CGFloat, CGFloat)] = []
    private var isZeroed = false

    private var extX: CGFloat = 0.12
    private var extY: CGFloat = 0.12

    private var candidateCell = 0
    private var candidateAccum: Double = 0
    private var lastFrameTime: Date? = nil
    private let dwellSeconds: Double = 0.70

    func start() {
        AVCaptureDevice.requestAccess(for: .video) { [weak self] granted in
            guard let self = self, granted else { return }
            self.queue.async {
                if !self.isConfigured { self.configure() }
                if !self.session.isRunning { self.session.startRunning() }
            }
        }
    }

    func stop() {
        queue.async {
            if self.session.isRunning { self.session.stopRunning() }
        }
    }

    func recenter() {
        queue.async {
            self.isZeroed = false
            self.zeroSamples.removeAll()
            self.zeroRawX = 0
            self.zeroRawY = 0
            self.extX = 0.12
            self.extY = 0.12
            self.smoothX = 0
            self.smoothY = 0
            self.candidateCell = 0
            self.candidateAccum = 0
        }
    }

    private func configure() {
        session.beginConfiguration()
        session.sessionPreset = .high
        guard let device = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: .front),
              let input = try? AVCaptureDeviceInput(device: device),
              session.canAddInput(input) else {
            session.commitConfiguration()
            return
        }
        session.addInput(input)

        videoOutput.setSampleBufferDelegate(self, queue: queue)
        videoOutput.alwaysDiscardsLateVideoFrames = true
        if session.canAddOutput(videoOutput) { session.addOutput(videoOutput) }

        if let conn = videoOutput.connection(with: .video) {
            if conn.isVideoMirroringSupported { conn.isVideoMirrored = true }
            if #available(iOS 17.0, *) {
                if conn.isVideoRotationAngleSupported(90) { conn.videoRotationAngle = 90 }
            } else {
                if conn.isVideoOrientationSupported { conn.videoOrientation = .portrait }
            }
        }
        session.commitConfiguration()
        isConfigured = true
    }

    private func regionInfo(_ region: VNFaceLandmarkRegion2D?, box: CGRect)
        -> (center: CGPoint, w: CGFloat, h: CGFloat)? {
        guard let pts = region?.normalizedPoints, !pts.isEmpty else { return nil }
        var minX = CGFloat.greatestFiniteMagnitude
        var maxX = -CGFloat.greatestFiniteMagnitude
        var minY = CGFloat.greatestFiniteMagnitude
        var maxY = -CGFloat.greatestFiniteMagnitude
        var sumX: CGFloat = 0
        var sumY: CGFloat = 0
        for p in pts {
            minX = min(minX, p.x); maxX = max(maxX, p.x)
            minY = min(minY, p.y); maxY = max(maxY, p.y)
            sumX += p.x; sumY += p.y
        }
        let n = CGFloat(pts.count)
        let cx = box.minX + (sumX / n) * box.width
        let cy = box.minY + (sumY / n) * box.height
        let w = max((maxX - minX) * box.width, 0.005)
        let h = max((maxY - minY) * box.height, 0.005)
        return (CGPoint(x: cx, y: cy), w, h)
    }

    private func pupilPoint(_ region: VNFaceLandmarkRegion2D?, box: CGRect) -> CGPoint? {
        guard let pts = region?.normalizedPoints, let p = pts.first else { return nil }
        return CGPoint(x: box.minX + p.x * box.width,
                       y: box.minY + p.y * box.height)
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer, from connection: AVCaptureConnection) {
        guard let pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer) else { return }

        let now = Date()
        let dt: Double
        if let last = lastFrameTime {
            dt = min(0.1, max(0.001, now.timeIntervalSince(last)))
        } else {
            dt = 1.0 / 30.0
        }
        lastFrameTime = now

        let request = VNDetectFaceLandmarksRequest()
        let handler = VNImageRequestHandler(cvPixelBuffer: pixelBuffer, orientation: .up, options: [:])
        do { try handler.perform([request]) } catch { return }

        guard let face = request.results?.first else {
            DispatchQueue.main.async {
                self.faceFound = false
                self.leftPupil = nil
                self.rightPupil = nil
                self.eyeCount = 0
                self.pupilCount = 0
                self.currentCell = 0
                self.dwellProgress = 0
            }
            return
        }

        let box = face.boundingBox
        let lm = face.landmarks

        let lp = pupilPoint(lm?.leftPupil, box: box)
        let rp = pupilPoint(lm?.rightPupil, box: box)
        let leftEye = regionInfo(lm?.leftEye, box: box)
        let rightEye = regionInfo(lm?.rightEye, box: box)

        var eyeOffsets: [(CGFloat, CGFloat)] = []

        if let p = lp, let eye = leftEye {
            let ox = (p.x - eye.center.x) / max(eye.w * 0.5, 0.01)
            let oy = (p.y - eye.center.y) / max(eye.h * 0.5, 0.01)
            eyeOffsets.append((ox, oy))
        }
        if let p = rp, let eye = rightEye {
            let ox = (p.x - eye.center.x) / max(eye.w * 0.5, 0.01)
            let oy = (p.y - eye.center.y) / max(eye.h * 0.5, 0.01)
            eyeOffsets.append((ox, oy))
        }

        var rawX: CGFloat = 0
        var rawY: CGFloat = 0

        if !eyeOffsets.isEmpty {
            rawX = eyeOffsets.map { $0.0 }.reduce(0, +) / CGFloat(eyeOffsets.count)
            rawY = eyeOffsets.map { $0.1 }.reduce(0, +) / CGFloat(eyeOffsets.count)
        } else {
            rawX = (box.midX - 0.5) * 2.0
            rawY = (box.midY - 0.5) * 2.0
        }

        rawX += (box.midX - 0.5) * 2.0 * 0.15
        rawY += (box.midY - 0.5) * 2.0 * 0.15

        if invertX { rawX = -rawX }
        if invertY { rawY = -rawY }

        if !isZeroed {
            if eyeOffsets.count >= 1 {
                zeroSamples.append((rawX, rawY))
                if zeroSamples.count >= 20 {
                    zeroRawX = zeroSamples.map { $0.0 }.reduce(0, +) / CGFloat(zeroSamples.count)
                    zeroRawY = zeroSamples.map { $0.1 }.reduce(0, +) / CGFloat(zeroSamples.count)
                    isZeroed = true
                }
            }
        }

        let centeredX = rawX - zeroRawX
        let centeredY = rawY - zeroRawY

        extX = min(0.45, max(0.06, max(abs(centeredX), extX * 0.9995)))
        extY = min(0.35, max(0.06, max(abs(centeredY), extY * 0.9995)))

        var nx = centeredX / max(extX, 0.06) * 1.15
        var ny = centeredY / max(extY, 0.06) * 1.45
        nx = max(-1, min(1, nx))
        ny = max(-1, min(1, ny))

        smoothX = smoothX * 0.55 + nx * 0.45
        smoothY = smoothY * 0.55 + ny * 0.45

        let gx = smoothX
        let gy = smoothY

        let deadX: CGFloat = 0.20
        let deadY: CGFloat = 0.18
        let col = gx < -deadX ? 0 : (gx > deadX ? 2 : 1)
        let row = gy > deadY ? 0 : (gy < -deadY ? 2 : 1)
        let cell = row * 3 + col + 1

        let valid = (eyeOffsets.count >= 1) || (lp != nil) || (rp != nil)

        var picked = 0
        var progress: Double = 0

        if valid {
            if cell != candidateCell {
                candidateCell = cell
                candidateAccum = 0
            }
            if cell > 0 {
                candidateAccum += dt
                progress = min(1.0, candidateAccum / dwellSeconds)
                if candidateAccum >= dwellSeconds {
                    picked = cell
                    candidateAccum = 0
                    progress = 0
                }
            }
        }

        DispatchQueue.main.async {
            self.faceFound = true
            self.faceBox = box
            self.leftPupil = lp
            self.rightPupil = rp
            self.eyeCount = (lm?.leftEye != nil ? 1 : 0) + (lm?.rightEye != nil ? 1 : 0)
            self.pupilCount = (lp != nil ? 1 : 0) + (rp != nil ? 1 : 0)
            self.rawGaze = CGPoint(x: rawX, y: rawY)
            self.gaze = CGPoint(x: gx, y: gy)
            self.currentCell = cell
            self.dwellProgress = progress
            if picked > 0 {
                self.lastPickedCell = picked
                self.pickCount += 1
            }
        }
    }
}

final class PreviewView: UIView {
    override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
    var previewLayer: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }
}

struct CameraPreview: UIViewRepresentable {
    let session: AVCaptureSession
    func makeUIView(context: Context) -> PreviewView {
        let v = PreviewView()
        v.previewLayer.session = session
        v.previewLayer.videoGravity = .resizeAspectFill
        return v
    }
    func updateUIView(_ uiView: PreviewView, context: Context) {}
}

struct ContentView: View {
    private let demoPassword = "5555"

    @StateObject private var camera = GazeCameraManager()
    @State private var passwordMode = false
    @State private var entered = ""
    @State private var statusMessage = "正对手机取零，密码模式下盯 5 约 0.7 秒"
    @State private var showKeypad = false

    private func inputDigit(_ n: Int) {
        guard passwordMode, entered.count < 4 else { return }
        entered += "\(n)"
        if entered.count == 4 {
            statusMessage = (entered == demoPassword) ? "ACCESS GRANTED" : "WRONG PASSWORD"
        } else {
            statusMessage = "Input: \(entered)"
        }
    }

    var body: some View {
        GeometryReader { geo in
            ZStack {
                CameraPreview(session: camera.session).ignoresSafeArea()
                Color.black.opacity(0.15).ignoresSafeArea()

                if camera.faceFound {
                    let b = camera.faceBox
                    let rect = CGRect(x: b.minX * geo.size.width,
                                      y: (1 - b.maxY) * geo.size.height,
                                      width: b.width * geo.size.width,
                                      height: b.height * geo.size.height)
                    Rectangle().stroke(Color.yellow, lineWidth: 2)
                        .frame(width: rect.width, height: rect.height)
                        .position(x: rect.midX, y: rect.midY)

                    if let lp = camera.leftPupil {
                        Circle().fill(Color.red).frame(width: 8, height: 8)
                            .position(x: lp.x * geo.size.width, y: (1 - lp.y) * geo.size.height)
                    }
                    if let rp = camera.rightPupil {
                        Circle().fill(Color.red).frame(width: 8, height: 8)
                            .position(x: rp.x * geo.size.width, y: (1 - rp.y) * geo.size.height)
                    }
                }

                let vx = geo.size.width * 0.5 + camera.gaze.x * geo.size.width * 0.35
                let vy = geo.size.height * 0.5 - camera.gaze.y * geo.size.height * 0.30
                Circle().fill(Color.cyan).frame(width: 10, height: 10).position(x: vx, y: vy)

                VStack {
                    Spacer()
                    VStack(spacing: 4) {
                        ForEach(0..<3, id: \.self) { r in
                            HStack(spacing: 4) {
                                ForEach(0..<3, id: \.self) { c in
                                    let n = r * 3 + c + 1
                                    let hot = camera.currentCell == n
                                    ZStack(alignment: .topLeading) {
                                        Rectangle()
                                            .fill(hot ? Color.green.opacity(0.55) : Color.black.opacity(0.4))
                                            .overlay(Rectangle().stroke(hot ? Color.green : Color.gray, lineWidth: 2))
                                        Text("\(n)")
                                            .font(.system(size: 32, weight: .bold))
                                            .foregroundColor(hot ? .green : .white)
                                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                                        if hot {
                                            GeometryReader { g in
                                                Rectangle().fill(Color.yellow)
                                                    .frame(width: g.size.width * CGFloat(camera.dwellProgress), height: 6)
                                            }.frame(height: 6)
                                        }
                                    }
                                    .frame(width: 82, height: 82)
                                }
                            }
                        }
                    }
                    .padding(8)
                    .background(Color.black.opacity(0.28))
                    .cornerRadius(12)
                    Spacer()
                }

                VStack(alignment: .leading, spacing: 3) {
                    Text("Face:\(camera.faceFound ? "OK" : "No") Eyes:\(camera.eyeCount) Pupils:\(camera.pupilCount)")
                        .font(.caption2).foregroundColor(.green)
                    Text(String(format: "gaze=(%.2f, %.2f) cell=%d", camera.gaze.x, camera.gaze.y, camera.currentCell))
                        .font(.caption2).foregroundColor(.yellow)
                    Text(String(format: "raw=(%.2f, %.2f)", camera.rawGaze.x, camera.rawGaze.y))
                        .font(.caption2).foregroundColor(.orange)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                .padding(10)

                VStack(spacing: 6) {
                    Spacer()
                    Text(passwordMode ? "Mode: PASSWORD (demo 5555)" : "Mode: GAZE DEMO")
                        .font(.headline).foregroundColor(.white)
                    Text(statusMessage).font(.subheadline).foregroundColor(.cyan)
                    Text("PIN: " + String(repeating: "*", count: entered.count) + String(repeating: "_", count: max(0, 4 - entered.count)))
                        .font(.title3).foregroundColor(.yellow)

                    if showKeypad {
                        VStack(spacing: 4) {
                            ForEach(0..<3, id: \.self) { r in
                                HStack(spacing: 4) {
                                    ForEach(0..<3, id: \.self) { c in
                                        let n = r * 3 + c + 1
                                        Button("\(n)") { inputDigit(n) }
                                            .frame(width: 42, height: 32)
                                            .background(Color.black.opacity(0.5))
                                            .foregroundColor(.white)
                                            .cornerRadius(6)
                                    }
                                }
                            }
                        }
                        .padding(6)
                        .background(Color.black.opacity(0.25))
                        .cornerRadius(8)
                    }

                    HStack(spacing: 8) {
                        Button("Switch") {
                            passwordMode.toggle()
                            entered = ""
                            statusMessage = passwordMode ? "盯 5 连续输入 4 次" : "GAZE DEMO"
                        }
                        Button("Clear") { entered = ""; statusMessage = "Cleared" }
                        Button("Recenter") { camera.recenter(); statusMessage = "看屏幕中央重新取零" }
                    }
                    .buttonStyle(.borderedProminent)
                    .font(.caption)

                    HStack(spacing: 8) {
                        Button("Flip X") { camera.invertX.toggle() }
                        Button("Flip Y") { camera.invertY.toggle() }
                        Button("Keypad") { showKeypad.toggle() }
                    }
                    .buttonStyle(.bordered)
                    .font(.caption)
                }
                .padding(.bottom, 14)
            }
        }
        .onAppear { camera.start() }
        .onDisappear { camera.stop() }
        .onChange(of: camera.pickCount) { _, _ in
            let cell = camera.lastPickedCell
            if passwordMode {
                inputDigit(cell)
            } else {
                statusMessage = "GAZE selected: \(cell)"
            }
        }
    }
}
