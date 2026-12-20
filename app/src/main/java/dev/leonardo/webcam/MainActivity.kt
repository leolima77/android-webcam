package dev.leonardo.webcam

import android.Manifest
import android.content.ComponentName
import android.content.res.ColorStateList
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.os.IBinder
import android.view.Gravity
import android.view.SurfaceHolder
import android.view.View
import android.widget.FrameLayout
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import dev.leonardo.webcam.databinding.ActivityMainBinding

/**
 * Opening the app starts the stream. Closing the app ends it. There is no stop button.
 */
class MainActivity : AppCompatActivity() {

    private lateinit var b: ActivityMainBinding
    private var settings = Settings()
    private var service: StreamService? = null
    private var bound = false

    private val permissionRequest = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions(),
    ) { granted ->
        if (granted[Manifest.permission.CAMERA] == true) {
            beginStreaming()
        } else {
            StreamState.status.postValue(
                StreamStatus(false, "No camera access", "Grant the permission and reopen the app.", error = true),
            )
        }
    }

    private val connection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, binder: IBinder?) {
            service = (binder as StreamService.LocalBinder).service
            applyConfig()
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            service = null
        }
    }

    private val previewCallback = object : SurfaceHolder.Callback {
        override fun surfaceCreated(holder: SurfaceHolder) = Unit

        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
            service?.attachPreview(holder.surface)
        }

        override fun surfaceDestroyed(holder: SurfaceHolder) {
            service?.attachPreview(null)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        b = ActivityMainBinding.inflate(layoutInflater)
        setContentView(b.root)
        settings = SettingsStore.load(this)

        b.preview.holder.addCallback(previewCallback)
        b.statusRetry.setOnClickListener { beginStreaming() }
        b.buttonSettings.setOnClickListener { openSettings() }
        StreamState.status.observe(this) { render(it) }

        if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            beginStreaming()
        } else {
            permissionRequest.launch(
                buildList {
                    add(Manifest.permission.CAMERA)
                    if (Build.VERSION.SDK_INT >= 33) add(Manifest.permission.POST_NOTIFICATIONS)
                }.toTypedArray(),
            )
        }
    }

    private fun beginStreaming() {
        ContextCompat.startForegroundService(this, Intent(this, StreamService::class.java))
        if (service != null) {
            applyConfig()
        } else if (!bound) {
            bound = bindService(Intent(this, StreamService::class.java), connection, BIND_AUTO_CREATE)
        }
    }

    /** Applies the current preferences: starts or reconfigures the stream. */
    private fun applyConfig() {
        val s = service ?: return
        val cfg = resolveStream(this, settings)
        if (cfg == null) {
            StreamState.status.postValue(
                StreamStatus(false, "No camera available", "This device exposed no cameras to the app.", error = true),
            )
            return
        }
        fitPreview(cfg)
        s.configure(cfg)
    }

    /** Preview with the stream's aspect ratio, using the buffer size the camera accepts. */
    private fun fitPreview(cfg: StreamConfig) {
        val preview = Capabilities.previewSize(this, cfg.cameraId, cfg.width, cfg.height)
        b.preview.visibility = if (preview != null) View.VISIBLE else View.GONE
        if (preview == null) return
        b.root.post {
            val ratio = cfg.width.toFloat() / cfg.height
            var w = b.root.width
            var h = (w / ratio).toInt()
            if (h > b.root.height) {
                h = b.root.height
                w = (h * ratio).toInt()
            }
            b.preview.layoutParams = FrameLayout.LayoutParams(w, h, Gravity.CENTER)
            b.preview.holder.setFixedSize(preview.width, preview.height)
        }
    }

    /**
     * Status pill: a single line with the dot color showing the state. The live overlay does not
     * show the connection detail; the second line is reserved for error guidance.
     */
    private fun render(status: StreamStatus) {
        b.statusHeadline.text = status.headline
        val detail = if (status.error) status.detail else ""
        b.statusDetail.text = detail
        b.statusDetail.visibility = if (detail.isEmpty()) View.GONE else View.VISIBLE
        b.statusRetry.visibility = if (status.error) View.VISIBLE else View.GONE
        val color = when {
            status.error -> R.color.status_error
            status.running -> R.color.status_live
            else -> R.color.status_idle
        }
        b.statusDot.backgroundTintList = ColorStateList.valueOf(ContextCompat.getColor(this, color))
    }

    private fun openSettings() {
        SettingsSheet(
            context = this,
            initial = settings,
            onLive = { controls ->
                settings = settings.copy(controls = controls)
                SettingsStore.save(this, settings)
                service?.updateControls(controls)
            },
            onRestart = { updated ->
                settings = updated
                SettingsStore.save(this, settings)
                applyConfig()
            },
        ).show()
    }

    override fun onDestroy() {
        if (bound) {
            unbindService(connection)
            bound = false
        }
        if (isFinishing) {
            // App closed: the stream ends with it.
            service?.shutdown() ?: stopService(Intent(this, StreamService::class.java))
        }
        super.onDestroy()
    }
}
