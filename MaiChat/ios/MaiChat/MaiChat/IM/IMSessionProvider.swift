// 创作中心与连接器共享的会话接口。业务持有此协议，句柄和 C 回调仅属于提供者。
import Foundation

enum IMSessionEvent: Int32, Sendable {
    case connected = 1, disconnected, message, error
}

struct IMSessionConfiguration: Sendable {
    let url, token, nodes, certificate, proxy, cachePath: String
}

protocol IMSessionProvider: AnyObject {
    func start(_ configuration: IMSessionConfiguration) -> Bool
    func renew(token: String, nodes: String) -> Bool
    func request(id: String, operation: String, body: Data) -> Bool
    func stop()
}

typealias IMSessionListener = @Sendable (IMSessionEvent, Data) -> Void

enum IMSessionProviderFactory {
    // Provider selection is independent of the ordinary chat preference.
    static func make(listener: @escaping IMSessionListener) -> (any IMSessionProvider)? {
        NativeSessionProvider(listener: listener)
    }
}

// Callback storage is immutable. The native client joins its worker in destroy,
// so this storage remains alive until the last callback has returned.
private final class SessionEventSink: Sendable {
    let receive: IMSessionListener
    init(_ receive: @escaping IMSessionListener) { self.receive = receive }
}

private func sessionProviderEvent(_ context: UnsafeMutableRawPointer?, _ type: Int32,
                                  _ bytes: UnsafePointer<CChar>?, _ length: Int) {
    guard let context, let event = IMSessionEvent(rawValue: type) else { return }
    let sink = Unmanaged<SessionEventSink>.fromOpaque(context).takeUnretainedValue()
    sink.receive(event, bytes.map { Data(bytes: $0, count: length) } ?? Data())
}

// All handle operations run on the owning actor. No provider type escapes.
private final class NativeSessionProvider: IMSessionProvider {
    private let sink: SessionEventSink
    private var handle: OpaquePointer?

    init?(listener: @escaping IMSessionListener) {
        sink = SessionEventSink(listener)
        handle = maiimSessionCreate(sessionProviderEvent, Unmanaged.passUnretained(sink).toOpaque())
        if handle == nil { return nil }
    }

    func start(_ configuration: IMSessionConfiguration) -> Bool {
        guard let handle else { return false }
        maiimSessionSetNodes(handle, configuration.nodes)
        maiimSessionSetCache(handle, configuration.cachePath)
        return maiimSessionStart(handle, configuration.url, configuration.token,
                                 configuration.certificate, configuration.proxy) == 1
    }

    func renew(token: String, nodes: String) -> Bool {
        guard let handle else { return false }
        maiimSessionSetNodes(handle, nodes)
        return maiimSessionUpdateBearer(handle, token) == 1
    }

    func request(id: String, operation: String, body: Data) -> Bool {
        guard let handle else { return false }
        return body.withUnsafeBytes { bytes in
            maiimSessionRequest(handle, id, operation, bytes.baseAddress?.assumingMemoryBound(to: CChar.self), body.count) == 1
        }
    }

    func stop() {
        guard let handle else { return }
        self.handle = nil
        withExtendedLifetime(sink) { maiimSessionDestroy(handle) }
    }

    deinit { stop() }
}
