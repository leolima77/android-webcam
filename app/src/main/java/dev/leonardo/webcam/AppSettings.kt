package dev.leonardo.webcam

import android.content.Context
import android.util.Size
import kotlin.math.abs
import kotlin.math.roundToInt

/** User preferences. The app reopens with the last configuration. */
data class Settings(
    val cameraId: String? = null,
    /** 0 = default preset: 1080p, 16:9 when the camera offers it. */
    val width: Int = 0,
    val height: Int = 0,
    val fps: Int = 30,
    /** 0 = automatic. */
    val bitrateMbps: Int = 0,
    val port: Int = 9000,
    val usbOnly: Boolean = true,
    val controls: Controls = Controls(),
)

object SettingsStore {
    private const val FILE = "webcam_settings"

    fun load(context: Context): Settings {
        val p = context.getSharedPreferences(FILE, Context.MODE_PRIVATE)
        return Settings(
            cameraId = p.getString("cameraId", null),
            width = p.getInt("width", 0),
            height = p.getInt("height", 0),
            fps = p.getInt("fps", 30),
            bitrateMbps = p.getInt("bitrate", 0),
            port = p.getInt("port", 9000),
            usbOnly = p.getBoolean("usbOnly", true),
            controls = Controls(
                torch = p.getBoolean("torch", false),
                exposureIndex = p.getInt("exposure", 0),
                zoom = p.getFloat("zoom", 1f),
                stabilization = p.getBoolean("stabilization", false),
                faceFollow = p.getBoolean("faceFollow", false),
            ),
        )
    }

    fun save(context: Context, s: Settings) {
        context.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putString("cameraId", s.cameraId)
            .putInt("width", s.width)
            .putInt("height", s.height)
            .putInt("fps", s.fps)
            .putInt("bitrate", s.bitrateMbps)
            .putInt("port", s.port)
            .putBoolean("usbOnly", s.usbOnly)
            .putBoolean("torch", s.controls.torch)
            .putInt("exposure", s.controls.exposureIndex)
            .putFloat("zoom", s.controls.zoom)
            .putBoolean("stabilization", s.controls.stabilization)
            .putBoolean("faceFollow", s.controls.faceFollow)
            .apply()
    }
}

/** ~0.2 bit per pixel per frame: 4K30 ≈ 50 Mbps. Capped at the encoder maximum. */
fun autoBitrateMbps(width: Int, height: Int, fps: Int): Int =
    (width.toDouble() * height * fps * 0.2 / 1_000_000).roundToInt().coerceIn(1, Capabilities.maxBitrateMbps())

/** Resolution option shown to the user, such as "4K" or "1080p". */
data class Preset(val name: String, val size: Size) {
    val label: String get() = "$name · ${size.width}×${size.height}"
}

/** Preset used by a fresh install and whenever the saved resolution is not available on the camera. */
const val DEFAULT_PRESET = "1080p"

private val PRESET_TARGETS = listOf(2160 to "4K", 1440 to "2K", 1080 to "1080p", 720 to "720p")

/**
 * Pure preset selection, free of Android types so it can be unit tested.
 * For each target height, considers the sizes within -10%/+5% of it and picks the one whose aspect
 * ratio is closest to 16:9; ties go to the largest area. The Windows receiver outputs 16:9, so a
 * 20:9 mode (2400×1080) loses to a 16:9 one (1920×1080) when both exist. A 4:3 sensor has no exact
 * 2160 height; the range accepts its closest mode (2592×1952 is within 10%).
 * The -10% floor keeps a 1080-high mode out of the 2K target (1440×0.9 = 1296).
 */
internal fun choosePresets(candidates: List<Pair<Int, Int>>): List<Pair<String, Pair<Int, Int>>> =
    PRESET_TARGETS.mapNotNull { (height, name) ->
        candidates
            .filter { (_, h) -> h in (height * 0.9).toInt()..(height * 1.05).toInt() }
            .minWithOrNull(
                compareBy<Pair<Int, Int>> { (w, h) -> abs(w * 9 - h * 16).toDouble() / (h * 16) }
                    .thenByDescending { (w, h) -> w.toLong() * h },
            )
            ?.let { name to it }
    }.distinctBy { it.second }

/** Reduces the camera's resolution list to 4K, 2K, 1080p and 720p, 16:9 preferred. */
fun resolutionPresets(sizes: List<Size>): List<Preset> =
    choosePresets(sizes.map { it.width to it.height }).map { (name, wh) -> Preset(name, Size(wh.first, wh.second)) }

/** Default resolution for a fresh install: the 1080p preset, or the largest preset if there is none. */
fun defaultPreset(sizes: List<Size>): Preset? =
    resolutionPresets(sizes).let { presets -> presets.firstOrNull { it.name == DEFAULT_PRESET } ?: presets.firstOrNull() }

/**
 * Converts the preferences into a valid configuration for this device.
 * If the saved camera or resolution no longer exists, uses the default preset (1080p, or the largest
 * available if the camera has no 1080p mode).
 */
fun resolveStream(context: Context, s: Settings): StreamConfig? {
    val cameras = Capabilities.cameras(context)
    val camera = cameras.firstOrNull { it.id == s.cameraId } ?: cameras.firstOrNull() ?: return null
    val sizes = Capabilities.sizes(context, camera.id)
    val saved = sizes.firstOrNull { it.width == s.width && it.height == s.height }
    val size = saved ?: defaultPreset(sizes)?.size ?: sizes.firstOrNull() ?: return null
    val fpsOptions = Capabilities.fpsOptions(context, camera.id, size)
    val fps = if (s.fps in fpsOptions) s.fps else fpsOptions.lastOrNull { it <= 30 } ?: fpsOptions.firstOrNull() ?: return null
    val bitrate = if (s.bitrateMbps > 0) s.bitrateMbps else autoBitrateMbps(size.width, size.height, fps)
    return StreamConfig(
        cameraId = camera.id,
        width = size.width,
        height = size.height,
        fps = fps,
        bitrateMbps = bitrate,
        port = s.port,
        usbOnly = s.usbOnly,
        controls = s.controls,
    )
}
