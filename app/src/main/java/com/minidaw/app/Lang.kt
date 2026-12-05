package com.minidaw.app

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

/** Язык подсказок и обучения: RU / EN. По умолчанию - язык системы, выбор запоминается. */
object Lang {
    var ru by mutableStateOf(java.util.Locale.getDefault().language == "ru")
    private const val PREFS = "treedaw_ui"; private const val KEY = "lang"
    fun init(ctx: Context) {
        runCatching { val p = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE); if (p.contains(KEY)) ru = p.getString(KEY, "") == "ru" }
    }
    fun set(ctx: Context, v: Boolean) { ru = v; runCatching { ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY, if (v) "ru" else "en").apply() } }
}

/** Выбор строки по языку интерфейса. */
fun L(ru: String, en: String): String = if (Lang.ru) ru else en
