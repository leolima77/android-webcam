package dev.leonardo.webcam

import java.io.BufferedOutputStream
import java.io.DataOutputStream
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

/** H.264 packet in Annex-B, already encoded by MediaCodec. */
class EncodedPacket(val data: ByteArray, val ptsUs: Long, val isKey: Boolean, val isConfig: Boolean)

private val MAGIC = "WCM1".toByteArray(Charsets.US_ASCII)
private const val QUEUE_CAPACITY = 8

/**
 * Protocol consumed by the Mac receiver:
 *   handshake: "WCM1"
 *   packet:    [int len][byte flags][long ptsUs][payload]   (big-endian)
 *   flags:     bit0 = keyframe, bit1 = config (SPS/PPS)
 *
 * One client at a time. A slow client does not block the camera: the backlog is dropped
 * and the stream resumes at the next keyframe.
 */
class FrameServer(
    val port: Int,
    val usbOnly: Boolean,
    private val onClientChanged: (String?) -> Unit,
    private val onNeedKeyframe: () -> Unit,
) {
    private val lock = Any()
    private var server: ServerSocket? = null
    private var client: ClientWriter? = null
    private var lastConfig: EncodedPacket? = null

    fun start() {
        val ss = ServerSocket()
        ss.reuseAddress = true
        val bind = if (usbOnly) InetAddress.getLoopbackAddress() else null
        ss.bind(InetSocketAddress(bind, port))
        server = ss
        thread(name = "frame-accept", isDaemon = true) {
            while (!ss.isClosed) {
                val socket = try {
                    ss.accept()
                } catch (e: IOException) {
                    break
                }
                attach(socket)
            }
        }
    }

    fun publish(packet: EncodedPacket) {
        synchronized(lock) {
            if (packet.isConfig) lastConfig = packet
            client?.offer(packet)
        }
    }

    fun stop() {
        server?.close()
        synchronized(lock) {
            client?.close()
            client = null
        }
    }

    private fun attach(socket: Socket) {
        socket.tcpNoDelay = true
        val writer = ClientWriter(socket, onNeedKeyframe, ::onWriterClosed)
        synchronized(lock) {
            client?.close()
            client = writer
            lastConfig?.let { writer.offer(it) }
        }
        writer.start()
        onNeedKeyframe()
        onClientChanged(socket.remoteSocketAddress.toString())
    }

    private fun onWriterClosed(writer: ClientWriter) {
        synchronized(lock) {
            if (client === writer) client = null
        }
        onClientChanged(null)
    }

    private class ClientWriter(
        private val socket: Socket,
        private val onOverflow: () -> Unit,
        private val onClosed: (ClientWriter) -> Unit,
    ) {
        private val queue = ArrayBlockingQueue<EncodedPacket>(QUEUE_CAPACITY)
        private val out = DataOutputStream(BufferedOutputStream(socket.getOutputStream(), 64 * 1024))
        private var config: EncodedPacket? = null
        @Volatile private var waitingKey = true
        @Volatile private var open = true

        fun offer(packet: EncodedPacket) {
            if (packet.isConfig) config = packet
            if (!packet.isConfig && waitingKey && !packet.isKey) return
            if (queue.offer(packet)) {
                if (packet.isKey) waitingKey = false
                return
            }
            // Slow client: drops the backlog and resumes at the next keyframe.
            queue.clear()
            config?.let { queue.offer(it) }
            waitingKey = true
            onOverflow()
        }

        fun start() {
            thread(name = "frame-writer", isDaemon = true) {
                try {
                    out.write(MAGIC)
                    while (open) {
                        val p = queue.poll(500, TimeUnit.MILLISECONDS) ?: continue
                        out.writeInt(p.data.size)
                        out.writeByte((if (p.isKey) 1 else 0) or (if (p.isConfig) 2 else 0))
                        out.writeLong(p.ptsUs)
                        out.write(p.data)
                        if (queue.isEmpty()) out.flush()
                    }
                } catch (e: IOException) {
                    // client disconnected
                } finally {
                    close()
                }
            }
        }

        fun close() {
            if (!open) return
            open = false
            runCatching { socket.close() }
            onClosed(this)
        }
    }
}
