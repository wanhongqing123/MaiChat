// Completed recordings use the providers' one-sentence HTTP APIs. Both
// accept mono 16-bit 16 kHz PCM and return one final result per request.
import Foundation
import CryptoKit

enum RecordedSpeechRequest {
    enum Provider: Sendable {
        case aliyun(MaiChatAliyunASRCredential)
        case tencent(MaiChatASRCredential)
    }

    struct Request: Sendable {
        let url: URL
        let auth: SpeechRequestAuth
        let body: Data
    }

    // Raw PCM is 32,000 bytes/s. At 60 s, even Tencent's base64 JSON
    // remains under 3 MB. Longer recordings split at a quiet 20 ms boundary
    // near the end of each minute without dropping or duplicating samples.
    static let limit = 60 * 32_000

    static func chunks(_ pcm: Data) throws -> [Range<Int>] {
        guard !pcm.isEmpty, pcm.count.isMultiple(of: 2) else {
            throw SpeechRecognitionError.service("录音数据不完整")
        }
        var ranges = [Range<Int>]()
        var start = 0
        while pcm.count - start > limit {
            // Reserve at least two seconds for the tail of a longer message.
            let last = min(start + limit, pcm.count - 64_000)
            var best = last, minimum = Int.max
            for end in stride(from: last, through: last - 64_000, by: -640) {
                var energy = 0
                for i in stride(from: end - 640, to: end, by: 2) {
                    let raw = UInt16(pcm[i]) | (UInt16(pcm[i + 1]) << 8)
                    energy += abs(Int(Int16(bitPattern: raw)))
                }
                if energy < minimum { minimum = energy; best = end }
                if energy == 0 { break }
            }
            ranges.append(start..<best)
            start = best
        }
        ranges.append(start..<pcm.count)
        return ranges
    }

    static func recognize(_ pcm: Data, provider: Provider,
                          post: @Sendable (Request) async throws -> MaiChatHttpResponse = send) async throws -> String {
        var parts: [String] = []
        for range in try chunks(pcm) {
            try Task.checkCancellation()
            let request = try makeRequest(pcm.subdata(in: range), provider: provider)
            let reply = try await post(request)
            try Task.checkCancellation()
            let text = try decode(reply, provider: provider)
            if !text.isEmpty { parts.append(text) }
        }
        return parts.joined(separator: "\n")
    }

    private static func send(_ r: Request) async throws -> MaiChatHttpResponse {
        try await MaiChatHttpClient.request(url: r.url, method: "POST", body: r.body,
                                           maximumResponseBytes: 128 * 1024, speech: r.auth)
    }

    static func makeRequest(_ pcm: Data, provider: Provider,
                            date: Date = Date()) throws -> Request {
        guard !pcm.isEmpty, pcm.count <= limit else { throw MaiChatHttpClientError.invalidRequest }
        switch provider {
        case .aliyun(let credential):
            guard credential.isReusable(at: date),
                  var url = URLComponents(string: "https://nls-gateway-cn-shanghai.aliyuncs.com/stream/v1/asr")
            else { throw SpeechRecognitionError.unavailable }
            url.queryItems = [
                URLQueryItem(name: "appkey", value: credential.appKey),
                URLQueryItem(name: "format", value: "pcm"),
                URLQueryItem(name: "sample_rate", value: "16000"),
                URLQueryItem(name: "enable_punctuation_prediction", value: "true"),
                URLQueryItem(name: "enable_inverse_text_normalization", value: "true")
            ]
            guard let endpoint = url.url else { throw MaiChatHttpClientError.invalidRequest }
            return Request(url: endpoint, auth: .init(token: credential.token), body: pcm)
        case .tencent(let credential):
            guard credential.isReusable(at: date) else { throw SpeechRecognitionError.unavailable }
            let body = try JSONSerialization.data(withJSONObject: [
                "EngSerViceType": "16k_zh", "SourceType": 1, "VoiceFormat": "pcm",
                "Data": pcm.base64EncodedString(), "DataLen": pcm.count, "SubServiceType": 2,
                "ProjectId": 0
            ], options: [.sortedKeys, .withoutEscapingSlashes])
            let host = "asr.tencentcloudapi.com"
            let timestamp = Int64(date.timeIntervalSince1970)
            let formatter = DateFormatter()
            formatter.locale = Locale(identifier: "en_US_POSIX")
            formatter.timeZone = TimeZone(secondsFromGMT: 0)
            formatter.dateFormat = "yyyy-MM-dd"
            let day = formatter.string(from: date)
            let scope = day + "/asr/tc3_request"
            let signed = "content-type;host;x-tc-action"
            let headers = "content-type:application/json\nhost:\(host)\nx-tc-action:sentencerecognition\n"
            let canonical = "POST\n/\n\n" + headers + "\n" + signed + "\n" + hex(SHA256.hash(data: body))
            let input = "TC3-HMAC-SHA256\n\(timestamp)\n\(scope)\n" + hex(SHA256.hash(data: Data(canonical.utf8)))
            var key = SymmetricKey(data: Data(("TC3" + credential.secretKey).utf8))
            for part in [day, "asr", "tc3_request"] {
                key = SymmetricKey(data: Data(HMAC<SHA256>.authenticationCode(for: Data(part.utf8), using: key)))
            }
            let signature = hex(HMAC<SHA256>.authenticationCode(for: Data(input.utf8), using: key))
            let authorization = "TC3-HMAC-SHA256 Credential=\(credential.secretId)/\(scope), SignedHeaders=\(signed), Signature=\(signature)"
            guard let endpoint = URL(string: "https://\(host)/") else { throw MaiChatHttpClientError.invalidRequest }
            return Request(url: endpoint, auth: .init(token: credential.token,
                authorization: authorization, timestamp: timestamp), body: body)
        }
    }

    private static func hex(_ bytes: some Sequence<UInt8>) -> String {
        bytes.map { String(format: "%02x", $0) }.joined()
    }

    private static func decode(_ reply: MaiChatHttpResponse, provider: Provider) throws -> String {
        // Never display or log the provider response body or signed request.
        guard let json = try? JSONSerialization.jsonObject(with: reply.body) as? [String: Any] else {
            throw SpeechRecognitionError.service("语音识别服务响应异常（HTTP \(reply.statusCode)）")
        }
        let text: String?
        switch provider {
        case .aliyun:
            guard let status = json["status"] as? Int, status == 20_000_000 else {
                throw SpeechRecognitionError.service(AliyunSpeechTranscript.failureMessage(
                    status: json["status"] as? Int ?? reply.statusCode))
            }
            text = json["result"] as? String
        case .tencent:
            guard let response = json["Response"] as? [String: Any], response["Error"] == nil else {
                throw SpeechRecognitionError.service("腾讯云一句话识别请求失败")
            }
            text = response["Result"] as? String
        }
        guard reply.statusCode == 200, let text else { throw MaiChatHttpClientError.invalidResponse }
        return text.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}
