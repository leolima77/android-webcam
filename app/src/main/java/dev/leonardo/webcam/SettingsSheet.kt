package dev.leonardo.webcam

import android.app.Dialog
import android.content.Context
import android.util.Size
import android.view.Gravity
import android.view.LayoutInflater
import android.view.View
import android.view.WindowManager
import android.widget.SeekBar
import com.google.android.material.chip.Chip
import com.google.android.material.chip.ChipGroup
import dev.leonardo.webcam.databinding.SheetSettingsBinding
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * Side settings panel. Nothing needs "Apply":
 * - Zoom, exposure, torch, stabilization and face follow take effect immediately (onLive).
 * - Camera, resolution, fps and connection restart the stream as soon as they change (onRestart).
 * - Bitrate is not adjustable: it is calculated from the resolution and fps.
 */
class SettingsSheet(
    private val context: Context,
    initial: Settings,
    private val onLive: (Controls) -> Unit,
    private val onRestart: (Settings) -> Unit,
) {
    private val cameras = Capabilities.cameras(context)
    private val dialog = Dialog(context, R.style.Theme_Webcam)
    private val b = SheetSettingsBinding.inflate(LayoutInflater.from(context))
    private var draft = initial.copy(bitrateMbps = 0)
    private var presets: List<Preset> = emptyList()
    private var fpsOptions: List<Int> = emptyList()
    private var exposureMin = 0

    init {
        dialog.setContentView(b.root)
        dialog.window?.apply {
            setLayout(panelWidth(), WindowManager.LayoutParams.MATCH_PARENT)
            setGravity(Gravity.END)
            setBackgroundDrawableResource(R.drawable.bg_panel)
        }

        // Initial states before attaching the listeners, to avoid firing false events.
        b.switchTorch.isChecked = draft.controls.torch
        b.switchStabilization.isChecked = draft.controls.stabilization
        b.switchFaceFollow.isChecked = draft.controls.faceFollow
        b.switchUsbOnly.isChecked = draft.usbOnly

        b.buttonClose.setOnClickListener { dialog.dismiss() }
        b.seekExposure.onChanged { progress ->
            val index = exposureMin + progress
            b.textExposure.text = index.toString()
            setControls(draft.controls.copy(exposureIndex = index))
        }
        b.seekZoom.onChanged { progress ->
            val zoom = zoomOf(progress)
            b.textZoom.text = "%.1f×".format(zoom)
            setControls(draft.controls.copy(zoom = zoom))
        }
        b.switchTorch.setOnCheckedChangeListener { _, on -> setControls(draft.controls.copy(torch = on)) }
        b.switchStabilization.setOnCheckedChangeListener { _, on ->
            setControls(draft.controls.copy(stabilization = on))
        }
        b.switchFaceFollow.setOnCheckedChangeListener { _, on ->
            setControls(
                draft.controls.copy(
                    faceFollow = on,
                    zoom = if (on) max(draft.controls.zoom, FACE_MIN_ZOOM) else draft.controls.zoom,
                ),
            )
            syncZoomSeek()
        }
        b.switchUsbOnly.setOnCheckedChangeListener { _, on ->
            if (on == draft.usbOnly) return@setOnCheckedChangeListener
            draft = draft.copy(usbOnly = on)
            onRestart(draft)
        }

        populateCamera()
    }

    fun show() = dialog.show()

    private fun panelWidth(): Int {
        val screen = context.resources.displayMetrics.widthPixels
        val maxWidth = (context.resources.displayMetrics.density * 420).toInt()
        return minOf(maxWidth, screen * 2 / 5)
    }

    private fun setControls(c: Controls) {
        draft = draft.copy(controls = c)
        onLive(c)
    }

    private fun populateCamera() {
        if (cameras.isEmpty()) return
        val index = cameras.indexOfFirst { it.id == draft.cameraId }.coerceAtLeast(0)
        draft = draft.copy(cameraId = cameras[index].id)
        fillChips(b.chipCamera, cameras.map { it.label }, index) { i -> chooseCamera(cameras[i].id) }
        loadCamera(cameras[index].id)
    }

    private fun chooseCamera(camId: String) {
        if (camId == draft.cameraId) return
        draft = draft.copy(cameraId = camId, width = 0, height = 0)
        loadCamera(camId)
        onRestart(draft)
    }

    /** Loads everything that depends on the chosen camera. Does not restart anything by itself. */
    private fun loadCamera(camId: String) {
        presets = resolutionPresets(Capabilities.sizes(context, camId))
        // (0, 0) means the default preset; show 1080p as selected instead of the first (largest) chip.
        val current = if (draft.width == 0 && draft.height == 0) {
            presets.indexOfFirst { it.name == DEFAULT_PRESET }.coerceAtLeast(0)
        } else {
            presets.indexOfFirst { it.size.width == draft.width && it.size.height == draft.height }.coerceAtLeast(0)
        }
        presets.getOrNull(current)?.let { draft = draft.copy(width = it.size.width, height = it.size.height) }
        fillChips(b.chipResolution, presets.map { it.label }, current) { i -> chooseResolution(camId, i) }
        loadFps(camId)
        loadCameraControls(camId)

        val supportsFace = Capabilities.faceDetectSupported(context, camId)
        b.switchFaceFollow.isEnabled = supportsFace
        b.subFaceFollow.text = if (supportsFace) {
            "Crops the image around your face, with a minimum zoom of 1.5×"
        } else {
            "Unavailable on this camera"
        }
    }

    private fun chooseResolution(camId: String, index: Int) {
        val size = presets.getOrNull(index)?.size ?: return
        if (size.width == draft.width && size.height == draft.height) return
        draft = draft.copy(width = size.width, height = size.height)
        loadFps(camId)
        onRestart(draft)
    }

    private fun loadFps(camId: String) {
        fpsOptions = Capabilities.fpsOptions(context, camId, Size(draft.width, draft.height))
        val fps = when {
            draft.fps in fpsOptions -> draft.fps
            else -> fpsOptions.lastOrNull { it <= 30 } ?: fpsOptions.firstOrNull()
        } ?: return
        draft = draft.copy(fps = fps)
        fillChips(b.chipFps, fpsOptions.map { "$it fps" }, fpsOptions.indexOf(fps)) { i ->
            chooseFps(fpsOptions[i])
        }
    }

    private fun chooseFps(fps: Int) {
        if (fps == draft.fps) return
        draft = draft.copy(fps = fps)
        onRestart(draft)
    }

    private fun loadCameraControls(camId: String) {
        val exposure = Capabilities.exposureRange(context, camId)
        exposureMin = exposure.first
        b.seekExposure.max = exposure.last - exposure.first
        b.seekExposure.progress = (draft.controls.exposureIndex - exposureMin).coerceIn(0, b.seekExposure.max)
        b.textExposure.text = (exposureMin + b.seekExposure.progress).toString()

        b.seekZoom.max = ((Capabilities.maxZoom(context, camId) - 1f) * 10).roundToInt()
        syncZoomSeek()
        b.switchTorch.isEnabled = Capabilities.hasFlash(context, camId)
    }

    /** With face follow, the minimum zoom is 1.5×: the crop needs slack to move. */
    private fun syncZoomSeek() {
        val minProgress = if (draft.controls.faceFollow) progressOf(FACE_MIN_ZOOM) else 0
        b.seekZoom.min = minProgress
        val zoom = zoomOf(max(progressOf(draft.controls.zoom), minProgress))
        b.seekZoom.progress = progressOf(zoom)
        b.textZoom.text = "%.1f×".format(zoom)
        if (zoom != draft.controls.zoom) setControls(draft.controls.copy(zoom = zoom))
    }

    /**
     * Fills a chip group. The listener is removed before clearing, so that swapping
     * the chips does not fire false selections, and it is only restored after the initial selection.
     */
    private fun fillChips(group: ChipGroup, labels: List<String>, selected: Int, onPick: (Int) -> Unit) {
        group.setOnCheckedStateChangeListener(null)
        group.removeAllViews()
        labels.forEachIndexed { index, label ->
            group.addView(
                Chip(context).apply {
                    id = View.generateViewId()
                    text = label
                    isCheckable = true
                    tag = index
                },
            )
        }
        group.check(group.getChildAt(selected)?.id ?: View.NO_ID)
        group.setOnCheckedStateChangeListener { g, ids ->
            val chip = ids.firstOrNull()?.let { g.findViewById<Chip>(it) } ?: return@setOnCheckedStateChangeListener
            onPick(chip.tag as Int)
        }
    }

    private fun zoomOf(progress: Int): Float = 1f + progress / 10f

    private fun progressOf(zoom: Float): Int = ((zoom - 1f) * 10).roundToInt()

    private companion object {
        const val FACE_MIN_ZOOM = 1.5f
    }
}

private fun SeekBar.onChanged(block: (Int) -> Unit) {
    setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
        override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) = block(progress)
        override fun onStartTrackingTouch(seekBar: SeekBar?) = Unit
        override fun onStopTrackingTouch(seekBar: SeekBar?) = Unit
    })
}
