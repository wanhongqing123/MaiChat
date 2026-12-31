#!/bin/bash
# Compile the product encoder alone. Use generated samples, no microphone,
# and decode the resulting M4A with the same PCM contract as the providers.
set -euo pipefail
cd "$(dirname "$0")/.."
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
{
  echo 'import AVFoundation'
  sed -n '/^enum VoiceRecordingFormat {$/,/^}$/p' MaiChat/Chat/MessageComposer.swift
  cat <<'SWIFT'
let dir = URL(fileURLWithPath: CommandLine.arguments[1])
for frames in [320, 16000, 16001, 48960] {
    let samples = (0..<frames).map { Int16(8000 * sin(Double($0) * 0.13)) }
    let url = dir.appendingPathComponent("voice-\(frames).m4a")
    try VoiceRecordingFormat.encode(samples.withUnsafeBytes { Data($0) }, to: url)
    let file = try AVAudioFile(forReading: url, commonFormat: .pcmFormatInt16, interleaved: true)
    precondition(file.fileFormat.streamDescription.pointee.mFormatID == kAudioFormatMPEG4AAC)
    precondition(file.processingFormat.sampleRate == 16000 && file.processingFormat.channelCount == 1)
    let buffer = AVAudioPCMBuffer(pcmFormat: file.processingFormat, frameCapacity: AVAudioFrameCount(file.length))!
    try file.read(into: buffer)
    precondition(abs(Int(buffer.frameLength) - frames) <= 1024)
    let result = UnsafeBufferPointer(start: buffer.int16ChannelData![0], count: Int(buffer.frameLength))
    precondition(result.contains { abs(Int($0)) > 2000 })
    print("AAC verified \(frames) -> \(buffer.frameLength)")
}
for invalid in [Data(), Data([1])] {
    do {
        try VoiceRecordingFormat.encode(invalid, to: dir.appendingPathComponent("invalid.m4a"))
        fatalError("invalid audio accepted")
    } catch {}
}
SWIFT
} > "$out/main.swift"
xcrun swiftc "$out/main.swift" -o "$out/test"
"$out/test" "$out"
