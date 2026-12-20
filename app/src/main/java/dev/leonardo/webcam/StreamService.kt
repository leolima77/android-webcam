package dev.leonardo.webcam

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.wifi.WifiManager
import android.os.Binder
import android.os.IBinder
import android.os.PowerManager
import android.view.Surface
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.lifecycle.MutableLiveData
import java.net.Inet4Address
import java.net.NetworkInterface
import java.util.Collections
import java.util.concurrent.Executors
import kotlin.concurrent.thread

/** Estado mostrado na tela. */
data class StreamStatus(
    val running: Boolean,
    val headline: String,
    val detail: String,
    val error: Boolean = false,
)

object StreamState {
    val status = MutableLiveData(StreamStatus(false, "Iniciando…", ""))
}

/**
 * Dono da câmera, do encoder e do servidor. Não tem botão de parar: a transmissão
 * dura enquanto o app estiver aberto, e fechar o app encerra tudo.
 */
class StreamService : Service() {

    inner class LocalBinder : Binder() {
        val service: StreamService get() = this@StreamService
    }

    private val binder = LocalBinder()
    private val ops = Executors.newSingleThreadExecutor() // reconfigurações em ordem
    private var engine: CameraEngine? = null
    private var server: FrameServer? = null
    private var currentConfig: StreamConfig? = null
    private var previewSurface: Surface? = null
    private var address = ""
    @Volatile private var client: String? = null
    private var wakeLock: PowerManager.WakeLock? = null
    private var wifiLock: WifiManager.WifiLock? = null
    @Volatile private var closed = false

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        ensureChannel()
        ServiceCompat.startForeground(
            this, NOTIFICATION_ID, notification("Transmissão iniciando"), ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA,
        )
        return START_NOT_STICKY
    }

    override fun onBind(intent: Intent?): IBinder = binder

    override fun onDestroy() {
        closed = true
        teardown()
        ops.shutdown()
        super.onDestroy()
    }

    /** Inicia ou reconfigura a transmissão. O servidor fica de pé, então o Mac não precisa reconectar. */
    fun configure(cfg: StreamConfig) {
        ops.execute { applyConfig(cfg) }
    }

    fun attachPreview(surface: Surface?) {
        previewSurface = surface
        engine?.setPreview(surface)
    }

    fun updateControls(controls: Controls) {
        currentConfig = currentConfig?.copy(controls = controls)
        engine?.updateControls(controls)
    }

    /** Fechar o app: encerra a câmera e o serviço. */
    fun shutdown() {
        closed = true
        teardown()
        ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    private fun applyConfig(cfg: StreamConfig) {
        if (closed) return
        val old = engine
        engine = null
        old?.stop()
        try {
            acquireLocks()
            val s = server?.takeIf { it.port == cfg.port && it.usbOnly == cfg.usbOnly } ?: run {
                server?.stop()
                FrameServer(
                    port = cfg.port,
                    usbOnly = cfg.usbOnly,
                    onClientChanged = { addr ->
                        client = addr
                        refresh()
                    },
                    onNeedKeyframe = { engine?.requestKeyframe() },
                ).also { it.start() }
            }
            server = s
            address = if (cfg.usbOnly) "USB · 127.0.0.1:${cfg.port}" else "Wi-Fi · ${localIpv4()}:${cfg.port}"
            currentConfig = cfg

            val e = CameraEngine(this, cfg, sink = { s.publish(it) }, onFatal = { fail(it) })
            engine = e
            e.setPreview(previewSurface)
            e.start()
            refresh()
        } catch (ex: Exception) {
            fail("Não foi possível iniciar em ${cfg.width}×${cfg.height} @ ${cfg.fps} fps: ${ex.message ?: ex.javaClass.simpleName}")
        }
    }

    private fun refresh() {
        val cfg = currentConfig ?: return
        if (engine == null) return
        val who = if (client != null) "Mac conectado" else "aguardando o Mac"
        StreamState.status.postValue(
            StreamStatus(
                running = true,
                headline = "● AO VIVO · ${cfg.width}×${cfg.height} · ${cfg.fps} fps · ${cfg.bitrateMbps} Mbps",
                detail = "$address · $who",
            ),
        )
        getSystemService(NotificationManager::class.java)
            .notify(NOTIFICATION_ID, notification("Transmitindo · $who"))
    }

    /** Erro da câmera ou do encoder: mostra na tela, e o usuário pode tentar de novo. */
    private fun fail(message: String) {
        val e = engine
        engine = null
        ops.execute { e?.stop() }
        StreamState.status.postValue(StreamStatus(false, "Transmissão parada", message, error = true))
    }

    /** Libera câmera, encoder, servidor e locks. Idempotente. */
    private fun teardown() {
        val e = engine
        val s = server
        engine = null
        server = null
        client = null
        releaseLocks()
        thread(name = "stream-stop") {
            e?.stop()
            s?.stop()
        }
    }

    private fun acquireLocks() {
        if (wakeLock == null) {
            wakeLock = getSystemService(PowerManager::class.java)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "webcam:stream")
                .apply { acquire() }
        }
        if (wifiLock == null) {
            wifiLock = getSystemService(WifiManager::class.java)
                .createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "webcam:wifi")
                .apply { acquire() }
        }
    }

    private fun releaseLocks() {
        wakeLock?.takeIf { it.isHeld }?.release()
        wifiLock?.takeIf { it.isHeld }?.release()
        wakeLock = null
        wifiLock = null
    }

    private fun localIpv4(): String = try {
        Collections.list(NetworkInterface.getNetworkInterfaces())
            .filter { it.isUp && !it.isLoopback }
            .flatMap { Collections.list(it.inetAddresses) }
            .filterIsInstance<Inet4Address>()
            .joinToString { it.hostAddress.orEmpty() }
    } catch (e: Exception) {
        ""
    }

    private fun ensureChannel() {
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL_ID, "Transmissão da webcam", NotificationManager.IMPORTANCE_LOW),
        )
    }

    /** Sem botão de parar: a notificação só leva de volta ao app. */
    private fun notification(text: String): Notification {
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE,
        )
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.ic_menu_camera)
            .setContentTitle("Webcam Android")
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .build()
    }

    companion object {
        private const val CHANNEL_ID = "stream"
        private const val NOTIFICATION_ID = 1
    }
}
