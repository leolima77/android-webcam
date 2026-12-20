package dev.leonardo.webcam

import android.content.Context
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CameraMetadata
import android.view.SurfaceHolder
import kotlin.math.abs
import android.hardware.camera2.params.StreamConfigurationMap
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.util.Range
import android.util.Size

data class CameraOption(val id: String, val label: String)

/** Consulta o que a câmera e o encoder H.264 realmente suportam, em vez de chutar valores. */
object Capabilities {

    private val MIME = MediaFormat.MIMETYPE_VIDEO_AVC
    private val FPS_CANDIDATES = listOf(15, 24, 25, 30, 60, 90, 120)
    private const val MAX_H264_PIXELS = 36_864L * 16 * 16

    fun cameras(context: Context): List<CameraOption> {
        val manager = context.getSystemService(CameraManager::class.java)
        return manager.cameraIdList.map { id ->
            val facing = when (characteristics(context, id).get(CameraCharacteristics.LENS_FACING)) {
                CameraCharacteristics.LENS_FACING_FRONT -> "Frontal"
                CameraCharacteristics.LENS_FACING_BACK -> "Traseira"
                else -> "Externa"
            }
            CameraOption(id, "$facing (id $id)")
        }
    }

    /**
     * Resoluções que o sensor entrega ao encoder, da maior para a menor área.
     * H.264 nível 5.2 aceita no máximo 36 864 macroblocos (16x16) por quadro, ou seja ~9,4 Mpx.
     * Acima disso o encoder reduz o bitrate sem avisar e a imagem fica borrada.
     */
    fun sizes(context: Context, cameraId: String): List<Size> {
        val encoder = encoderCaps() ?: return emptyList()
        val map = streamMap(context, cameraId) ?: return emptyList()
        val all = map.getOutputSizes(MediaCodec::class.java) ?: return emptyList()
        return all
            .filter { encoder.isSizeSupported(it.width, it.height) }
            .filter { it.width.toLong() * it.height <= MAX_H264_PIXELS }
            .sortedByDescending { it.width.toLong() * it.height }
    }

    fun fpsOptions(context: Context, cameraId: String, size: Size): List<Int> {
        val encoder = encoderCaps() ?: return emptyList()
        val ranges = aeFpsRanges(context, cameraId)
        return FPS_CANDIDATES.filter { fps ->
            encoder.areSizeAndRateSupported(size.width, size.height, fps.toDouble()) &&
                ranges.any { fps in it.lower..it.upper }
        }
    }

    /** Faixa de AE exata (fps,fps) quando existe; senão a que contém o fps com maior mínimo. */
    fun fpsRange(context: Context, cameraId: String, fps: Int): Range<Int>? {
        val ranges = aeFpsRanges(context, cameraId)
        return ranges.firstOrNull { it.lower == fps && it.upper == fps }
            ?: ranges.filter { fps in it.lower..it.upper }.maxByOrNull { it.lower }
    }

    fun exposureRange(context: Context, cameraId: String): IntRange {
        val range = characteristics(context, cameraId)
            .get(CameraCharacteristics.CONTROL_AE_COMPENSATION_RANGE) ?: return 0..0
        return range.lower..range.upper
    }

    /** Zoom digital (crop no sensor). Limitado a 8x para não virar um quadro borrado. */
    fun maxZoom(context: Context, cameraId: String): Float =
        minOf(characteristics(context, cameraId).get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 1f, 8f)

    fun hasFlash(context: Context, cameraId: String): Boolean =
        characteristics(context, cameraId).get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true

    /** Detecção de rosto por hardware (modo simples). Sem ela, "seguir rosto" fica desligado. */
    fun faceDetectSupported(context: Context, cameraId: String): Boolean =
        characteristics(context, cameraId)
            .get(CameraCharacteristics.STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES)
            ?.contains(CameraMetadata.STATISTICS_FACE_DETECT_MODE_SIMPLE) == true

    /**
     * Surface do preview no mesmo aspecto da transmissão, perto de 720p.
     * Usar uma resolução menor garante que o preview caiba junto com o encoder.
     */
    fun previewSize(context: Context, cameraId: String, width: Int, height: Int): Size? {
        val map = streamMap(context, cameraId) ?: return null
        val target = width.toDouble() / height
        val sizes = map.getOutputSizes(SurfaceHolder::class.java) ?: return null
        return sizes
            .filter { abs(it.width.toDouble() / it.height - target) < 0.01 && it.width <= 1920 }
            .minByOrNull { abs(it.width * it.height - 1280 * 720) }
    }

    fun maxBitrateMbps(): Int =
        ((encoderCaps()?.bitrateRange?.upper ?: 40_000_000) / 1_000_000).coerceIn(1, 100)

    private fun characteristics(context: Context, id: String): CameraCharacteristics =
        context.getSystemService(CameraManager::class.java).getCameraCharacteristics(id)

    private fun streamMap(context: Context, id: String): StreamConfigurationMap? =
        characteristics(context, id).get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)

    private fun aeFpsRanges(context: Context, id: String): List<Range<Int>> =
        characteristics(context, id)
            .get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
            ?.toList()
            .orEmpty()

    private fun encoderCaps(): MediaCodecInfo.VideoCapabilities? =
        MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos
            .firstOrNull { info -> info.isEncoder && info.supportedTypes.any { it.equals(MIME, ignoreCase = true) } }
            ?.getCapabilitiesForType(MIME)
            ?.videoCapabilities
}
