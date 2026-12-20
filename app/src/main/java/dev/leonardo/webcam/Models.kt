package dev.leonardo.webcam

import android.os.Parcelable
import kotlinx.parcelize.Parcelize

/** Settings that change while the camera is already streaming, without restarting the encoder. */
@Parcelize
data class Controls(
    val torch: Boolean = false,
    val exposureIndex: Int = 0,
    val zoom: Float = 1f,
    val stabilization: Boolean = false,
    /** The camera crop follows the face (requires zoom ≥ 1.5x). */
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
    /** true: listens only on 127.0.0.1 (adb forward). false: all interfaces (Wi-Fi). */
    val usbOnly: Boolean = true,
    val controls: Controls = Controls(),
) : Parcelable
