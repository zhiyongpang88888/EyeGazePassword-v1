package com.example.eyegazepassword

import org.opencv.core.Core
import org.opencv.core.Mat
import org.opencv.core.MatOfRect
import org.opencv.core.Point
import org.opencv.core.Rect
import org.opencv.core.Size
import org.opencv.imgproc.Imgproc
import org.opencv.objdetect.CascadeClassifier
import java.io.File
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.sqrt

/**
 * 视线核心：人脸/人眼/瞳孔 + 眼通道 + 头通道 + 融合 + 自动量程 + 9 点网格标定。
 * 这是桌面端 GazeTracker.cpp 的 Kotlin 移植版（全部使用 OpenCV Java API）。
 */
class GazeTracker {

    companion object {
        const val EYE_STEPS = 9
        const val HEAD_STEPS = 5
        const val CALIB_STEPS = EYE_STEPS + HEAD_STEPS
        const val PREPARE_FRAMES = 30
        const val SETTLE_FRAMES = 15
        const val COLLECT_FRAMES = 40
        const val MIN_SAMPLES = 15
        const val MIN_EYE_SCALE = 0.08
        const val MIN_HEAD_SCALE = 0.012

        const val K_EYE_WEIGHT = 0.55
        const val K_HEAD_WEIGHT = 0.55
        const val K_TRANS_WEIGHT = 0.70
        const val K_POSE_WEIGHT = 0.30
    }

    private var faceCascade: CascadeClassifier? = null
    private var eyeCascade: CascadeClassifier? = null

    val calib = CalibData()
    var controlMode = ControlMode.FUSED
    var poseEnabled = true

    private enum class Phase { IDLE, PREPARE, SETTLE, COLLECT }

    private var phase = Phase.IDLE
    private var calibIndex = 0
    private var phaseFrames = 0
    private var calibFinished = false
    private var calibEyeOk = false
    private var calibHeadOk = false
    private var calibFreezeRef = false
    private val eyeSamples = Array(EYE_STEPS) { ArrayList<Point>() }
    private val headSamples = Array(HEAD_STEPS) { ArrayList<Point>() }

    private var rawEye = Point(0.0, 0.0)
    private var rawHead = Point(0.0, 0.0)

    // 眼通道状态
    private var smoothGaze = Point(0.0, 0.0)
    private var eyeBias = Point(0.0, 0.0)
    private var eyeBiasInit = false
    private var eyeBiasN = 0
    private var framesLostEyes = 0
    private val extX = doubleArrayOf(0.30)
    private val extY = doubleArrayOf(0.30)

    // 头通道状态
    private var headRef = Point(0.0, 0.0)
    private var headRefInit = false
    private var headRefN = 0
    private var poseBias = Point(0.0, 0.0)
    private var poseBiasInit = false
    private var poseBiasN = 0
    private var lastPose = Point(0.0, 0.0)
    private var framesNoPose = 0
    private var smoothHead = Point(0.0, 0.0)
    private val extTx = doubleArrayOf(0.10)
    private val extTy = doubleArrayOf(0.10)
    private val extPx = doubleArrayOf(0.006)
    private val extPy = doubleArrayOf(0.006)

    private var lastCtl = Point(0.0, 0.0)

    fun load(cascadeDir: String): Boolean {
        faceCascade = CascadeClassifier(File(cascadeDir, "haarcascade_frontalface_alt2.xml").absolutePath)
        var eye = CascadeClassifier(File(cascadeDir, "haarcascade_eye_tree_eyeglasses.xml").absolutePath)
        if (eye.empty()) {
            eye = CascadeClassifier(File(cascadeDir, "haarcascade_eye.xml").absolutePath)
        }
        eyeCascade = eye
        return faceCascade?.empty() == false && eye.empty().not()
    }

    fun resetHeadReference() {
        headRefInit = false
        poseBiasInit = false
        eyeBiasInit = false
    }

    // ==================== 主流程 ====================

    fun process(bgr: Mat): TrackResult {
        val res = TrackResult()
        val gray = Mat()
        Imgproc.cvtColor(bgr, gray, Imgproc.COLOR_BGR2GRAY)
        Imgproc.equalizeHist(gray, gray)

        val faceCascadeLocal = faceCascade ?: return res
        val faces = MatOfRect()
        faceCascadeLocal.detectMultiScale(gray, faces, 1.1, 5, 0, Size(80.0, 80.0))
        val faceArr = faces.toArray()
        if (faceArr.isEmpty()) {
            res.gazeEye = smoothGaze
            res.gazeHead = smoothHead
            res.rawEye = rawEye
            res.rawHead = rawHead
            res.gaze = lastCtl
            return res
        }

        res.faceFound = true
        res.faceBox = faceArr[0]

        // 人脸上半部分找眼睛
        val face = res.faceBox
        val upper = Rect(face.x, face.y, face.width, face.height * 55 / 100)
        val upperImg = Mat(gray, upper)
        val eyesMat = MatOfRect()
        val minW = maxOf(8, face.width / 12)
        val minH = maxOf(8, face.height / 14)
        eyeCascade?.detectMultiScale(upperImg, eyesMat, 1.1, 4, 0,
            Size(minW.toDouble(), minH.toDouble()))
        for (e in eyesMat.toArray()) {
            val info = EyeInfo()
            info.box = Rect(e.x + upper.x, e.y + upper.y, e.width, e.height)
            info.pupil = findPupil(gray, info.box)
            res.eyes.add(info)
        }

        // ---------- 眼通道 ----------
        var gx = 0.0
        var gy = 0.0
        var n = 0
        for (e in res.eyes) {
            val p = e.pupil ?: continue
            if (e.box.width < 8 || e.box.height < 8) continue
            val nx = (p.x - (e.box.x + e.box.width * 0.5)) / (e.box.width * 0.5)
            val ny = (p.y - (e.box.y + e.box.height * 0.5)) / (e.box.height * 0.5)
            gx += nx
            gy += ny
            n++
        }

        if (n > 0) {
            framesLostEyes = 0
            rawEye = Point(clamp(gx / n, -1.0, 1.0), clamp(gy / n, -1.0, 1.0))

            if (calib.eyeGridValid) {
                val mapped = mapEyeGrid(calib.eyeGrid, rawEye)
                smoothGaze = blend(smoothGaze, Point(clamp(mapped.x, -1.0, 1.0), clamp(mapped.y, -1.0, 1.0)), 0.4)
            } else if (calib.eyeValid) {
                val ex = (rawEye.x - calib.eyeCenter.x) / maxOf(1e-6, calib.eyeScale.x)
                val ey = (rawEye.y - calib.eyeCenter.y) / maxOf(1e-6, calib.eyeScale.y)
                smoothGaze = blend(smoothGaze, Point(clamp(ex, -1.0, 1.0), clamp(ey, -1.0, 1.0)), 0.4)
            } else {
                if (!eyeBiasInit) {
                    eyeBias = Point(rawEye.x, rawEye.y)
                    eyeBiasInit = true
                    eyeBiasN = 0
                }
                val rate = if (eyeBiasN < 60) 0.05 else 0.0005
                eyeBiasN++
                eyeBias = blend(eyeBias, rawEye, rate)
                val centered = Point(rawEye.x - eyeBias.x, rawEye.y - eyeBias.y)
                val ex = autoRange(centered.x, extX, 0.12, 0.9)
                val ey = autoRange(centered.y, extY, 0.12, 0.9)
                smoothGaze = blend(smoothGaze, Point(ex, ey), 0.4)
            }
        } else {
            framesLostEyes++
            if (framesLostEyes > 15) smoothGaze = scalePoint(smoothGaze, 0.85)
        }
        res.rawEye = Point(rawEye.x, rawEye.y)
        res.gazeEye = Point(smoothGaze.x, smoothGaze.y)

        // ---------- 头通道 ----------
        val head = estimateHead(res)
        res.gazeHead = head.smoothed
        res.rawHead = head.raw
        res.poseFresh = head.poseFresh

        // ---------- 融合 ----------
        val ctl = when (controlMode) {
            ControlMode.EYE_ONLY -> res.gazeEye
            ControlMode.HEAD_ONLY -> res.gazeHead
            ControlMode.FUSED -> Point(
                K_EYE_WEIGHT * res.gazeEye.x + K_HEAD_WEIGHT * res.gazeHead.x,
                K_EYE_WEIGHT * res.gazeEye.y + K_HEAD_WEIGHT * res.gazeHead.y
            )
        }
        val clamped = Point(clamp(ctl.x, -1.0, 1.0), clamp(ctl.y, -1.0, 1.0))
        lastCtl = clamped
        res.gaze = clamped
        return res
    }

    private fun findPupil(gray: Mat, eyeRoi: Rect): Point? {
        val x1 = maxOf(0, eyeRoi.x)
        val y1 = maxOf(0, eyeRoi.y)
        val x2 = minOf(gray.cols(), eyeRoi.x + eyeRoi.width)
        val y2 = minOf(gray.rows(), eyeRoi.y + eyeRoi.height)
        if (x2 - x1 < 8 || y2 - y1 < 8) return null

        val h = y2 - y1
        val inner = Rect(x1, y1 + h * 2 / 10, x2 - x1, h * 8 / 10)
        if (inner.width < 8 || inner.height < 8) return null

        val eye = Mat(gray, inner)
        val blurred = Mat()
        Imgproc.GaussianBlur(eye, blurred, Size(5.0, 5.0), 0.0)
        val bin = Mat()
        Imgproc.threshold(blurred, bin, 0.0, 255.0,
            Imgproc.THRESH_BINARY_INV or Imgproc.THRESH_OTSU)
        val kernel = Imgproc.getStructuringElement(Imgproc.MORPH_ELLIPSE, Size(3.0, 3.0))
        Imgproc.morphologyEx(bin, bin, Imgproc.MORPH_OPEN, kernel)

        val darkRatio = Core.countNonZero(bin).toDouble() / (bin.rows() * bin.cols()).toDouble()
        if (darkRatio < 0.02 || darkRatio > 0.6) return null

        val m = Imgproc.moments(bin, true)
        if (m.m00 < 20.0) return null
        return Point(inner.x + m.m10 / m.m00, inner.y + m.m01 / m.m00)
    }

    private class HeadOut(val smoothed: Point, val raw: Point, val poseFresh: Boolean)

    private fun estimateHead(r: TrackResult): HeadOut {
        var poseFresh = false
        val freeze = calib.headValid || calibFreezeRef
        val fw = maxOf(1.0, r.faceBox.width.toDouble())
        val fh = maxOf(1.0, r.faceBox.height.toDouble())
        val cx = r.faceBox.x + r.faceBox.width * 0.5
        val cy = r.faceBox.y + r.faceBox.height * 0.5

        if (!headRefInit) {
            headRef = Point(cx, cy)
            headRefInit = true
            headRefN = 0
        }
        if (!freeze) {
            val fast = headRefN < 60
            headRefN++
            val rate = if (fast) 0.05 else 0.0035
            headRef = blend(headRef, Point(cx, cy), rate)
        }
        var tx = (cx - headRef.x) / fw
        var ty = (cy - headRef.y) / fh

        var px = 0.0
        var py = 0.0
        if (poseEnabled && r.eyes.size >= 2) {
            val sorted = r.eyes.sortedByDescending { it.box.width }
            val a = sorted[0]
            val b = sorted[1]
            val y0 = a.box.y + a.box.height * 0.5
            val y1 = b.box.y + b.box.height * 0.5
            if (abs(y0 - y1) < 0.35 * fh) {
                val mx = (a.box.x + a.box.width * 0.5 + b.box.x + b.box.width * 0.5) * 0.5
                val my = (y0 + y1) * 0.5
                val rel = Point((mx - cx) / fw, (my - cy) / fh)

                if (!poseBiasInit) {
                    poseBias = Point(rel.x, rel.y)
                    poseBiasInit = true
                    poseBiasN = 0
                }
                if (!freeze) {
                    val fast = poseBiasN < 40
                    poseBiasN++
                    val rate = if (fast) 0.05 else 0.0005
                    poseBias = blend(poseBias, rel, rate)
                }
                lastPose = Point(-(rel.x - poseBias.x), -(rel.y - poseBias.y))
                framesNoPose = 0
                poseFresh = true
            }
        }
        if (!poseFresh) {
            framesNoPose++
            if (framesNoPose > 15) lastPose = scalePoint(lastPose, 0.85)
        }
        px = if (poseEnabled) lastPose.x else 0.0
        py = if (poseEnabled) lastPose.y else 0.0

        val headRaw = Point(
            K_TRANS_WEIGHT * tx + K_POSE_WEIGHT * px,
            K_TRANS_WEIGHT * ty + K_POSE_WEIGHT * py
        )
        rawHead = Point(headRaw.x, headRaw.y)

        if (calib.headValid) {
            val hx = (headRaw.x - calib.headCenter.x) / maxOf(1e-6, calib.headScale.x)
            val hy = (headRaw.y - calib.headCenter.y) / maxOf(1e-6, calib.headScale.y)
            smoothHead = blend(smoothHead, Point(clamp(hx, -1.0, 1.0), clamp(hy, -1.0, 1.0)), 0.45)
        } else {
            tx = autoRange(tx, extTx, 0.10)
            ty = autoRange(ty, extTy, 0.10)
            px = autoRange(px, extPx, 0.006)
            py = autoRange(py, extPy, 0.006)
            val head = Point(K_TRANS_WEIGHT * tx + K_POSE_WEIGHT * px,
                K_TRANS_WEIGHT * ty + K_POSE_WEIGHT * py)
            smoothHead = blend(smoothHead, head, 0.45)
        }
        return HeadOut(Point(smoothHead.x, smoothHead.y), Point(headRaw.x, headRaw.y), poseFresh)
    }

    private fun autoRange(v0: Double, ext: DoubleArray, floorVal: Double, gain: Double = 1.0): Double {
        val v = clamp(v0, -1.0, 1.0)
        ext[0] = maxOf(abs(v), ext[0] * 0.9995)
        ext[0] = maxOf(ext[0], floorVal)
        return clamp(v / ext[0] * gain, -1.0, 1.0)
    }

    // ==================== 9 点网格映射 ====================

    private fun mapAxis3(v: Double, k0: Double, k1: Double, k2: Double): Double {
        val eps = 1e-4
        val t: Double
        if (abs(k1 - k0) > eps && v <= k1) {
            t = (v - k0) / (k1 - k0)
        } else if (abs(k2 - k1) > eps) {
            t = (v - k1) / (k2 - k1)
        } else {
            return 0.0
        }
        return if (v <= k1) clamp(-1.0 + t, -1.0, 1.0) else clamp(t, -1.0, 1.0)
    }

    private fun mapEyeGrid(g: Array<Point>, raw: Point): Point {
        var inResid = Double.MAX_VALUE
        var outResid = Double.MAX_VALUE
        var inG = Point(0.0, 0.0)
        var outG = Point(0.0, 0.0)

        for (r in 0 until 2) {
            for (c in 0 until 2) {
                val p00 = g[r * 3 + c]
                val p01 = g[r * 3 + c + 1]
                val p10 = g[(r + 1) * 3 + c]
                val p11 = g[(r + 1) * 3 + c + 1]

                val bx = p01.x - p00.x
                val by = p01.y - p00.y
                val cx = p10.x - p00.x
                val cy = p10.y - p00.y
                val dx = p11.x - p01.x - p10.x + p00.x
                val dy = p11.y - p01.y - p10.y + p00.y

                var u = 0.5
                var v = 0.5
                for (it in 0 until 8) {
                    val qx = p00.x + bx * u + cx * v + dx * u * v
                    val qy = p00.y + by * u + cy * v + dy * u * v
                    val ex = qx - raw.x
                    val ey = qy - raw.y
                    val jux = bx + dx * v
                    val juy = by + dy * v
                    val jvx = cx + dx * u
                    val jvy = cy + dy * u
                    val det = jux * jvy - jvx * juy
                    if (abs(det) < 1e-8) break
                    val du = (-ex * jvy + jvx * ey) / det
                    val dv = (-jux * ey + ex * juy) / det
                    u += du
                    v += dv
                    if (abs(du) + abs(dv) < 1e-5) break
                }

                val inside = u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0
                val uc = clamp(u, 0.0, 1.0)
                val vc = clamp(v, 0.0, 1.0)
                val qx = p00.x + bx * uc + cx * vc + dx * uc * vc
                val qy = p00.y + by * uc + cy * vc + dy * uc * vc
                val resid = hypot(qx - raw.x, qy - raw.y)
                val gx = c + uc - 1.0
                val gy = r + vc - 1.0

                if (inside) {
                    if (resid < inResid) { inResid = resid; inG = Point(gx, gy) }
                } else if (resid < outResid) {
                    outResid = resid; outG = Point(gx, gy)
                }
            }
        }

        if (inResid < Double.MAX_VALUE) return Point(clamp(inG.x, -1.0, 1.0), clamp(inG.y, -1.0, 1.0))
        if (outResid < Double.MAX_VALUE) return Point(clamp(outG.x, -1.0, 1.0), clamp(outG.y, -1.0, 1.0))

        val colX = DoubleArray(3) { c ->
            (g[c].x + g[3 + c].x + g[6 + c].x) / 3.0
        }
        val rowY = DoubleArray(3) { r ->
            (g[r * 3].y + g[r * 3 + 1].y + g[r * 3 + 2].y) / 3.0
        }
        return Point(mapAxis3(raw.x, colX[0], colX[1], colX[2]),
            mapAxis3(raw.y, rowY[0], rowY[1], rowY[2]))
    }

    // ==================== 标定状态机 ====================

    fun isCalibrating(): Boolean = phase != Phase.IDLE
    fun calibHeadPhase(): Boolean = calibIndex >= EYE_STEPS
    fun calibPreparing(): Boolean = phase == Phase.PREPARE
    fun calibLastEyeOk(): Boolean = calibEyeOk
    fun calibLastHeadOk(): Boolean = calibHeadOk

    fun calibStep(): Int {
        var i = calibIndex
        if (i >= EYE_STEPS) i -= EYE_STEPS
        return if (i < 0) 0 else i
    }

    fun calibTotal(): Int = if (calibHeadPhase()) HEAD_STEPS else EYE_STEPS

    fun calibProgress(): Double = when (phase) {
        Phase.COLLECT -> minOf(1.0, phaseFrames.toDouble() / COLLECT_FRAMES)
        Phase.IDLE -> 1.0
        else -> 0.0
    }

    fun calibTargetCell(): Pair<Int, Int> {
        if (calibIndex < EYE_STEPS) {
            val i = maxOf(0, calibIndex)
            return Pair(i / 3, i % 3)
        }
        val cells = arrayOf(
            Pair(1, 1), Pair(1, 0), Pair(1, 2), Pair(0, 1), Pair(2, 1)
        )
        val i = (calibIndex - EYE_STEPS).coerceIn(0, HEAD_STEPS - 1)
        return cells[i]
    }

    fun consumeCalibFinished(): Boolean {
        val f = calibFinished
        calibFinished = false
        return f
    }

    fun startCalibration() {
        phase = Phase.PREPARE
        calibIndex = 0
        phaseFrames = 0
        calibFinished = false
        calibEyeOk = false
        calibHeadOk = false
        calibFreezeRef = false
        for (i in 0 until EYE_STEPS) eyeSamples[i].clear()
        for (i in 0 until HEAD_STEPS) headSamples[i].clear()
        smoothGaze = Point(0.0, 0.0)
        smoothHead = Point(0.0, 0.0)
        lastCtl = Point(0.0, 0.0)
    }

    fun cancelCalibration() {
        val wasRunning = isCalibrating()
        phase = Phase.IDLE
        calibIndex = 0
        phaseFrames = 0
        calibFinished = false
        calibFreezeRef = false
        for (i in 0 until EYE_STEPS) eyeSamples[i].clear()
        for (i in 0 until HEAD_STEPS) headSamples[i].clear()
        if (wasRunning && (!calib.eyeValid || !calib.headValid)) resetUncalibratedRefs()
    }

    fun clearCalibration() {
        calib.copyFrom(CalibData())
        calibEyeOk = false
        calibHeadOk = false
        cancelCalibration()
        resetHeadReference()
        extX[0] = 0.30; extY[0] = 0.30
        extTx[0] = 0.10; extTy[0] = 0.10
        extPx[0] = 0.006; extPy[0] = 0.006
        smoothGaze = Point(0.0, 0.0)
        smoothHead = Point(0.0, 0.0)
        lastCtl = Point(0.0, 0.0)
    }

    fun recenterCalibration() {
        if (calib.eyeGridValid) {
            val deltaX = rawEye.x - calib.eyeCenter.x
            val deltaY = rawEye.y - calib.eyeCenter.y
            for (i in 0 until 9) {
                calib.eyeGrid[i] = Point(calib.eyeGrid[i].x + deltaX, calib.eyeGrid[i].y + deltaY)
            }
            calib.eyeCenter = Point(rawEye.x, rawEye.y)
        } else if (calib.eyeValid) {
            calib.eyeCenter = Point(rawEye.x, rawEye.y)
        }
        if (calib.headValid) calib.headCenter = Point(rawHead.x, rawHead.y)
        resetUncalibratedRefs()
        smoothGaze = Point(0.0, 0.0)
        smoothHead = Point(0.0, 0.0)
        lastCtl = Point(0.0, 0.0)
    }

    fun updateCalibration(eye: Point, head: Point, eyeOk: Boolean, headOk: Boolean) {
        if (phase == Phase.IDLE) return

        if (phase == Phase.PREPARE) {
            phaseFrames++
            if (phaseFrames >= PREPARE_FRAMES) {
                resetUncalibratedRefs()
                phase = Phase.SETTLE
                phaseFrames = 0
            }
            return
        }
        if (phase == Phase.SETTLE) {
            phaseFrames++
            if (phaseFrames >= SETTLE_FRAMES) {
                phase = Phase.COLLECT
                phaseFrames = 0
            }
            return
        }

        if (calibIndex < EYE_STEPS) {
            if (eyeOk) eyeSamples[calibIndex].add(Point(eye.x, eye.y))
        } else {
            val hi = calibIndex - EYE_STEPS
            if (headOk && hi in 0 until HEAD_STEPS) headSamples[hi].add(Point(head.x, head.y))
        }

        phaseFrames++
        if (phaseFrames < COLLECT_FRAMES) return

        calibIndex++
        phaseFrames = 0
        if (calibIndex == EYE_STEPS) {
            calibFreezeRef = true
        }
        if (calibIndex >= CALIB_STEPS) {
            finishCalibration()
            phase = Phase.IDLE
            calibIndex = 0
            calibFinished = true
            calibFreezeRef = false
        } else {
            phase = Phase.SETTLE
        }
    }

    private fun finishCalibration() {
        val nd = calib.copy()
        calibEyeOk = false
        calibHeadOk = false

        // 眼：9 点网格
        if (eyeSamples.all { it.size >= MIN_SAMPLES }) {
            val meds = Array(EYE_STEPS) { medianPoint(eyeSamples[it]) }
            val xs = meds.map { it.x }
            val ys = meds.map { it.y }
            val spreadX = (xs.maxOrNull() ?: 0.0) - (xs.minOrNull() ?: 0.0)
            val spreadY = (ys.maxOrNull() ?: 0.0) - (ys.minOrNull() ?: 0.0)
            if (spreadX >= MIN_EYE_SCALE * 2 || spreadY >= MIN_EYE_SCALE * 2) {
                nd.eyeValid = true
                nd.eyeCenter = Point(meds[4].x, meds[4].y)
                nd.eyeScale = Point(
                    maxOf(spreadX / 2, MIN_EYE_SCALE),
                    maxOf(spreadY / 2, MIN_EYE_SCALE)
                )
                var scatterSum = 0.0
                for (i in 0 until EYE_STEPS) scatterSum += sampleScatter(eyeSamples[i], meds[i])
                val sc = scatterSum / EYE_STEPS
                nd.eyeRms = sc / maxOf(1e-4, maxOf(nd.eyeScale.x, nd.eyeScale.y))
                if (gridSane(meds) && nd.eyeRms <= 0.80) {
                    nd.eyeGridValid = true
                    for (i in 0 until EYE_STEPS) nd.eyeGrid[i] = Point(meds[i].x, meds[i].y)
                } else {
                    nd.eyeGridValid = false
                }
                calibEyeOk = true
            }
        }

        // 头：5 点 center/scale
        if (headSamples.all { it.size >= MIN_SAMPLES }) {
            val m = Array(HEAD_STEPS) { medianPoint(headSamples[it]) }
            val sx = maxOf(abs(m[1].x - m[0].x), abs(m[2].x - m[0].x))
            val sy = maxOf(abs(m[3].y - m[0].y), abs(m[4].y - m[0].y))
            if (sx >= MIN_HEAD_SCALE || sy >= MIN_HEAD_SCALE) {
                nd.headValid = true
                nd.headCenter = Point(m[0].x, m[0].y)
                nd.headScale = Point(maxOf(sx, MIN_HEAD_SCALE), maxOf(sy, MIN_HEAD_SCALE))
                calibHeadOk = true
            }
        }

        calib.copyFrom(nd)
        smoothGaze = Point(0.0, 0.0)
        smoothHead = Point(0.0, 0.0)
        lastCtl = Point(0.0, 0.0)
    }

    private fun resetUncalibratedRefs() {
        if (!calib.eyeValid) eyeBiasInit = false
        if (!calib.headValid) {
            headRefInit = false
            poseBiasInit = false
        }
    }

    private fun medianPoint(v: List<Point>): Point {
        if (v.isEmpty()) return Point(0.0, 0.0)
        val xs = v.map { it.x }.sorted()
        val ys = v.map { it.y }.sorted()
        return Point(medianValue(xs), medianValue(ys))
    }

    private fun medianValue(sorted: List<Double>): Double {
        if (sorted.isEmpty()) return 0.0
        val mid = sorted.size / 2
        return if (sorted.size % 2 == 0) 0.5 * (sorted[mid] + sorted[mid - 1]) else sorted[mid]
    }

    private fun sampleScatter(v: List<Point>, med: Point): Double {
        if (v.isEmpty()) return 0.0
        var acc = 0.0
        for (p in v) {
            val dx = p.x - med.x
            val dy = p.y - med.y
            acc += dx * dx + dy * dy
        }
        return sqrt(acc / v.size)
    }
}
