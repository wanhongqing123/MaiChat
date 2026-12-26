package com.kongshang.maichat;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.SurfaceTexture;
import android.hardware.Camera;
import android.media.CamcorderProfile;
import android.media.MediaRecorder;
import android.media.ExifInterface;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.TextureView;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.TextView;
import android.widget.Toast;
import android.widget.VideoView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;

/** Private phone capture for both composers. Only an explicit confirmation transfers
 * a file to the original owner. The separate agent photo request stays photo-only. */
@SuppressWarnings("deprecation")
public final class ComposerCaptureActivity extends Activity implements TextureView.SurfaceTextureListener {
    private File photo, video;
    private TextureView preview;
    private ImageView still;
    private VideoView playback;
    private TextView hint, button, retake, accept;
    private Camera camera;
    private MediaRecorder recorder;
    private CamcorderProfile profile;
    private boolean active, reviewing, movie, delivered, saving, silent;
    private int rotation;
    private final Shutter shutter = new Shutter();
    private final Runnable hold = this::record;
    private final java.util.concurrent.ExecutorService images =
        java.util.concurrent.Executors.newSingleThreadExecutor();

    static Intent intent(Context context, File target) {
        return new Intent(context, ComposerCaptureActivity.class).putExtra("output", target.getAbsolutePath());
    }

    static File result(File target, Intent data) {
        return data != null && data.getBooleanExtra("video", false) ? videoFor(target) : target;
    }

    private static File videoFor(File target) { return new File(target.getPath() + ".mp4"); }

    // A long press consumes the pending tap even if permission or recording fails.
    static final class Shutter {
        private boolean pending;
        void down() { pending = true; }
        void cancel() { pending = false; }
        boolean beginVideo() { return consume(); }
        boolean photoOnRelease() { return consume(); }
        private boolean consume() { boolean result = pending; pending = false; return result; }
    }

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        String path = getIntent().getStringExtra("output");
        if (path == null || checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            finish();
            return;
        }
        photo = new File(path);
        video = videoFor(photo);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        preview = new TextureView(this);
        root.addView(preview);
        preview.setSurfaceTextureListener(this);
        still = new ImageView(this);
        still.setScaleType(ImageView.ScaleType.FIT_CENTER);
        root.addView(still);
        playback = new VideoView(this);
        root.addView(playback, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        hint = control(root, "", Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 112, -1, 44);
        hint.setTextSize(14);
        control(root, "取消", Gravity.BOTTOM | Gravity.START, 32).setOnClickListener(v -> finish());
        button = control(root, "", Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 24, dp(72), 72);
        button.setBackground(MaiChatTheme.bordered(Color.WHITE, Color.LTGRAY, 36, this));
        button.setContentDescription("轻触拍照，长按录像");
        button.setOnClickListener(v -> takePhoto());
        button.setOnLongClickListener(v -> {
            if (recorder == null) { shutter.down(); record(); }
            else stopRecording(true);
            return true;
        });
        button.setOnTouchListener((v, e) -> {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    shutter.down();
                    button.postDelayed(hold, ViewConfiguration.getLongPressTimeout());
                    break;
                case MotionEvent.ACTION_UP:
                    button.removeCallbacks(hold);
                    if (recorder != null) stopRecording(true);
                    else if (shutter.photoOnRelease()) v.performClick();
                    break;
                case MotionEvent.ACTION_POINTER_DOWN:
                case MotionEvent.ACTION_CANCEL:
                    cancelGesture();
                    break;
                default: break;
            }
            return true;
        });
        retake = control(root, "重拍", Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 32);
        retake.setOnClickListener(v -> resetPreview());
        accept = control(root, "确认", Gravity.BOTTOM | Gravity.END, 32);
        accept.setOnClickListener(v -> {
            if (!reviewing || (movie ? video : photo).length() == 0) return;
            delivered = true;
            setResult(RESULT_OK, new Intent().putExtra("video", movie));
            finish();
        });
        setContentView(root);
        resetPreview();
    }

    private TextView control(FrameLayout root, String label, int gravity, int bottom) {
        return control(root, label, gravity, bottom, dp(72), 56);
    }

    private TextView control(FrameLayout root, String label, int gravity, int bottom, int width, int height) {
        TextView text = new TextView(this);
        text.setText(label);
        text.setTextColor(Color.WHITE);
        text.setGravity(Gravity.CENTER);
        text.setTextSize(17);
        text.setShadowLayer(5, 0, 1, Color.BLACK);
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(width, dp(height), gravity);
        params.setMargins(dp(12), 0, dp(12), dp(bottom));
        root.addView(text, params);
        return text;
    }

    private int dp(int n) { return MaiChatTheme.dp(this, n); }

    @Override protected void onResume() {
        super.onResume();
        active = true;
        if (preview == null) return;
        if (reviewing && movie) playback.start();
        else startPreview();
    }

    private void cancelGesture() {
        shutter.cancel();
        button.removeCallbacks(hold);
        if (recorder != null) stopRecording(false);
    }

    @Override protected void onPause() {
        active = false;
        if (preview != null) {
            cancelGesture();
            playback.pause();
            releaseCamera();
        }
        super.onPause();
    }

    @Override protected void onDestroy() {
        if (playback != null) playback.stopPlayback();
        // Serialize cleanup after a pending JPEG write, including Back during decode.
        if (photo != null && (!delivered || movie)) images.execute(() -> photo.delete());
        images.shutdown();
        if (video != null && (!delivered || !movie)) video.delete();
        super.onDestroy();
    }

    private void releaseCamera() {
        if (camera != null) { camera.release(); camera = null; }
        saving = false;
    }

    private void resetPreview() {
        playback.stopPlayback();
        still.setImageDrawable(null);
        reviewing = false;
        video.delete();
        photo.delete();
        still.setVisibility(View.GONE);
        playback.setVisibility(View.GONE);
        preview.setVisibility(View.VISIBLE);
        button.setEnabled(true);
        retake.setVisibility(View.GONE);
        accept.setVisibility(View.GONE);
        button.setVisibility(View.VISIBLE);
        button.setScaleX(1); button.setScaleY(1);
        hint.setText(silent ? "轻触拍照，长按录制无声视频" : "轻触拍照，长按录像");
        startPreview();
    }

    private void startPreview() {
        if (!active || reviewing || !button.isEnabled() || camera != null || !preview.isAvailable() || isFinishing()) return;
        try {
            int id = 0;
            Camera.CameraInfo info = new Camera.CameraInfo();
            for (int i = 0; i < Camera.getNumberOfCameras(); i++) {
                Camera.getCameraInfo(i, info);
                if (info.facing == Camera.CameraInfo.CAMERA_FACING_BACK) { id = i; break; }
            }
            Camera.getCameraInfo(id, info);
            camera = Camera.open(id);
            rotation = info.orientation;
            camera.setDisplayOrientation(info.facing == Camera.CameraInfo.CAMERA_FACING_FRONT
                ? (360 - rotation) % 360 : rotation);
            Camera.Parameters params = camera.getParameters();
            params.setRotation(rotation);
            if (params.getSupportedFocusModes().contains(Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE))
                params.setFocusMode(Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE);
            profile = CamcorderProfile.get(id, CamcorderProfile.hasProfile(id, CamcorderProfile.QUALITY_720P)
                ? CamcorderProfile.QUALITY_720P : CamcorderProfile.QUALITY_LOW);
            if (profile != null) {
                for (Camera.Size size : params.getSupportedPreviewSizes()) {
                    if (size.width == profile.videoFrameWidth && size.height == profile.videoFrameHeight)
                        params.setPreviewSize(size.width, size.height);
                }
            }
            camera.setParameters(params);
            Camera.Size size = camera.getParameters().getPreviewSize();
            float aspect = rotation % 180 == 0 ? (float) size.width / size.height : (float) size.height / size.width;
            float scale = aspect * preview.getHeight() / Math.max(1, preview.getWidth());
            preview.setScaleX(Math.min(1, scale));
            preview.setScaleY(Math.min(1, 1 / scale));
            camera.setPreviewTexture(preview.getSurfaceTexture());
            camera.startPreview();
        } catch (IOException | RuntimeException error) {
            releaseCamera();
            toast("无法打开相机，请检查相机是否被占用");
            finish();
        }
    }

    private void takePhoto() {
        if (camera == null || saving || reviewing || recorder != null) return;
        saving = true;
        try {
            camera.takePicture(null, null, (bytes, source) -> {
                if (source != camera || !active || isFinishing()) return;
                releaseCamera();
                button.setEnabled(false);
                images.execute(() -> savePhoto(bytes));
            });
        } catch (RuntimeException error) { retry(); }
    }

    private void record() {
        if (!shutter.beginVideo() || camera == null || saving || reviewing) return;
        if (profile == null) { toast("该相机不支持录像"); return; }
        if (!silent && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, 1);
            return;
        }
        try {
            MediaRecorder capture = new MediaRecorder();
            recorder = capture;
            camera.unlock();
            capture.setCamera(camera);
            if (!silent) capture.setAudioSource(MediaRecorder.AudioSource.CAMCORDER);
            capture.setVideoSource(MediaRecorder.VideoSource.CAMERA);
            capture.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4);
            capture.setVideoSize(profile.videoFrameWidth, profile.videoFrameHeight);
            capture.setVideoFrameRate(profile.videoFrameRate);
            capture.setVideoEncodingBitRate(profile.videoBitRate);
            capture.setVideoEncoder(MediaRecorder.VideoEncoder.H264);
            if (!silent) capture.setAudioEncoder(MediaRecorder.AudioEncoder.AAC);
            capture.setOrientationHint(rotation);
            capture.setOutputFile(video.getAbsolutePath());
            capture.setOnErrorListener((which, what, extra) -> {
                if (recorder == which) { stopRecording(false); toast("录像中断，请重试"); }
            });
            capture.prepare();
            capture.start();
            button.setScaleX(1.2f); button.setScaleY(1.2f);
            hint.setText("正在录像，松开预览");
        } catch (IOException | RuntimeException error) {
            stopRecording(false);
            toast("无法开始录像，请重试");
        }
    }

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        if (code != 1 || hint == null) return;
        silent = results.length == 0 || results[0] != PackageManager.PERMISSION_GRANTED;
        hint.setText(silent ? "麦克风未授权，长按录制无声视频" : "麦克风已启用，请重新长按录像");
    }

    private void stopRecording(boolean keep) {
        MediaRecorder capture = recorder;
        recorder = null;
        try { capture.stop(); }
        catch (RuntimeException error) {
            if (keep) toast("录制时间太短，请重试");
            keep = false;
        } finally {
            capture.release();
            releaseCamera();
        }
        if (keep && video.length() > 0) review(true);
        else resetPreview();
    }

    private void review(boolean isVideo) {
        reviewing = true;
        movie = isVideo;
        preview.setVisibility(View.INVISIBLE);
        button.setVisibility(View.GONE);
        retake.setVisibility(View.VISIBLE);
        accept.setVisibility(View.VISIBLE);
        hint.setText("");
        if (movie) {
            playback.setVisibility(View.VISIBLE);
            playback.setOnErrorListener((player, what, extra) -> { retry(); return true; });
            playback.setOnPreparedListener(player -> { player.setLooping(true); playback.start(); });
            playback.setVideoPath(video.getAbsolutePath());
        } else {
            still.setVisibility(View.VISIBLE);
        }
    }

    private void savePhoto(byte[] bytes) {
        try {
            try (FileOutputStream output = new FileOutputStream(photo)) { output.write(bytes); }
            // Some cameras rotate the JPEG pixels, others only write orientation.
            // Match the saved file in the preview without recompressing the original.
            ExifInterface exif = new ExifInterface(photo.getPath());
            int orientation = exif.getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL);
            int degrees = orientation == ExifInterface.ORIENTATION_ROTATE_90 ? 90
                : orientation == ExifInterface.ORIENTATION_ROTATE_180 ? 180
                : orientation == ExifInterface.ORIENTATION_ROTATE_270 ? 270 : 0;
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inJustDecodeBounds = true;
            BitmapFactory.decodeByteArray(bytes, 0, bytes.length, options);
            options.inSampleSize = 1;
            while (Math.max(options.outWidth, options.outHeight) / options.inSampleSize > 2048)
                options.inSampleSize *= 2;
            options.inJustDecodeBounds = false;
            Bitmap image = BitmapFactory.decodeByteArray(bytes, 0, bytes.length, options);
            if (image == null) throw new IOException();
            android.graphics.Matrix matrix = new android.graphics.Matrix();
            matrix.setRotate(degrees);
            Bitmap rotated = Bitmap.createBitmap(image, 0, 0, image.getWidth(), image.getHeight(), matrix, true);
            runOnUiThread(() -> {
                if (isDestroyed() || isFinishing()) return;
                still.setImageBitmap(rotated);
                review(false);
            });
        } catch (IOException | RuntimeException error) {
            runOnUiThread(() -> { if (!isDestroyed() && !isFinishing()) retry(); });
        }
    }

    private void retry() {
        releaseCamera();
        toast("无法保存或预览，请重拍");
        resetPreview();
    }

    private void toast(String label) { Toast.makeText(this, label, Toast.LENGTH_SHORT).show(); }

    @Override public void onSurfaceTextureAvailable(SurfaceTexture surface, int w, int h) { startPreview(); }
    @Override public void onSurfaceTextureSizeChanged(SurfaceTexture surface, int w, int h) {}
    @Override public void onSurfaceTextureUpdated(SurfaceTexture surface) {}
    @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture surface) {
        cancelGesture();
        releaseCamera();
        return true;
    }
}
