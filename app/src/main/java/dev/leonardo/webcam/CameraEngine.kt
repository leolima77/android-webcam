package dev.leonardo.webcam

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Rect
import android.hardware.camera2.CameraAccessException
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.CaptureResult
import android.hardware.camera2.TotalCaptureResult
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.util.Range
import android.view.Surface
import kotlin.concurrent.thread
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * Câmera (Camera2) -> Surface do MediaCodec (H.264 por hardware) -> FrameServer.
 * Opcionalmente, um Surface de preview na mesma sessão para mostrar a imagem no celular.
 * Controles e preview mudam sem parar o encoder; só a sessão da câmera é recriada.
 */
class CameraEngine(
    context: Context,
    private val config: StreamConfig,
    private val sink: (EncodedPacket) -> Unit,
    private val onFatal: (String) -> Unit,
) {
    private val appContext = context.applicationContext
    private val cameraManager = context.getSystemService(CameraManager::class.java)
    private val characteristics: CameraCharacteristics = cameraManager.getCameraCharacteristics(config.cameraId)
    private val fpsRange: Range<Int>? = Capabilities.fpsRange(appContext, config.cameraId, config.fps)
    private val maxZoom: Float = Capabilities.maxZoom(appContext, config.cameraId)
    private val faceDetect: Boolean = Capabilities.faceDetectSupported(appContext, config.cameraId)
    private val activeArray: Rect = characteristics.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
        ?: Rect(0, 0, config.width, config.height)

    private val worker = HandlerThread("camera-worker").apply { start() }
    private val handler = Handler(worker.looper)

    @Volatile private var controls: Controls = config.controls
    @Volatile private var stopping = false
    @Volatile private var draining = false
    @Volatile private var previewSurface: Surface? = null
    @Volatile private var previewAllowed = true

    private var codec: MediaCodec? = null
    private var inputSurface: Surface? = null
    private var device: CameraDevice? = null
    private var session: CameraCaptureSession? = null
    private var request: CaptureRequest.Builder? = null
    private var drainThread: Thread? = null

    // Seguir rosto: centro suavizado, em coordenadas do sensor ativo.
    private var faceX = activeArray.centerX().toFloat()
    private var faceY = activeArray.centerY().toFloat()
    private var lastCrop: Rect? = null

    private val captureCallback = object : CameraCaptureSession.CaptureCallback() {
        override fun onCaptureCompleted(
            session: CameraCaptureSession,
            request: CaptureRequest,
            result: TotalCaptureResult,
        ) {
            val c = controls
            if (!c.faceFollow || !faceDetect) return
            val face = result.get(CaptureResult.STATISTICS_FACES)
                ?.maxByOrNull { it.bounds.width().toLong() * it.bounds.height() } ?: return
            faceX += (face.bounds.centerX() - faceX) * 0.2f
            faceY += (face.bounds.centerY() - faceY) * 0.2f
            // Só reenvia a requisição se o recorte realmente mudou.
            if (cropRegion(effectiveZoom(c), faceX, faceY) != lastCrop) applyControls()
        }
    }

    fun start() {
        val encoder = configureEncoder()
        val surface = encoder.createInputSurface()
        encoder.start()
        codec = encoder
        inputSurface = surface

        draining = true
        drainThread = thread(name = "h264-drain") { drain(encoder) }

        openCamera()
    }

    fun updateControls(newControls: Controls) {
        controls = newControls
        handler.post { applyControls() }
    }

    /** Surface do preview (ou null quando o app sai de cima). Recria só a sessão da câmera. */
    fun setPreview(surface: Surface?) {
        handler.post {
            if (stopping) return@post
            previewSurface = surface
            previewAllowed = true
            val cam = device ?: return@post
            session?.let { runCatching { it.close() } }
            session = null
            request = null
            createSession(cam)
        }
    }

    /** Pede um IDR agora (cliente novo ou pacote descartado). */
    fun requestKeyframe() {
        try {
            codec?.setParameters(Bundle().apply { putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0) })
        } catch (e: IllegalStateException) {
            // encoder parando
        }
    }

    fun stop() {
        stopping = true
        previewSurface = null
        session?.let { runCatching { it.close() } }
        device?.let { runCatching { it.close() } }
        session = null
        device = null

        // EOS faz o encoder esvaziar o que ainda está na fila antes de terminar.
        codec?.let { runCatching { it.signalEndOfInputStream() } }
        drainThread?.join(3000)
        draining = false
        drainThread?.join(1000)

        codec?.let {
            runCatching { it.stop() }
            it.release()
        }
        codec = null
        inputSurface?.release()
        inputSurface = null
        worker.quitSafely()
    }

    /**
     * Alguns encoders recusam combinações de chaves extras. Tenta a configuração completa
     * (perfil High, nível 5.2, VBR) e cai para a mínima se o aparelho recusar.
     */
    private fun configureEncoder(): MediaCodec {
        var lastError: MediaCodec.CodecException? = null
        for (tuned in listOf(true, false)) {
            val encoder = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            try {
                encoder.configure(encoderFormat(tuned), null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
                return encoder
            } catch (e: MediaCodec.CodecException) {
                encoder.release()
                lastError = e
            }
        }
        throw lastError ?: IllegalStateException("encoder H.264 indisponível")
    }

    private fun encoderFormat(tuned: Boolean): MediaFormat =
        MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, config.width, config.height).apply {
            setInteger(MediaFormat.KEY_BIT_RATE, config.bitrateMbps * 1_000_000)
            setInteger(MediaFormat.KEY_FRAME_RATE, config.fps)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1) // IDR a cada 1 s: quem conecta tarde sincroniza rápido
            // Alguns encoders (Qualcomm) só aceitam o configure com o formato de entrada declarado.
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            if (tuned) {
                setInteger(MediaFormat.KEY_PROFILE, MediaCodecInfo.CodecProfileLevel.AVCProfileHigh)
                setInteger(MediaFormat.KEY_LEVEL, MediaCodecInfo.CodecProfileLevel.AVCLevel52)
                setInteger(MediaFormat.KEY_BITRATE_MODE, MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR)
                setInteger(MediaFormat.KEY_PRIORITY, 0) // tempo real
                if (Build.VERSION.SDK_INT >= 30) setInteger(MediaFormat.KEY_LATENCY, 1)
            }
        }

    @SuppressLint("MissingPermission")
    private fun openCamera() {
        try {
            cameraManager.openCamera(config.cameraId, object : CameraDevice.StateCallback() {
                override fun onOpened(camera: CameraDevice) {
                    if (stopping) {
                        camera.close()
                        return
                    }
                    device = camera
                    createSession(camera)
                }

                override fun onDisconnected(camera: CameraDevice) = fatal(camera, "Câmera desconectada")

                override fun onError(camera: CameraDevice, error: Int) =
                    fatal(camera, "Erro da câmera (código $error)")
            }, handler)
        } catch (e: CameraAccessException) {
            onFatal("Não foi possível abrir a câmera: ${e.message}")
        }
    }

    private fun fatal(camera: CameraDevice, message: String) {
        camera.close()
        if (!stopping) onFatal(message)
    }

    private fun createSession(camera: CameraDevice) {
        val encoderSurface = inputSurface ?: return
        val preview = previewSurface?.takeIf { previewAllowed }
        val outputs = if (preview != null) listOf(encoderSurface, preview) else listOf(encoderSurface)
        camera.createCaptureSession(outputs, object : CameraCaptureSession.StateCallback() {
            override fun onConfigured(s: CameraCaptureSession) {
                if (stopping) {
                    s.close()
                    return
                }
                session = s
                request = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                    addTarget(encoderSurface)
                    if (preview != null) addTarget(preview)
                }
                applyControls()
            }

            override fun onConfigureFailed(s: CameraCaptureSession) {
                if (preview != null) {
                    // Este aparelho não aceita o preview junto com esta resolução: segue só com a transmissão.
                    previewAllowed = false
                    createSession(camera)
                } else {
                    onFatal("Falha ao configurar a câmera em ${config.width}×${config.height}")
                }
            }
        }, handler)
    }

    private fun effectiveZoom(c: Controls): Float =
        if (c.faceFollow && faceDetect) max(c.zoom, 1.5f) else c.zoom

    private fun applyControls() {
        val s = session ?: return
        val builder = request ?: return
        val c = controls
        if (!c.faceFollow) {
            faceX = activeArray.centerX().toFloat()
            faceY = activeArray.centerY().toFloat()
        }
        val crop = cropRegion(effectiveZoom(c), faceX, faceY)
        lastCrop = crop

        builder.set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
        builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
        builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
        builder.set(
            CaptureRequest.FLASH_MODE,
            if (c.torch) CaptureRequest.FLASH_MODE_TORCH else CaptureRequest.FLASH_MODE_OFF,
        )
        builder.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, c.exposureIndex)
        builder.set(
            CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE,
            if (c.stabilization) CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON
            else CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_OFF,
        )
        builder.set(CaptureRequest.SCALER_CROP_REGION, crop)
        if (faceDetect) {
            builder.set(
                CaptureRequest.STATISTICS_FACE_DETECT_MODE,
                if (c.faceFollow) CaptureRequest.STATISTICS_FACE_DETECT_MODE_SIMPLE
                else CaptureRequest.STATISTICS_FACE_DETECT_MODE_OFF,
            )
        }
        fpsRange?.let { builder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, it) }

        try {
            s.setRepeatingRequest(builder.build(), captureCallback, handler)
        } catch (e: CameraAccessException) {
            onFatal("Falha ao aplicar controles da câmera: ${e.message}")
        } catch (e: IllegalStateException) {
            // sessão já fechada: parada ou reconfiguração em andamento
        }
    }

    /** Recorte centrado em (cx, cy), dentro do sensor ativo, com zoom digital. */
    private fun cropRegion(zoom: Float, cx: Float, cy: Float): Rect {
        val z = zoom.coerceIn(1f, maxZoom)
        val w = (activeArray.width() / z).toInt()
        val h = (activeArray.height() / z).toInt()
        val left = (cx - w / 2f).roundToInt().coerceIn(activeArray.left, activeArray.right - w)
        val top = (cy - h / 2f).roundToInt().coerceIn(activeArray.top, activeArray.bottom - h)
        return Rect(left, top, left + w, top + h)
    }

    private fun drain(encoder: MediaCodec) {
        val info = MediaCodec.BufferInfo()
        while (draining) {
            val index = try {
                encoder.dequeueOutputBuffer(info, 10_000)
            } catch (e: IllegalStateException) {
                break
            }
            if (index < 0) continue // INFO_TRY_AGAIN_LATER / INFO_OUTPUT_FORMAT_CHANGED

            val buffer = encoder.getOutputBuffer(index)
            if (buffer != null && info.size > 0) {
                buffer.position(info.offset)
                buffer.limit(info.offset + info.size)
                val data = ByteArray(info.size)
                buffer.get(data)
                val isConfig = (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                val isKey = (info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0
                sink(EncodedPacket(data, info.presentationTimeUs, isKey, isConfig))
            }
            encoder.releaseOutputBuffer(index, false)
            if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break
        }
    }
}
