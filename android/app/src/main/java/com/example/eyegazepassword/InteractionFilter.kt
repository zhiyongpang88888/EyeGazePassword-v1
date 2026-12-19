package com.example.eyegazepassword

import org.opencv.core.Point
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.hypot

enum class FilterMode {
    EMA, ONE_EURO, KALMAN;

    val display: String
        get() = when (this) {
            EMA -> "EMA"
            ONE_EURO -> "ONE-EURO"
            KALMAN -> "KALMAN"
        }

    val next: FilterMode
        get() = values()[(ordinal + 1) % values().size]
}

/** 三种可切换滤波：EMA / One-Euro / Kalman（与桌面端 GazeSmoother 对应） */
class GazeSmoother {
    var mode = FilterMode.ONE_EURO

    private var emaInit = false
    private var ema = Point(0.0, 0.0)
    private val emaAlpha = 0.35

    private var oeInit = false
    private var oeX = Point(0.0, 0.0)
    private var oeDx = Point(0.0, 0.0)
    private val oeMinCutoff = 1.0
    private val oeBeta = 0.03
    private val oeDCutoff = 1.0

    private val kx = AxisKalman()
    private val ky = AxisKalman()
    private val kQ = 20.0
    private val kR = 0.0025

    fun reset() {
        emaInit = false
        ema = Point(0.0, 0.0)
        oeInit = false
        oeX = Point(0.0, 0.0)
        oeDx = Point(0.0, 0.0)
        kx.reset()
        ky.reset()
    }

    fun update(x: Point, dt: Double): Point {
        val dtSafe = if (dt > 0.0 && dt < 0.5) dt else 1.0 / 30.0
        return when (mode) {
            FilterMode.EMA -> {
                if (!emaInit) { ema = Point(x.x, x.y); emaInit = true }
                else ema = blend(ema, x, emaAlpha)
                Point(ema.x, ema.y)
            }
            FilterMode.KALMAN -> {
                val xin = Point(clamp(x.x, -1.0, 1.0), clamp(x.y, -1.0, 1.0))
                Point(
                    clamp(kx.update(xin.x, dtSafe, kQ, kR), -1.0, 1.0),
                    clamp(ky.update(xin.y, dtSafe, kQ, kR), -1.0, 1.0)
                )
            }
            FilterMode.ONE_EURO -> oneEuro(x, dtSafe)
        }
    }

    private fun alphaCutoff(cutoff: Double, dt: Double): Double {
        if (cutoff <= 0.0 || dt <= 0.0) return 1.0
        val tau = 1.0 / (2.0 * PI * cutoff)
        return 1.0 / (1.0 + tau / dt)
    }

    private fun oneEuro(x: Point, dt: Double): Point {
        if (!oeInit) {
            oeX = Point(x.x, x.y)
            oeDx = Point(0.0, 0.0)
            oeInit = true
            return Point(x.x, x.y)
        }
        val dx = Point((x.x - oeX.x) / dt, (x.y - oeX.y) / dt)
        val aD = alphaCutoff(oeDCutoff, dt)
        oeDx = blend(oeDx, dx, aD)

        val speed = hypot(oeDx.x, oeDx.y)
        val cutoff = oeMinCutoff + oeBeta * speed
        val a = alphaCutoff(cutoff, dt)
        oeX = blend(oeX, x, a)
        return Point(oeX.x, oeX.y)
    }
}

/** 一维匀速模型卡尔曼（x/y 各一个） */
private class AxisKalman {
    private var pos = 0.0
    private var vel = 0.0
    private var p00 = 1.0
    private var p01 = 0.0
    private var p10 = 0.0
    private var p11 = 1.0
    private var initDone = false

    fun reset() {
        initDone = false
        pos = 0.0
        vel = 0.0
        p00 = 1.0; p11 = 1.0; p01 = 0.0; p10 = 0.0
    }

    fun update(z: Double, dt: Double, q: Double, r: Double): Double {
        if (!initDone) {
            pos = z; vel = 0.0; initDone = true
            p00 = r; p01 = 0.0; p10 = 0.0; p11 = 1.0
            return pos
        }
        val dtSafe = if (dt > 0.0) dt else 1.0 / 30.0

        val np00 = p00 + dtSafe * (p10 + p01) + dtSafe * dtSafe * p11 +
            q * dtSafe * dtSafe * dtSafe / 3.0
        val np01 = p01 + dtSafe * p11 + q * dtSafe * dtSafe / 2.0
        val np10 = p10 + dtSafe * p11 + q * dtSafe * dtSafe / 2.0
        val np11 = p11 + q * dtSafe
        pos += vel * dtSafe

        val s = np00 + r
        val k0 = np00 / s
        val k1 = np10 / s
        val y = z - pos
        pos += k0 * y
        vel += k1 * y

        p00 = (1.0 - k0) * np00
        p01 = (1.0 - k0) * np01
        p10 = np10 - k1 * np00
        p11 = np11 - k1 * np01
        return pos
    }
}

/** 一帧交互判定结果 */
class InteractionOutput {
    var aiming = false
    var r = -1
    var c = -1
    var stable = false
    var picked = 0
    var blink = false
    var progress = 0
    var gaze = Point(0.0, 0.0)
}

/**
 * 凝视/眨眼交互防抖：
 *  平滑 + 迟滞 + 3 帧稳定门 + 驻留 + 眨眼确认 + 选中冷却
 */
class DwellSelector {
    var dwellFrames = 25
    var enterThreshold = 0.38
    var exitThreshold = 0.28
    var idleZone = 0.15
    var blinkEnabled = true
    var minBlinkProgress = 0.35

    private val stableFrames = 3
    private val blinkMinFrames = 2
    private val blinkMaxFrames = 12
    private val cooldownFrames = 8

    private val smoother = GazeSmoother()
    private val progress = Array(3) { IntArray(3) }
    private var curR = -1
    private var curC = -1
    private var candR = -1
    private var candC = -1
    private var candCount = 0
    private var stableFlag = false
    private var blinkFrames = 0
    private var hadPupil = false
    private var cooldown = 0

    var filterMode: FilterMode
        get() = smoother.mode
        set(value) {
            smoother.mode = value
            smoother.reset()
        }

    val currentR: Int get() = curR
    val currentC: Int get() = curC
    val isStable: Boolean get() = stableFlag

    fun progressAt(r: Int, c: Int): Int =
        if (r in 0..2 && c in 0..2) progress[r][c] else 0

    fun reset() {
        smoother.reset()
        for (r in 0..2) for (c in 0..2) progress[r][c] = 0
        curR = -1; curC = -1
        candR = -1; candC = -1
        candCount = 0
        stableFlag = false
        blinkFrames = 0
        hadPupil = false
        cooldown = 0
    }

    fun update(gaze: Point, faceFound: Boolean, pupilCount: Int,
               allowAiming: Boolean, dt: Double): InteractionOutput {
        val o = InteractionOutput()
        o.gaze = smoother.update(gaze, dt)

        if (cooldown > 0) cooldown--

        // 眨眼检测
        var blinkEvent = false
        if (!faceFound) {
            blinkFrames = 0
            hadPupil = false
        } else if (pupilCount == 0) {
            if (hadPupil) blinkFrames++
        } else {
            if (blinkFrames in blinkMinFrames..blinkMaxFrames) blinkEvent = true
            blinkFrames = 0
            hadPupil = true
        }

        // 迟滞映射
        var aiming = false
        var r = -1
        var c = -1
        if (faceFound && allowAiming && cooldown <= 0) {
            val idle = abs(o.gaze.x) < idleZone && abs(o.gaze.y) < idleZone
            if (!idle) {
                c = axisCell(o.gaze.x, curC, enterThreshold, exitThreshold)
                r = axisCell(o.gaze.y, curR, enterThreshold, exitThreshold)
                aiming = true
            }
        }

        // 稳定门
        if (aiming) {
            if (r == candR && c == candC) candCount++
            else { candR = r; candC = c; candCount = 1 }
            curR = r
            curC = c
        } else {
            candR = -1; candC = -1; candCount = 0
            curR = -1; curC = -1
        }
        stableFlag = aiming && candCount >= stableFrames

        // 驻留
        if (stableFlag && r in 0..2 && c in 0..2) {
            progress[r][c]++
            if (progress[r][c] >= dwellFrames) o.picked = r * 3 + c + 1
        }

        // 眨眼确认
        if (o.picked == 0 && blinkEvent && blinkEnabled && stableFlag && r >= 0 && c >= 0) {
            val need = (minBlinkProgress * dwellFrames).toInt()
            if (progress[r][c] >= need) o.picked = r * 3 + c + 1
        }

        if (o.picked > 0) {
            for (i in 0..2) for (j in 0..2) progress[i][j] = 0
            stableFlag = false
            cooldown = cooldownFrames
        } else if (!stableFlag) {
            for (i in 0..2) for (j in 0..2) progress[i][j] = 0
        }

        o.aiming = aiming
        o.r = r
        o.c = c
        o.stable = stableFlag
        o.blink = blinkEvent
        o.progress = if (stableFlag && r in 0..2 && c in 0..2) progress[r][c] else 0
        return o
    }

    private fun axisCell(v: Double, cur: Int, enter: Double, exit: Double): Int {
        if (cur == 0) {
            return if (v > -exit) (if (v < enter) 1 else 2) else 0
        }
        if (cur == 2) {
            return if (v < exit) (if (v > -enter) 1 else 0) else 2
        }
        if (v < -enter) return 0
        if (v > enter) return 2
        return 1
    }
}
