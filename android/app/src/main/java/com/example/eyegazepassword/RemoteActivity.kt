package com.example.eyegazepassword

import android.app.Activity
import android.graphics.Color
import android.os.Bundle
import android.text.InputType
import android.view.ViewGroup
import android.webkit.WebChromeClient
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView

/**
 * 远程模式：手机通过局域网连接电脑端 EyeGazePassword（默认端口 8765）。
 * 电脑端 NetBridge 提供手机网页，包含实时画面、九宫格、密码与全部控制按钮；
 * 这里用 WebView 承载它，因此不需要在安卓端重复实现一套网络协议。
 */
class RemoteActivity : Activity() {

    private lateinit var urlInput: EditText
    private lateinit var webView: WebView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val bg = Color.rgb(14, 17, 22)
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(bg)
            setPadding(24, 18, 24, 12)
        }

        val tip = TextView(this).apply {
            text = "输入电脑控制台 [NET] 行打印的地址（手机与电脑需在同一 Wi-Fi）"
            textSize = 13f
            setTextColor(Color.rgb(139, 148, 158))
            setPadding(0, 0, 0, 10)
        }

        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, 0, 0, 10)
        }
        urlInput = EditText(this).apply {
            hint = "http://192.168.1.10:8765/"
            setText("http://192.168.1.10:8765/")
            textSize = 14f
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            setTextColor(Color.rgb(230, 237, 243))
            setHintTextColor(Color.rgb(110, 118, 129))
        }
        val go = Button(this).apply {
            text = "连接"
            setOnClickListener { openUrl() }
        }
        row.addView(urlInput, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        row.addView(go, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))

        webView = WebView(this).apply {
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.useWideViewPort = true
            settings.loadWithOverviewMode = true
            webViewClient = WebViewClient()
            webChromeClient = WebChromeClient()
            setBackgroundColor(bg)
        }

        root.addView(tip)
        root.addView(row)
        root.addView(webView, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f
        ))
        setContentView(root)
        openUrl()
    }

    private fun openUrl() {
        var u = urlInput.text.toString().trim()
        if (u.isEmpty()) u = "http://192.168.1.10:8765/"
        if (!u.startsWith("http://") && !u.startsWith("https://")) u = "http://$u"
        if (!u.endsWith("/")) u += "/"
        urlInput.setText(u)
        webView.loadUrl(u)
    }

    override fun onDestroy() {
        if (::webView.isInitialized) webView.destroy()
        super.onDestroy()
    }
}
