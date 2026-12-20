package io.github.cbird.ht203u

/**
 * Locates the raw 256×192 block inside a HIKMICRO stacked frame.
 *
 * Some firmware paints the preview as gray YUY2 with the chroma byte fixed at
 * 0x80. This camera sends a false-color preview, so that byte varies and the
 * chroma test never matches. The telemetry row still starts with ffff eeee,
 * and the raw block's high byte barely changes because the counts sit in a
 * narrow band.
 */
object HikFrame {
    private const val WIDTH = 256
    private const val RAW_ROWS = 192
    private const val PREVIEW_ROW = 196
    private const val MAGIC_ROW = 388

    /** u16 offset of the raw block, or -1 if this frame is not that layout. */
    fun rawOffset(frame: ShortArray, width: Int, height: Int): Int {
        val row = rawRow(frame, width, height)
        return if (row < 0) -1 else row * width
    }

    fun rawRow(frame: ShortArray, width: Int, height: Int): Int {
        if (width != WIDTH || height < 384) return -1
        val pixels = WIDTH * RAW_ROWS
        if (frame.size < width * (PREVIEW_ROW + RAW_ROWS)) return -1
        val f0 = chroma80(frame, 0, pixels)
        val f1 = chroma80(frame, width * PREVIEW_ROW, pixels)
        if (f0 < 0.2 && f1 > 0.8) return 0
        if (f1 < 0.2 && f0 > 0.8) return PREVIEW_ROW
        if (height > MAGIC_ROW && hasMagic(frame, width * MAGIC_ROW)) return 0
        val d0 = highByteCount(frame, 0, pixels)
        val d1 = highByteCount(frame, width * PREVIEW_ROW, pixels)
        if (d0 <= 8 && d1 >= 16) return 0
        if (d1 <= 8 && d0 >= 16) return PREVIEW_ROW
        return -1
    }

    private fun chroma80(frame: ShortArray, off: Int, pixels: Int): Double {
        var hit = 0
        var total = 0
        var i = off
        val end = off + pixels
        while (i < end && i < frame.size) {
            if (((frame[i].toInt() shr 8) and 0xFF) == 0x80) hit++
            total++
            i += 101
        }
        return if (total == 0) 0.0 else hit.toDouble() / total
    }

    private fun hasMagic(frame: ShortArray, off: Int): Boolean {
        if (off + 1 >= frame.size) return false
        return (frame[off].toInt() and 0xFFFF) == 0xFFFF &&
            (frame[off + 1].toInt() and 0xFFFF) == 0xEEEE
    }

    private fun highByteCount(frame: ShortArray, off: Int, pixels: Int): Int {
        val seen = BooleanArray(256)
        var n = 0
        val end = minOf(frame.size, off + pixels)
        for (i in off until end) {
            val b = (frame[i].toInt() shr 8) and 0xFF
            if (!seen[b]) {
                seen[b] = true
                n++
            }
        }
        return n
    }
}
