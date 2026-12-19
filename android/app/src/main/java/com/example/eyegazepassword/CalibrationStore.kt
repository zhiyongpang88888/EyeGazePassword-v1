package com.example.eyegazepassword

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/** 用 SharedPreferences + JSON 保存 9 点标定（等价桌面端 calibration.yml） */
object CalibrationStore {
    private const val PREFS = "eyegaze_password"
    private const val KEY = "calib_v2"

    fun save(context: Context, c: CalibData) {
        val o = JSONObject()
        o.put("eyeValid", c.eyeValid)
        o.put("headValid", c.headValid)
        o.put("eyeCenterX", c.eyeCenter.x)
        o.put("eyeCenterY", c.eyeCenter.y)
        o.put("eyeScaleX", c.eyeScale.x)
        o.put("eyeScaleY", c.eyeScale.y)
        o.put("headCenterX", c.headCenter.x)
        o.put("headCenterY", c.headCenter.y)
        o.put("headScaleX", c.headScale.x)
        o.put("headScaleY", c.headScale.y)
        o.put("eyeGridValid", c.eyeGridValid)
        o.put("eyeRms", c.eyeRms)

        val grid = JSONArray()
        for (p in c.eyeGrid) {
            val a = JSONArray()
            a.put(p.x)
            a.put(p.y)
            grid.put(a)
        }
        o.put("eyeGrid", grid)

        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit().putString(KEY, o.toString()).apply()
    }

    fun load(context: Context): CalibData? {
        val s = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getString(KEY, null) ?: return null
        return try {
            val o = JSONObject(s)
            val c = CalibData()
            c.eyeValid = o.optBoolean("eyeValid", false)
            c.headValid = o.optBoolean("headValid", false)
            c.eyeCenter = org.opencv.core.Point(o.optDouble("eyeCenterX", 0.0), o.optDouble("eyeCenterY", 0.0))
            c.eyeScale = org.opencv.core.Point(
                o.optDouble("eyeScaleX", 0.2), o.optDouble("eyeScaleY", 0.2)
            )
            c.headCenter = org.opencv.core.Point(o.optDouble("headCenterX", 0.0), o.optDouble("headCenterY", 0.0))
            c.headScale = org.opencv.core.Point(
                o.optDouble("headScaleX", 0.1), o.optDouble("headScaleY", 0.1)
            )
            c.eyeRms = o.optDouble("eyeRms", 0.0)

            val grid = o.optJSONArray("eyeGrid")
            if (grid != null && grid.length() == 9) {
                for (i in 0 until 9) {
                    val a = grid.getJSONArray(i)
                    c.eyeGrid[i] = org.opencv.core.Point(a.getDouble(0), a.getDouble(1))
                }
                c.eyeGridValid = o.optBoolean("eyeGridValid", false)
                if (c.eyeGridValid && !gridSane(c.eyeGrid)) c.eyeGridValid = false
            } else {
                c.eyeGridValid = false
            }
            if (c.eyeGridValid) c.eyeValid = true

            if (!c.eyeValid && !c.headValid) null else c
        } catch (e: Exception) {
            null
        }
    }

    fun clear(context: Context) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit().remove(KEY).apply()
    }
}
