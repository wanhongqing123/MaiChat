# Same native Google WebRTC framework as fetch-apple.sh. Pin the binary, not a floating archive.
Pod::Spec.new do |s|
  s.name = 'WebRTC'
  s.version = '159.0.0'
  s.summary = 'Google WebRTC native Apple SDK'
  s.homepage = 'https://github.com/stasel/WebRTC'
  s.license = { :type => 'BSD', :file => 'WebRTC.xcframework/LICENSE' }
  s.author = 'The WebRTC project authors'
  s.source = { :http => 'https://github.com/stasel/WebRTC/releases/download/159.0.0/WebRTC-M159.xcframework.zip',
               :sha256 => '34c3be7fbb40818e1f56215d58998811771692c8324d4583a1237ecc6fbaffa7' }
  s.ios.deployment_target = '16.0'
  s.vendored_frameworks = 'WebRTC.xcframework'
end
