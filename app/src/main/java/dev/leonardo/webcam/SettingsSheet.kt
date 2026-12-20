package dev.leonardo.webcam

import android.app.Dialog
import android.content.Context
import android.util.Size
import android.view.Gravity
import android.view.LayoutInflater
import android.view.View
import android.view.WindowManager
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.SeekBar
import com.google.android.material.textfield.MaterialAutoCompleteTextView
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
    private var exposureMax = 0
    private var exposureStepEv = 1f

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
        b.buttonResetExposure.setOnClickListener { resetExposure() }
        b.seekExposure.onChanged { progress ->
            val index = exposureMin + progress
            renderExposure(index)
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
        setDropdown(b.dropdownCamera, cameras.map { it.label }, index) { i -> chooseCamera(cameras[i].id) }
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
        // (0, 0) means the default preset; show 1080p as selected instead of the first (largest) item.
        val current = if (draft.width == 0 && draft.height == 0) {
            presets.indexOfFirst { it.name == DEFAULT_PRESET }.coerceAtLeast(0)
        } else {
            presets.indexOfFirst { it.size.width == draft.width && it.size.height == draft.height }.coerceAtLeast(0)
        }
        presets.getOrNull(current)?.let { draft = draft.copy(width = it.size.width, height = it.size.height) }
        setDropdown(b.dropdownResolution, presets.map { it.label }, current) { i -> chooseResolution(camId, i) }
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
        setDropdown(b.dropdownFps, fpsOptions.map { "$it fps" }, fpsOptions.indexOf(fps)) { i ->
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
        exposureMax = exposure.last
        exposureStepEv = Capabilities.exposureStep(context, camId)
        b.seekExposure.max = exposureMax - exposureMin
        b.seekExposure.progress = (draft.controls.exposureIndex - exposureMin).coerceIn(0, b.seekExposure.max)
        renderExposure(exposureMin + b.seekExposure.progress)

        b.seekZoom.max = ((Capabilities.maxZoom(context, camId) - 1f) * 10).roundToInt()
        syncZoomSeek()
        b.switchTorch.isEnabled = Capabilities.hasFlash(context, camId)
    }

    /** The index with 0 EV (0 on symmetric ranges, the nearest end otherwise). */
    private fun zeroExposureIndex(): Int = 0.coerceIn(exposureMin, exposureMax)

    /** Shows the exposure in EV and offers Reset only when it is not at 0 EV. */
    private fun renderExposure(index: Int) {
        val ev = index * exposureStepEv
        val rounded = (Math.round(ev * 10f) / 10f) + 0f // + 0f turns -0.0 into 0.0
        b.textExposure.text = if (rounded == 0f) "%.1f EV".format(0f) else "%+.1f EV".format(rounded)
        b.buttonResetExposure.visibility = if (index == zeroExposureIndex()) View.GONE else View.VISIBLE
    }

    private fun resetExposure() {
        b.seekExposure.progress = zeroExposureIndex() - exposureMin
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
     * Fills an exposed dropdown menu. Text is set with filter=false so the adapter list is not
     * filtered; the click listener is detached while the items are replaced, so the initial
     * selection does not fire a pick.
     */
    private fun setDropdown(
        view: MaterialAutoCompleteTextView,
        labels: List<String>,
        selected: Int,
        onPick: (Int) -> Unit,
    ) {
        view.onItemClickListener = null
        view.setAdapter(ArrayAdapter(context, android.R.layout.simple_list_item_1, labels))
        view.setText(labels.getOrNull(selected) ?: "", false)
        view.onItemClickListener = AdapterView.OnItemClickListener { _, _, position, _ ->
            if (position in labels.indices) onPick(position)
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
