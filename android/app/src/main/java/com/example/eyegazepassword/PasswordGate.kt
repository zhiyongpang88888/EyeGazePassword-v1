package com.example.eyegazepassword

/** 4 位密码缓冲与校验（演示密码 1234） */
class PasswordGate(private val password: String = "1234") {
    companion object {
        const val LENGTH = 4
    }

    var entered = ""
        private set
    var state = 0
        private set  // 0 未完成，1 正确，2 错误

    fun input(digit: Char) {
        if (state != 0 || entered.length >= LENGTH) return
        entered += digit
        if (entered.length == LENGTH) {
            state = if (entered == password) 1 else 2
        }
    }

    fun clear() {
        entered = ""
        state = 0
    }

    val mask: String
        get() = "*".repeat(entered.length) + "_".repeat(LENGTH - entered.length)
}
