import AppKit
import AVFoundation
import CoreMedia
import Darwin

// Receiver for "Webcam Android" (protocol in FrameServer.kt):
//   handshake "WCM1", then packets [u32 len][u8 flags][i64 ptsUs][payload H.264 Annex-B]
//   flags: bit0 = keyframe, bit1 = config (SPS/PPS)
// Usage: webcam-receiver [host] [port]  (default 127.0.0.1 9000, with `adb forward tcp:9000 tcp:9000`)
// Window keys: R rotates 90°, M mirrors, F full screen.

let protocolMagic: [UInt8] = Array("WCM1".utf8)
let headerSize = 13
let maxPayload = 64 << 20

// MARK: - Socket

func openSocket(host: String, port: UInt16) -> Int32? {
    let fd = socket(AF_INET, SOCK_STREAM, 0)
    guard fd >= 0 else { return nil }
    var addr = sockaddr_in()
    addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
    addr.sin_family = sa_family_t(AF_INET)
    addr.sin_port = port.bigEndian
    guard inet_pton(AF_INET, host, &addr.sin_addr) == 1 else {
        close(fd)
        return nil
    }
    let result = withUnsafePointer(to: &addr) { ptr in
        ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) {
            connect(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
        }
    }
    guard result == 0 else {
        close(fd)
        return nil
    }
    return fd
}

func readExactly(_ fd: Int32, _ count: Int) -> [UInt8]? {
    var buffer = [UInt8](repeating: 0, count: count)
    var received = 0
    while received < count {
        let n = buffer.withUnsafeMutableBytes { raw -> Int in
            recv(fd, raw.baseAddress! + received, count - received, 0)
        }
        if n <= 0 { return nil }
        received += n
    }
    return buffer
}

// MARK: - Decoding (H.264 -> CMSampleBuffer for the AVSampleBufferDisplayLayer)

final class Decoder {
    private var sps: [UInt8]?
    private var pps: [UInt8]?
    private var formatDescription: CMVideoFormatDescription?
    private var synced = false

    func reset() {
        sps = nil
        pps = nil
        formatDescription = nil
        synced = false
    }

    func decode(payload: [UInt8], flags: UInt8, pts: Int64) -> CMSampleBuffer? {
        var frameNALs: [[UInt8]] = []
        var sawParameterSets = false
        for nal in annexBUnits(payload) where !nal.isEmpty {
            switch nal[0] & 0x1F {
            case 7:
                sps = nal
                sawParameterSets = true
            case 8:
                pps = nal
                sawParameterSets = true
            case 9:
                continue // access unit delimiter
            default:
                frameNALs.append(nal)
            }
        }

        if sawParameterSets, let s = sps, let p = pps, let fd = makeFormat(s, p) {
            formatDescription = fd
        }
        guard let format = formatDescription, !frameNALs.isEmpty else { return nil }

        let isKey = (flags & 0x01) != 0 || frameNALs.contains { ($0[0] & 0x1F) == 5 }
        if !synced {
            guard isKey else { return nil } // only enters on a keyframe
            synced = true
        }

        // Annex-B -> AVCC: each NAL gets a 4-byte length prefix.
        var avcc: [UInt8] = []
        avcc.reserveCapacity(payload.count + 4 * frameNALs.count)
        for nal in frameNALs {
            let length = UInt32(nal.count).bigEndian
            withUnsafeBytes(of: length) { avcc.append(contentsOf: $0) }
            avcc.append(contentsOf: nal)
        }
        return makeSample(avcc, pts: pts, format: format)
    }

    private func annexBUnits(_ data: [UInt8]) -> [[UInt8]] {
        var units: [[UInt8]] = []
        var start: Int?
        var i = 0
        while i + 2 < data.count {
            if data[i] == 0, data[i + 1] == 0, data[i + 2] == 1 {
                if let s = start { units.append(trimTrailingZeros(data, s, i)) }
                i += 3
                start = i
            } else {
                i += 1
            }
        }
        if let s = start, s < data.count {
            units.append(Array(data[s...]))
        }
        return units
    }

    private func trimTrailingZeros(_ data: [UInt8], _ start: Int, _ end: Int) -> [UInt8] {
        var e = end
        while e > start && data[e - 1] == 0 { e -= 1 }
        return Array(data[start..<e])
    }

    private func makeFormat(_ s: [UInt8], _ p: [UInt8]) -> CMVideoFormatDescription? {
        var fd: CMVideoFormatDescription?
        let status = s.withUnsafeBufferPointer { sb in
            p.withUnsafeBufferPointer { pb -> OSStatus in
                let pointers: [UnsafePointer<UInt8>] = [sb.baseAddress!, pb.baseAddress!]
                let sizes: [Int] = [s.count, p.count]
                return CMVideoFormatDescriptionCreateFromH264ParameterSets(
                    allocator: kCFAllocatorDefault,
                    parameterSetCount: 2,
                    parameterSetPointers: pointers,
                    parameterSetSizes: sizes,
                    nalUnitHeaderLength: 4,
                    formatDescriptionOut: &fd)
            }
        }
        return status == noErr ? fd : nil
    }

    private func makeSample(_ data: [UInt8], pts: Int64, format: CMVideoFormatDescription) -> CMSampleBuffer? {
        let count = data.count
        var block: CMBlockBuffer?
        guard CMBlockBufferCreateWithMemoryBlock(
                allocator: kCFAllocatorDefault,
                memoryBlock: nil,
                blockLength: count,
                blockAllocator: kCFAllocatorDefault,
                customBlockSource: nil,
                offsetToData: 0,
                dataLength: count,
                flags: 0,
                blockBufferOut: &block) == kCMBlockBufferNoErr,
              let blockBuffer = block,
              CMBlockBufferReplaceDataBytes(with: data, blockBuffer: blockBuffer,
                                            offsetIntoDestination: 0, dataLength: count) == kCMBlockBufferNoErr
        else { return nil }

        var timing = CMSampleTimingInfo(
            duration: .invalid,
            presentationTimeStamp: CMTime(value: pts, timescale: 1_000_000),
            decodeTimeStamp: .invalid)
        var size = count
        var sample: CMSampleBuffer?
        guard CMSampleBufferCreateReady(
                allocator: kCFAllocatorDefault,
                dataBuffer: blockBuffer,
                formatDescription: format,
                sampleCount: 1,
                sampleTimingEntryCount: 1,
                sampleTimingArray: &timing,
                sampleSizeEntryCount: 1,
                sampleSizeArray: &size,
                sampleBufferOut: &sample) == noErr,
              let result = sample
        else { return nil }

        // Display as soon as decoded, without waiting for the clock: lower latency.
        if let attachments = CMSampleBufferGetSampleAttachmentsArray(result, createIfNecessary: true)
            as? [NSMutableDictionary], let first = attachments.first {
            first[kCMSampleAttachmentKey_DisplayImmediately] = kCFBooleanTrue
        }
        return result
    }
}

// MARK: - TCP client (own thread, reconnects automatically)

final class ReceiverClient {
    private let host: String
    private let port: UInt16
    private let onStatus: (String) -> Void
    private let onSample: (CMSampleBuffer) -> Void
    private let decoder = Decoder()

    init(host: String, port: UInt16,
         onStatus: @escaping (String) -> Void,
         onSample: @escaping (CMSampleBuffer) -> Void) {
        self.host = host
        self.port = port
        self.onStatus = onStatus
        self.onSample = onSample
    }

    func start() {
        let thread = Thread { self.runForever() }
        thread.name = "webcam-client"
        thread.start()
    }

    private func runForever() {
        while true {
            onStatus("connecting to \(host):\(port)")
            if let fd = openSocket(host: host, port: port) {
                session(fd)
                close(fd)
            }
            onStatus("no connection, retrying")
            Thread.sleep(forTimeInterval: 1)
        }
    }

    private func session(_ fd: Int32) {
        guard readExactly(fd, protocolMagic.count) == protocolMagic else {
            onStatus("invalid protocol (is the Android app on the right port?)")
            return
        }
        decoder.reset()
        onStatus("connected")

        while let header = readExactly(fd, headerSize) {
            let length = Int(header[0]) << 24 | Int(header[1]) << 16 | Int(header[2]) << 8 | Int(header[3])
            guard length > 0, length <= maxPayload else {
                onStatus("invalid packet")
                return
            }
            var pts: Int64 = 0
            for i in 5..<headerSize {
                pts = (pts << 8) | Int64(header[i])
            }
            guard let payload = readExactly(fd, length) else { return }
            if let sample = decoder.decode(payload: payload, flags: header[4], pts: pts) {
                onSample(sample)
            }
        }
    }
}

// MARK: - Window

final class VideoView: NSView {
    let display = AVSampleBufferDisplayLayer()

    var rotation = 0 {
        didSet { relayout() }
    }

    var mirrored = false {
        didSet { relayout() }
    }

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layer = CALayer()
        layer?.backgroundColor = NSColor.black.cgColor
        display.videoGravity = .resizeAspect
        layer?.addSublayer(display)
    }

    required init?(coder: NSCoder) {
        fatalError("not used")
    }

    override func layout() {
        super.layout()
        relayout()
    }

    private func relayout() {
        let swap = rotation % 180 != 0
        let b = bounds
        display.bounds = CGRect(x: 0, y: 0,
                                width: swap ? b.height : b.width,
                                height: swap ? b.width : b.height)
        display.position = CGPoint(x: b.midX, y: b.midY)
        // Rotates first and mirrors afterwards: the mirroring happens on screen, not on the original frame.
        let rotate = CGAffineTransform(rotationAngle: CGFloat(rotation) * .pi / 180)
        let mirror = mirrored ? CGAffineTransform(scaleX: -1, y: 1) : .identity
        display.setAffineTransform(rotate.concatenating(mirror))
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    private let window: NSWindow
    private let videoView = VideoView(frame: .zero)
    private let host: String
    private let port: UInt16
    private var client: ReceiverClient?
    private var keyMonitor: Any?
    private var frames = 0
    private var lastStat = Date()

    init(host: String, port: UInt16) {
        self.host = host
        self.port = port
        window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1280, height: 720),
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false)
        super.init()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        window.contentView = videoView
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        setTitle("waiting")

        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak self] event in
            self?.handleKey(event) ?? event
        }

        let c = ReceiverClient(
            host: host, port: port,
            onStatus: { [weak self] text in DispatchQueue.main.async { self?.setTitle(text) } },
            onSample: { [weak self] sample in DispatchQueue.main.async { self?.show(sample) } })
        client = c
        c.start()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    private func setTitle(_ status: String) {
        window.title = "Webcam Android · \(host):\(port) · \(status)"
    }

    private func show(_ sample: CMSampleBuffer) {
        let display = videoView.display
        if display.status == .failed { display.flush() }
        display.enqueue(sample)

        frames += 1
        let elapsed = Date().timeIntervalSince(lastStat)
        if elapsed >= 1, let fd = CMSampleBufferGetFormatDescription(sample) {
            let dim = CMVideoFormatDescriptionGetDimensions(fd)
            let fps = Double(frames) / elapsed
            setTitle(String(format: "%dx%d · %.0f fps", dim.width, dim.height, fps))
            frames = 0
            lastStat = Date()
        }
    }

    private func handleKey(_ event: NSEvent) -> NSEvent? {
        switch event.charactersIgnoringModifiers?.lowercased() {
        case "r": videoView.rotation = (videoView.rotation + 90) % 360
        case "m": videoView.mirrored.toggle()
        case "f": window.toggleFullScreen(nil)
        default: return event
        }
        return nil
    }
}

// MARK: - Entry point

let arguments = CommandLine.arguments
let host = arguments.count > 1 ? arguments[1] : "127.0.0.1"
let port = arguments.count > 2 ? (UInt16(arguments[2]) ?? 9000) : 9000

let app = NSApplication.shared
app.setActivationPolicy(.regular)
let appDelegate = AppDelegate(host: host, port: port)
app.delegate = appDelegate
app.run()
