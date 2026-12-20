package dev.leonardo.webcam

import android.os.Parcelable
import kotlinx.parcelize.Parcelize

/** Ajustes que mudam com a câmera já transmitindo, sem reiniciar o encoder. */
@Parcelize
data class Controls(
    val torch: Boolean = false,
    val exposureIndex: Int = 0,
    val zoom: Float = 1f,
    val stabilization: Boolean = false,
    /** Recorte da câmera acompanha o rosto (exige zoom ≥ 1,5x). */
    val faceFollow: Boolean = false,
) : Parcelable

@Parcelize
data class StreamConfig(
    val cameraId: String,
    val width: Int,
    val height: Int,
    val fps: Int,
    val bitrateMbps: Int,
    val port: Int,
    /** true: escuta só em 127.0.0.1 (adb forward). false: todas as interfaces (Wi-Fi). */
    val usbOnly: Boolean = true,
    val controls: Controls = Controls(),
) : Parcelable
