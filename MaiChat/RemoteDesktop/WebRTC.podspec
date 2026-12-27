# Copied into the source-built SDK. CocoaPods uses :path, not a download.
require 'json'
pin = JSON.parse(File.read(File.join(__dir__, 'source.json'))).fetch('revision')
Pod::Spec.new do |s|
  s.name = 'WebRTC'
  # A prerelease of 0.0.0 sorts below CocoaPods’ implicit minimum of zero.
  s.version = "0.0.1.mc#{pin[0,12]}"
  s.summary = 'Google WebRTC from the MaiChat source pin'
  s.homepage = 'https://webrtc.org/'
  s.license = { :type => 'BSD', :file => 'LICENSE.md' }
  s.author = 'The WebRTC project authors'
  s.source = { :git => 'https://webrtc.googlesource.com/src.git', :commit => pin }
  s.ios.deployment_target = '16.0'
  s.vendored_frameworks = 'WebRTC.xcframework'
  s.preserve_paths = ['source.json', 'LICENSE.md']
  s.script_phase = {
    :name => 'Check WebRTC source revision',
    :script => 'python3 "$PODS_ROOT/../../../RemoteDesktop/webrtc/build.py" verify ios',
    :execution_position => :before_compile
  }
end
