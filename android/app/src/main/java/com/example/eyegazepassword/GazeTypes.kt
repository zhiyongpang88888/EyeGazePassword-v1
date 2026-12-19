package com.example.eyegazepassword

import org.opencv.core.Point
import org.opencv.core.Rect

/** 一只眼睛的检测结果（整幅图坐标） */
class EyeInfo {
    var box: Rect = Rect()
    var pupil: Point? = null
    val hasPupil: Boolean get() = pupil != null
}

/** 控制模式：融合（头+眼）/ 只用眼睛 / 只用头部 */
enum class ControlMode { FUSED, EYE_ONLY, HEAD_ONLY }

/** 一帧的检测结果，字段与桌面端 GazeTracker.h 的 TrackResult 对应 */
class TrackResult {
    var faceFound = false
    var faceBox: Rect = Rect()
    val eyes = ArrayList<EyeInfo>()
    var gazeEye = Point(0.0, 0.0)
    var gazeHead = Point(0.0, 0.0)
    var rawEye = Point(0.0, 0.0)
    var rawHead = Point(0.0, 0.0)
    var poseFresh = false
    var gaze = Point(0.0, 0.0)

    val pupilCount: Int get() = eyes.count { it.hasPupil }
}

/**
 * 标定结果：
 *  眼通道：9 点网格（3x3）双线性反查表；
 *  头通道：5 点 center/scale 线性映射。
 */
class CalibData {
    var eyeValid = false
    var headValid = false
    var eyeCenter = Point(0.0, 0.0)
    var eyeScale = Point(0.2, 0.2)
    var headCenter = Point(0.0, 0.0)
    var headScale = Point(0.1, 0.1)

    var eyeGridValid = false
    val eyeGrid: Array<Point> = Array(9) { Point(0.0, 0.0) }
    var eyeRms = 0.0

    fun copy(): CalibData {
        val d = CalibData()
        d.eyeValid = eyeValid
        d.headValid = headValid
        d.eyeCenter = Point(eyeCenter.x, eyeCenter.y)
        d.eyeScale = Point(eyeScale.x, eyeScale.y)
        d.headCenter = Point(headCenter.x, headCenter.y)
        d.headScale = Point(headScale.x, headScale.y)
        d.eyeGridValid = eyeGridValid
        for (i in 0 until 9) d.eyeGrid[i] = Point(eyeGrid[i].x, eyeGrid[i].y)
        d.eyeRms = eyeRms
        return d
    }

    fun copyFrom(src: CalibData) {
        eyeValid = src.eyeValid
        headValid = src.headValid
        eyeCenter = Point(src.eyeCenter.x, src.eyeCenter.y)
        eyeScale = Point(src.eyeScale.x, src.eyeScale.y)
        headCenter = Point(src.headCenter.x, src.headCenter.y)
        headScale = Point(src.headScale.x, src.headScale.y)
        eyeGridValid = src.eyeGridValid
        for (i in 0 until 9) eyeGrid[i] = Point(src.eyeGrid[i].x, src.eyeGrid[i].y)
        eyeRms = src.eyeRms
    }
}

fun clamp(v: Double, lo: Double, hi: Double): Double = minOf(maxOf(v, lo), hi)

fun blend(a: Point, b: Point, alpha: Double): Point =
    Point(a.x * (1.0 - alpha) + b.x * alpha, a.y * (1.0 - alpha) + b.y * alpha)

fun scalePoint(p: Point, s: Double): Point = Point(p.x * s, p.y * s)

/**
 * 9 点网格合理性：每一行 x 从左到右递增，每一列 y 从上到下递增。
 * 噪声/误检导致的扭曲网格不允许启用查表。
 */
fun gridSane(g: Array<Point>): Boolean {
    if (g.size != 9) return false
    val m = 0.004
    for (r in 0 until 3) {
        if (!(g[r * 3].x + m < g[r * 3 + 1].x && g[r * 3 + 1].x + m < g[r * 3 + 2].x)) return false
    }
    for (c in 0 until 3) {
        if (!(g[c].y + m < g[3 + c].y && g[3 + c].y + m < g[6 + c].y)) return false
    }
    return true
}
