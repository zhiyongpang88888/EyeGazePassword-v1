package com.example.eyegazepassword

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.os.Bundle
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView
import org.opencv.android.CameraBridgeViewBase
import org.opencv.android.CameraBridgeViewBase.CvCameraViewFrame
import org.opencv.android.JavaCameraView
import org.opencv.android.OpenCVLoader
import org.opencv.core.Core
import org.opencv.core.Mat
import org.opencv.core.Point
import org.opencv.core.Rect
import org.opencv.core.Scalar
import org.opencv.core.Size
import org.opencv.imgproc.Imgproc
import java.io.File
import java.util.Locale

/**
 * Android 版眼神密码：
 * JavaCameraView 取帧 -> GazeTracker（Kotlin 重写的眼/头双通道 + 9 点标定）
 * -> DwellSelector（防抖/驻留/眨眼确认）-> 九宫格 + 密码。
 *
 * 横屏 + 前置摄像头 + 镜像，与桌面端"所见即所得"的九宫格约定一致。
 */
class MainActivity : Activity(), CameraBridgeViewBase.CvCameraViewListener2 {

    companion object {
        private const val REQ_CAMERA = 1001
    }

    private lateinit var cameraView: JavaCameraView
    private lateinit var statusView: TextView

    private val tracker = GazeTracker()
    private val dwell = DwellSelector()
    private val gate = PasswordGate()
    private val lock = Any()

    private var cameraEnabled = false
    private var passwordMode = false
    private var message = ""
    private var postCalibCooldown = 0
    private var lastFrameNanos = System.nanoTime()
    private var lastStatusMs = 0L

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        if (!OpenCVLoader.initLocal()) {
            showFatal("OpenCV 初始化失败")
            return
        }

        val cascadeDir = installCascades()
        val loaded = tracker.load(cascadeDir)
        CalibrationStore.load(this)?.let { tracker.calib.copyFrom(it) }

        buildUi()
        if (!loaded) message = "级联分类器加载失败"
        updateStatus()

        if (hasCameraPermission()) startCamera()
        else requestPermissions(arrayOf(Manifest.permission.CAMERA), REQ_CAMERA)
    }

    private fun showFatal(text: String) {
        val tv = TextView(this).apply {
            this.text = text
            textSize = 18f
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.BLACK)
            gravity = Gravity.CENTER
            setPadding(32, 32, 32, 32)
        }
        setContentView(tv)
    }

    private fun hasCameraPermission(): Boolean =
        checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED

    private fun startCamera() {
        if (cameraEnabled || !::cameraView.isInitialized) return
        cameraView.setCameraPermissionGranted()
        cameraView.enableView()
        cameraEnabled = true
    }

    override fun onResume() {
        super.onResume()
        if (hasCameraPermission()) startCamera()
    }

    override fun onPause() {
        super.onPause()
        if (::cameraView.isInitialized) {
            cameraView.disableView()
            cameraEnabled = false
        }
    }

    override fun onDestroy() {
        if (::cameraView.isInitialized) cameraView.disableView()
        super.onDestroy()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_CAMERA) {
            if (grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED) {
                startCamera()
            } else {
                message = "需要相机权限：请在系统设置中允许"
                updateStatus()
            }
        }
    }

    // ==================== UI ====================

    private fun buildUi() {
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.BLACK)
        }

        statusView = TextView(this).apply {
            setTextColor(Color.WHITE)
            textSize = 14f
            setShadowLayer(4f, 1f, 1f, Color.BLACK)
            setPadding(28, 18, 28, 12)
        }
        root.addView(statusView, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ))

        cameraView = JavaCameraView(this, null).apply {
            setCameraIndex(1)   // 前置摄像头；多数机型 1 = front
            setCvCameraViewListener(this@MainActivity)
        }
        // 相机占满中间剩余空间；九宫格画在相机帧上，控件在下方，互不遮挡
        root.addView(cameraView, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            0,
            1f
        ))

        val controls = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(28, 14, 28, 22)
            setBackgroundColor(Color.parseColor("#99000000"))
        }

        addButtonRow(
            controls,
            makeButton("演示/密码") {
                passwordMode = !passwordMode
                gate.clear()
                message = if (passwordMode) "密码模式（演示密码 1234）" else "视线演示模式"
                updateStatus()
            },
            makeButton("开始标定") {
                synchronized(lock) {
                    if (!tracker.isCalibrating()) {
                        tracker.startCalibration()
                        dwell.reset()
                    }
                }
                message = "标定中：先 9 点眼，再 5 点头"
                updateStatus()
            },
            makeButton("取消标定") {
                synchronized(lock) {
                    tracker.cancelCalibration()
                    dwell.reset()
                }
                message = "已取消标定"
                updateStatus()
            },
            makeButton("清除标定") {
                synchronized(lock) {
                    tracker.clearCalibration()
                    dwell.reset()
                }
                CalibrationStore.clear(this)
                message = "已清除标定，回到自动量程"
                updateStatus()
            }
        )

        addButtonRow(
            controls,
            makeButton("切换滤波") {
                synchronized(lock) { dwell.filterMode = dwell.filterMode.next }
                updateStatus()
            },
            makeButton("眨眼开关") {
                synchronized(lock) { dwell.blinkEnabled = !dwell.blinkEnabled }
                updateStatus()
            },
            makeButton("取零位") {
                val c = synchronized(lock) {
                    tracker.recenterCalibration()
                    tracker.calib.copy()
                }
                if (c.eyeValid || c.headValid) CalibrationStore.save(this, c)
                message = "已重新取零位"
                updateStatus()
            },
            makeButton("重置密码") {
                gate.clear()
                message = "密码已清空"
                updateStatus()
            }
        )

        addButtonRow(
            controls,
            makeButton("连接电脑（远程模式）") {
                startActivity(Intent(this@MainActivity, RemoteActivity::class.java))
            },
            makeButton("切换控制：融合/眼/头") {
                val name = synchronized(lock) {
                    tracker.controlMode = when (tracker.controlMode) {
                        ControlMode.FUSED -> ControlMode.EYE_ONLY
                        ControlMode.EYE_ONLY -> ControlMode.HEAD_ONLY
                        ControlMode.HEAD_ONLY -> ControlMode.FUSED
                    }
                    tracker.controlMode.name
                }
                message = "控制模式：$name"
                updateStatus()
            }
        )

        root.addView(controls, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ))

        setContentView(root)
    }

    private fun makeButton(label: String, onClick: () -> Unit): Button {
        return Button(this).apply {
            text = label
            textSize = 11f
            isAllCaps = false
            setOnClickListener { onClick() }
        }
    }

    private fun addButtonRow(parent: LinearLayout, vararg buttons: Button) {
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        for (b in buttons) {
            val lp = LinearLayout.LayoutParams(
                0,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                1f
            )
            lp.marginEnd = 8
            row.addView(b, lp)
        }
        val rowLp = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        )
        rowLp.bottomMargin = 8
        parent.addView(row, rowLp)
    }

    private fun updateStatus() {
        val sb = StringBuilder()
        synchronized(lock) {
            sb.append(if (passwordMode) "PASSWORD" else "GAZE DEMO")
            sb.append("   PIN ").append(gate.mask)
            sb.append("   filter ").append(dwell.filterMode.display)
            sb.append("   blink ").append(if (dwell.blinkEnabled) "on" else "off")
            sb.append("   ctrl ").append(tracker.controlMode.name)

            val calibName = when {
                tracker.calib.eyeGridValid -> "9PT"
                tracker.calib.eyeValid -> "LINEAR"
                tracker.calib.headValid -> "HEAD"
                else -> "AUTO"
            }
            sb.append("   calib ").append(calibName)

            if (tracker.isCalibrating()) {
                sb.append("\nCALIB ")
                sb.append(if (tracker.calibHeadPhase()) "HEAD " else "EYE ")
                sb.append(tracker.calibStep() + 1).append("/").append(tracker.calibTotal())
                sb.append(String.format(Locale.US, "   %.0f%%", tracker.calibProgress() * 100.0))
                if (tracker.calibPreparing()) sb.append("   GET READY")
                else if (tracker.calibHeadPhase()) sb.append("   follow dot with head")
                else sb.append("   keep head still, look at dot")
            } else if (message.isNotEmpty()) {
                sb.append("\n").append(message)
            }
        }
        statusView.text = sb.toString()
    }

    // ==================== 摄像头回调 ====================

    override fun onCameraViewStarted(width: Int, height: Int) {}

    override fun onCameraViewStopped() {}

    override fun onCameraFrame(inputFrame: CvCameraViewFrame): Mat {
        val bgr = Mat()
        Imgproc.cvtColor(inputFrame.rgba(), bgr, Imgproc.COLOR_RGBA2BGR)
        Core.flip(bgr, bgr, 1)   // 镜像，符合照镜子习惯

        var picked = 0
        var blink = false
        var saveNow = false

        val now = System.nanoTime()
        val dt = ((now - lastFrameNanos) / 1e9).coerceIn(1.0 / 120.0, 0.2)
        lastFrameNanos = now

        synchronized(lock) {
            val tr = tracker.process(bgr)

            if (tracker.isCalibrating()) {
                tracker.updateCalibration(tr.rawEye, tr.rawHead, tr.pupilCount > 0, tr.faceFound)
                if (tracker.consumeCalibFinished()) {
                    dwell.reset()
                    postCalibCooldown = 40
                    saveNow = true
                }
            } else {
                if (postCalibCooldown > 0) postCalibCooldown--
                val io = dwell.update(
                    tr.gaze, tr.faceFound, tr.pupilCount,
                    postCalibCooldown <= 0, dt
                )
                tr.gaze = io.gaze
                picked = io.picked
                blink = io.blink
            }

            drawOverlay(bgr, tr)
        }

        if (saveNow) {
            val c = synchronized(lock) { tracker.calib.copy() }
            CalibrationStore.save(this, c)
            runOnUiThread {
                message = if (c.eyeGridValid) "标定完成：9 点网格已启用"
                else if (c.eyeValid || c.headValid) "标定完成（网格被拒/线性）"
                else "标定失败：调整坐姿/光线后重试"
                updateStatus()
            }
        }

        if (picked > 0) {
            runOnUiThread { handlePick(picked, blink) }
        }

        val nowMs = System.currentTimeMillis()
        if (nowMs - lastStatusMs > 200) {
            lastStatusMs = nowMs
            runOnUiThread { updateStatus() }
        }

        val out = Mat()
        Imgproc.cvtColor(bgr, out, Imgproc.COLOR_BGR2RGBA)
        bgr.release()
        return out
    }

    private fun handlePick(digit: Int, blink: Boolean) {
        if (passwordMode) {
            gate.input('0' + digit)
            message = when (gate.state) {
                1 -> "ACCESS GRANTED"
                2 -> "WRONG PASSWORD"
                else -> "INPUT $digit"
            }
        } else {
            message = if (blink) "BLINK CONFIRM $digit" else "GAZE $digit"
        }
        updateStatus()
    }

    // ==================== 绘制 ====================

    private fun drawOverlay(img: Mat, tr: TrackResult) {
        // 人脸 / 眼睛 / 瞳孔
        if (tr.faceFound) {
            Imgproc.rectangle(img, tr.faceBox, Scalar(0.0, 255.0, 255.0), 2)
            for (e in tr.eyes) {
                Imgproc.rectangle(img, e.box, Scalar(255.0, 0.0, 0.0), 1)
                e.pupil?.let { Imgproc.circle(img, it, 3, Scalar(0.0, 0.0, 255.0), -1) }
            }
            val fc = Point(
                tr.faceBox.x + tr.faceBox.width * 0.5,
                tr.faceBox.y + tr.faceBox.height * 0.5
            )
            drawVector(img, fc, tr.gazeEye, tr.faceBox.width, tr.faceBox.height,
                Scalar(0.0, 255.0, 0.0), 2)
            drawVector(img, fc, tr.gazeHead, tr.faceBox.width, tr.faceBox.height,
                Scalar(0.0, 165.0, 255.0), 2)
            drawVector(img, fc, tr.gaze, tr.faceBox.width, tr.faceBox.height,
                Scalar(255.0, 0.0, 255.0), 1)
        } else {
            Imgproc.putText(img, "No face", Point(20.0, 42.0),
                Imgproc.FONT_HERSHEY_SIMPLEX, 0.8, Scalar(0.0, 0.0, 255.0), 2)
        }

        // 九宫格
        val side = minOf(img.cols(), img.rows()) * 0.85
        val ox = ((img.cols() - side) * 0.5).toInt()
        val oy = ((img.rows() - side) * 0.5).toInt()
        val cw = (side / 3.0).toInt()

        val hotR = dwell.currentR
        val hotC = dwell.currentC
        val stable = dwell.isStable

        for (r in 0..2) {
            for (c in 0..2) {
                val rect = Rect(ox + c * cw, oy + r * cw, cw, cw)
                val hot = stable && r == hotR && c == hotC
                val alpha = if (hot) 0.40 else 0.25

                val roi = img.submat(rect)
                val lay = Mat(
                    roi.size(),
                    roi.type(),
                    if (hot) Scalar(0.0, 120.0, 0.0) else Scalar(50.0, 50.0, 50.0)
                )
                Core.addWeighted(lay, alpha, roi, 1.0 - alpha, 0.0, roi)
                lay.release()

                Imgproc.rectangle(
                    img, rect,
                    if (hot) Scalar(0.0, 220.0, 0.0) else Scalar(90.0, 90.0, 90.0),
                    2
                )

                val n = r * 3 + c + 1
                Imgproc.putText(
                    img, n.toString(),
                    Point(rect.x + cw * 0.38, rect.y + cw * 0.63),
                    Imgproc.FONT_HERSHEY_SIMPLEX, 1.6,
                    if (hot) Scalar(0.0, 255.0, 0.0) else Scalar(230.0, 230.0, 230.0),
                    3
                )

                if (hot) {
                    val p = dwell.progressAt(r, c).toDouble() / dwell.dwellFrames
                    if (p > 0.0) {
                        Imgproc.rectangle(
                            img,
                            Rect(rect.x + 2, rect.y + 2,
                                ((rect.width - 4) * p).toInt(), 6),
                            Scalar(0.0, 255.0, 255.0), -1
                        )
                    }
                }
            }
        }

        // 标定目标
        if (tracker.isCalibrating()) {
            val (cr, cc) = tracker.calibTargetCell()
            val rect = Rect(ox + cc * cw, oy + cr * cw, cw, cw)
            Imgproc.rectangle(img, rect, Scalar(0.0, 220.0, 220.0), 3)

            val center = Point(rect.x + cw * 0.5, rect.y + cw * 0.5)
            val radius = (cw * 0.16).toInt()
            Imgproc.circle(img, center, radius, Scalar(0.0, 255.0, 255.0), -1)
            Imgproc.circle(img, center, radius + 12, Scalar(0.0, 200.0, 200.0), 2)

            val p = tracker.calibProgress()
            if (p > 0.001) {
                Imgproc.ellipse(
                    img, center,
                    Size((radius + 24).toDouble(), (radius + 24).toDouble()),
                    0.0, -90.0, -90.0 + 360.0 * p,
                    Scalar(0.0, 255.0, 0.0), 4
                )
            }

            val msg = "CALIBRATION " +
                (if (tracker.calibHeadPhase()) "HEAD " else "EYE ") +
                (tracker.calibStep() + 1) + "/" + tracker.calibTotal()
            Imgproc.putText(img, msg, Point(20.0, img.rows() - 42.0),
                Imgproc.FONT_HERSHEY_SIMPLEX, 0.7, Scalar(0.0, 255.0, 255.0), 2)
        }
    }

    private fun drawVector(
        img: Mat, from: Point, gaze: Point,
        faceW: Int, faceH: Int, color: Scalar, thickness: Int
    ) {
        val tip = Point(
            from.x + gaze.x * 0.45 * faceW,
            from.y + gaze.y * 0.45 * faceH
        )
        Imgproc.line(img, from, tip, color, thickness)
        Imgproc.circle(img, tip, 4, color, -1)
    }

    // ==================== 资源 ====================

    private fun installCascades(): String {
        val dir = File(filesDir, "haarcascades")
        if (!dir.exists()) dir.mkdirs()
        val names = listOf(
            "haarcascade_frontalface_alt2.xml",
            "haarcascade_eye_tree_eyeglasses.xml",
            "haarcascade_eye.xml"
        )
        for (n in names) {
            val out = File(dir, n)
            if (!out.exists() || out.length() == 0L) {
                assets.open("haarcascades/$n").use { input ->
                    out.outputStream().use { output -> input.copyTo(output) }
                }
            }
        }
        return dir.absolutePath
    }
}
