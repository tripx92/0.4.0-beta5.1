package com.minidaw.app

import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Хранилище аудио проекта: клипы без исходного файла (запись с микрофона, bounce, стемы) сохраняются как 32-bit float WAV в папке samples. */
object ProjectSamples {
    fun dir(ui: UiState): File = File(ui.ctx.filesDir, "samples").apply { mkdirs() }

    fun writeWav(f: File, data: FloatArray, frames: Int, rate: Int) {
        val bytes = frames * 8
        val bb = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN)
        bb.put("RIFF".toByteArray()); bb.putInt(36 + bytes); bb.put("WAVEfmt ".toByteArray()); bb.putInt(16); bb.putShort(3); bb.putShort(2); bb.putInt(rate); bb.putInt(rate * 8); bb.putShort(8); bb.putShort(32)
        bb.put("data".toByteArray()); bb.putInt(bytes)
        f.outputStream().buffered().use { os ->
            os.write(bb.array())
            val chunk = ByteBuffer.allocate(8192 * 8).order(ByteOrder.LITTLE_ENDIAN); var i = 0
            while (i < frames) { chunk.clear(); val n = minOf(8192, frames - i); for (k in 0 until n * 2) chunk.putFloat(data[i * 2 + k]); os.write(chunk.array(), 0, n * 8); i += n }
        }
    }

    /** Читает WAV (float32 или PCM16, 1-2 канала). Возвращает interleaved стерео, число кадров и частоту. */
    fun readWav(f: File): Triple<FloatArray, Int, Int>? = runCatching {
        RandomAccessFile(f, "r").use { r ->
            val head = ByteArray(12); r.readFully(head); if (String(head, 0, 4) != "RIFF") return null
            var fmt = 1; var ch = 2; var rate = 48000; var bits = 32; var data: ByteArray? = null
            while (r.filePointer + 8 <= r.length()) {
                val ch8 = ByteArray(8); r.readFully(ch8); val id = String(ch8, 0, 4); val sz = ByteBuffer.wrap(ch8, 4, 4).order(ByteOrder.LITTLE_ENDIAN).int
                if (id == "fmt ") { val b = ByteArray(sz); r.readFully(b); val bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN); fmt = bb.short.toInt(); ch = bb.short.toInt(); rate = bb.int; bb.int; bb.short; bits = bb.short.toInt() }
                else if (id == "data") { val b = ByteArray(sz.coerceAtMost((r.length() - r.filePointer).toInt())); r.readFully(b); data = b; break }
                else r.seek(r.filePointer + sz + (sz and 1))
            }
            val d = data ?: return null; val bb = ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN)
            val bps = bits / 8; val frames = d.size / (bps * ch); if (frames <= 0 || ch !in 1..2) return null
            val out = FloatArray(frames * 2)
            for (i in 0 until frames) { for (c in 0 until 2) { val cc = if (c < ch) c else 0
                val pos = (i * ch + cc) * bps
                out[i * 2 + c] = if (fmt == 3 && bits == 32) bb.getFloat(pos) else if (bits == 16) bb.getShort(pos) / 32768f else 0f } }
            Triple(out, frames, rate)
        }
    }.getOrNull()
}
