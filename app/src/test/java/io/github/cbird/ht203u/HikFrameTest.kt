package io.github.cbird.ht203u

import org.junit.Assert.assertEquals
import org.junit.Test

class HikFrameTest {
    private val width = 256
    private val height = 392

    private fun frame(): ShortArray = ShortArray(width * height)

    private fun fillHigh(f: ShortArray, row: Int, rows: Int, high: Int) {
        val start = row * width
        for (i in start until start + width * rows) {
            f[i] = (high shl 8).toShort()
        }
    }

    @Test
    fun grayPreviewChromaSelectsTheOtherBlock() {
        val f = frame()
        fillHigh(f, 0, 192, 0x14)
        fillHigh(f, 196, 192, 0x80)
        assertEquals(0, HikFrame.rawRow(f, width, height))

        val swapped = frame()
        fillHigh(swapped, 0, 192, 0x80)
        fillHigh(swapped, 196, 192, 0x14)
        assertEquals(196, HikFrame.rawRow(swapped, width, height))
    }

    @Test
    fun colorPreviewStillUsesTelemetryMagic() {
        val f = frame()
        fillHigh(f, 0, 192, 0x14)
        for (i in 196 * width until 388 * width) {
            f[i] = ((0x40 + (i % 90)) shl 8).toShort()
        }
        val magic = 388 * width
        f[magic] = 0xFFFF.toShort()
        f[magic + 1] = 0xEEEE.toShort()
        assertEquals(0, HikFrame.rawRow(f, width, height))
    }

    @Test
    fun narrowHighByteBandWithoutMagic() {
        val f = frame()
        fillHigh(f, 0, 192, 0x14)
        for (i in 196 * width until 388 * width) {
            f[i] = ((0x30 + (i % 40)) shl 8).toShort()
        }
        assertEquals(0, HikFrame.rawRow(f, width, height))
    }

    @Test
    fun unrelatedVideoIsRejected() {
        val f = frame()
        for (i in f.indices) f[i] = ((i * 17) and 0xFFFF).toShort()
        assertEquals(-1, HikFrame.rawRow(f, width, height))
    }
}
