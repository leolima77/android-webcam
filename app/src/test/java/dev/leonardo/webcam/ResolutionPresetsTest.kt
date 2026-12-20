package dev.leonardo.webcam

import org.junit.Assert.assertEquals
import org.junit.Test

class ResolutionPresetsTest {

    @Test
    fun prefers16by9OverWiderModesInTheSameHeightBand() {
        val presets = choosePresets(
            listOf(
                4000 to 2250, // 16:9
                3840 to 2160, // 16:9
                2560 to 1440, // 16:9
                2400 to 1080, // 20:9, the mode the front camera exposes
                1920 to 1080, // 16:9
                1600 to 720,  // 20:9
                1280 to 720,  // 16:9
            ),
        )
        assertEquals(
            listOf(
                "4K" to (4000 to 2250),
                "2K" to (2560 to 1440),
                "1080p" to (1920 to 1080),
                "720p" to (1280 to 720),
            ),
            presets,
        )
    }

    @Test
    fun fallsBackToTheClosestAspectWhen16by9IsNotOffered() {
        val presets = choosePresets(listOf(2400 to 1080, 1600 to 720))
        assertEquals(
            listOf("1080p" to (2400 to 1080), "720p" to (1600 to 720)),
            presets,
        )
    }

    @Test
    fun a1080HighModeIsNeverLabelled2K() {
        // 1440 × 0.9 = 1296, so the 2K target must not swallow 1080-high modes.
        assertEquals(listOf("1080p" to (1920 to 1080)), choosePresets(listOf(1920 to 1080)))
    }

    @Test
    fun a4by3SensorStillGetsThe4KPresetFromItsClosestMode() {
        assertEquals(listOf("4K" to (2592 to 1952)), choosePresets(listOf(2592 to 1952)))
    }

    @Test
    fun picksTheLargestAreaWhenTheAspectIsTheSame() {
        assertEquals(listOf("4K" to (4000 to 2250)), choosePresets(listOf(3840 to 2160, 4000 to 2250)))
    }

    @Test
    fun aCameraWithOnlyOneModeOffersOnlyWhatMatchesIt() {
        assertEquals(emptyList<Pair<String, Pair<Int, Int>>>(), choosePresets(listOf(640 to 480)))
        assertEquals(emptyList<Pair<String, Pair<Int, Int>>>(), choosePresets(emptyList()))
    }
}
