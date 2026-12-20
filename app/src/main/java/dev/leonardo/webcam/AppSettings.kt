package dev.leonardo.webcam

import android.content.Context
import android.util.Size
import kotlin.math.abs
import kotlin.math.roundToInt

/** Preferências do usuário. O app reabre com a última configuração. */
data class Settings(
    val cameraId: String? = null,
    /** 0 = maior resolução que o encoder aceita. */
    val width: Int = 0,
    val height: Int = 0,
    val fps: Int = 30,
    /** 0 = automático. */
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

/** ~0,2 bit por pixel por quadro: 4K30 ≈ 50 Mbps. Limitado ao máximo do encoder. */
fun autoBitrateMbps(width: Int, height: Int, fps: Int): Int =
    (width.toDouble() * height * fps * 0.2 / 1_000_000).roundToInt().coerceIn(1, Capabilities.maxBitrateMbps())

/** Opção de resolução mostrada ao usuário, como "4K" ou "1080p". */
data class Preset(val label: String, val size: Size)

/**
 * Reduz a lista de resoluções da câmera a 4K, 2K, 1080p e 720p.
 * Para cada alvo, pega a maior resolução perto daquela altura, preferindo 16:9.
 * Sensores 4:3 não têm 2160 de altura exata, então a faixa de tolerância aceita o mais próximo.
 */
fun resolutionPresets(sizes: List<Size>): List<Preset> {
    val targets = listOf(2160 to "4K", 1440 to "2K", 1080 to "1080p", 720 to "720p")
    return targets.mapNotNull { (height, name) ->
        sizes
            .filter { it.height in (height * 0.75).toInt()..(height * 1.05).toInt() }
            .minWithOrNull(
                compareByDescending<Size> { it.width.toLong() * it.height }
                    .thenBy { abs(it.width * 9 - it.height * 16) },
            )
            ?.let { Preset("$name · ${it.width}×${it.height}", it) }
    }.distinctBy { it.size }
}

/**
 * Converte as preferências em uma configuração válida para este aparelho.
 * Se a câmera ou resolução salvas não existirem mais, usa a primeira disponível (a maior).
 */
fun resolveStream(context: Context, s: Settings): StreamConfig? {
    val cameras = Capabilities.cameras(context)
    val camera = cameras.firstOrNull { it.id == s.cameraId } ?: cameras.firstOrNull() ?: return null
    val sizes = Capabilities.sizes(context, camera.id)
    val size = sizes.firstOrNull { it.width == s.width && it.height == s.height } ?: sizes.firstOrNull() ?: return null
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
