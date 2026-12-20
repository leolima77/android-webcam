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

/** Queries what the camera and the H.264 encoder actually support, instead of guessing values. */
object Capabilities {

    private val MIME = MediaFormat.MIMETYPE_VIDEO_AVC
    private val FPS_CANDIDATES = listOf(15, 24, 25, 30, 60, 90, 120)
    private const val MAX_H264_PIXELS = 36_864L * 16 * 16

    fun cameras(context: Context): List<CameraOption> {
        val manager = context.getSystemService(CameraManager::class.java)
        return manager.cameraIdList.map { id ->
            val facing = when (characteristics(context, id).get(CameraCharacteristics.LENS_FACING)) {
                CameraCharacteristics.LENS_FACING_FRONT -> "Front"
                CameraCharacteristics.LENS_FACING_BACK -> "Back"
                else -> "External"
            }
            CameraOption(id, "$facing (id $id)")
        }
    }

    /**
     * Resolutions the sensor delivers to the encoder, from largest to smallest area.
     * H.264 level 5.2 accepts at most 36,864 macroblocks (16x16) per frame, i.e. ~9.4 Mpx.
     * Above that the encoder silently lowers the bitrate and the image gets blurry.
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

    /** Exact AE range (fps,fps) when it exists; otherwise the one containing the fps with the highest minimum. */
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

    /** EV per exposure compensation index (1/6 EV on most phones); 1 when the camera does not report it. */
    fun exposureStep(context: Context, cameraId: String): Float =
        characteristics(context, cameraId)
            .get(CameraCharacteristics.CONTROL_AE_COMPENSATION_STEP)?.toFloat() ?: 1f

    /** Digital zoom (sensor crop). Capped at 8x so the frame does not turn blurry. */
    fun maxZoom(context: Context, cameraId: String): Float =
        minOf(characteristics(context, cameraId).get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 1f, 8f)

    fun hasFlash(context: Context, cameraId: String): Boolean =
        characteristics(context, cameraId).get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true

    /** Hardware face detection (simple mode). Without it, "follow face" stays disabled. */
    fun faceDetectSupported(context: Context, cameraId: String): Boolean =
        characteristics(context, cameraId)
            .get(CameraCharacteristics.STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES)
            ?.contains(CameraMetadata.STATISTICS_FACE_DETECT_MODE_SIMPLE) == true

    /**
     * Preview surface with the same aspect ratio as the stream, close to 720p.
     * Using a smaller resolution ensures the preview fits alongside the encoder.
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
