package org.fimbrostilk.musicplayerqt;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.AudioManager;
import android.media.MediaMetadata;
import android.media.audiofx.Visualizer;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

import java.io.File;

public class PlaybackService extends Service {
    public static final String ACTION_UPDATE = "org.fimbrostilk.musicplayerqt.UPDATE";
    public static final String ACTION_PLAY_PAUSE = "org.fimbrostilk.musicplayerqt.PLAY_PAUSE";
    public static final String ACTION_NEXT = "org.fimbrostilk.musicplayerqt.NEXT";
    public static final String ACTION_PREV = "org.fimbrostilk.musicplayerqt.PREV";
    public static final String ACTION_STOP = "org.fimbrostilk.musicplayerqt.STOP";

    private static final String CHANNEL_ID = "music_playback_channel";
    private static final int NOTIFICATION_ID = 1001;

    // Action codes sent to C++ via JNI
    public static final int NATIVE_ACTION_PLAY = 1;
    public static final int NATIVE_ACTION_PAUSE = 2;
    public static final int NATIVE_ACTION_TOGGLE = 3;
    public static final int NATIVE_ACTION_NEXT = 4;
    public static final int NATIVE_ACTION_PREV = 5;
    public static final int NATIVE_ACTION_SEEK = 6;
    public static final int NATIVE_ACTION_STOP = 7;

    private MediaSession mSession;
    private PowerManager.WakeLock mWakeLock;
    private boolean mNoisyRegistered = false;
    private String mCachedCoverPath = "";
    private Bitmap mCachedCoverBitmap = null;

    private static Visualizer sVisualizer = null;

    public static native void nativeOnMediaAction(int action, long positionMs);
    public static native void nativeOnWaveformData(byte[] waveform, int sampleRate);

    private final BroadcastReceiver mNoisyReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                try {
                    nativeOnMediaAction(NATIVE_ACTION_PAUSE, 0);
                } catch (UnsatisfiedLinkError ignored) {
                }
            }
        }
    };

    @Override
    public void onCreate() {
        super.onCreate();
        createNotificationChannel();

        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (pm != null) {
            mWakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MusicPlayerQt::PlaybackWakeLock");
            mWakeLock.setReferenceCounted(false);
        }

        mSession = new MediaSession(this, "MusicPlayerQtSession");
        mSession.setFlags(MediaSession.FLAG_HANDLES_MEDIA_BUTTONS | MediaSession.FLAG_HANDLES_TRANSPORT_CONTROLS);
        mSession.setCallback(new MediaSession.Callback() {
            @Override
            public void onPlay() {
                sendNativeAction(NATIVE_ACTION_PLAY, 0);
            }

            @Override
            public void onPause() {
                sendNativeAction(NATIVE_ACTION_PAUSE, 0);
            }

            @Override
            public void onSkipToNext() {
                sendNativeAction(NATIVE_ACTION_NEXT, 0);
            }

            @Override
            public void onSkipToPrevious() {
                sendNativeAction(NATIVE_ACTION_PREV, 0);
            }

            @Override
            public void onSeekTo(long pos) {
                sendNativeAction(NATIVE_ACTION_SEEK, pos);
            }

            @Override
            public void onStop() {
                sendNativeAction(NATIVE_ACTION_STOP, 0);
            }
        });
        mSession.setActive(true);
    }

    private void sendNativeAction(int action, long posMs) {
        try {
            nativeOnMediaAction(action, posMs);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) {
            return START_NOT_STICKY;
        }

        String action = intent.getAction();
        if (ACTION_PLAY_PAUSE.equals(action)) {
            sendNativeAction(NATIVE_ACTION_TOGGLE, 0);
            return START_STICKY;
        } else if (ACTION_NEXT.equals(action)) {
            sendNativeAction(NATIVE_ACTION_NEXT, 0);
            return START_STICKY;
        } else if (ACTION_PREV.equals(action)) {
            sendNativeAction(NATIVE_ACTION_PREV, 0);
            return START_STICKY;
        } else if (ACTION_STOP.equals(action)) {
            sendNativeAction(NATIVE_ACTION_PAUSE, 0);
            stopForeground(true);
            stopSelf();
            return START_NOT_STICKY;
        }

        if (ACTION_UPDATE.equals(action)) {
            String title = intent.getStringExtra("title");
            String artist = intent.getStringExtra("artist");
            String album = intent.getStringExtra("album");
            String coverPath = intent.getStringExtra("coverPath");
            boolean playing = intent.getBooleanExtra("playing", false);
            long durationMs = intent.getLongExtra("durationMs", 0L);
            long positionMs = intent.getLongExtra("positionMs", 0L);

            updateSessionAndNotification(title, artist, album, coverPath, playing, durationMs, positionMs);
        }

        return START_STICKY;
    }

    private void updateSessionAndNotification(String title, String artist, String album,
                                              String coverPath, boolean playing,
                                              long durationMs, long positionMs) {
        if (title == null || title.isEmpty()) {
            title = "Music Player Qt";
        }
        if (artist == null) artist = "";
        if (album == null) album = "";
        if (coverPath == null) coverPath = "";

        if (playing) {
            if (mWakeLock != null && !mWakeLock.isHeld()) {
                mWakeLock.acquire();
            }
            if (!mNoisyRegistered) {
                registerReceiver(mNoisyReceiver, new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY));
                mNoisyRegistered = true;
            }
        } else {
            if (mWakeLock != null && mWakeLock.isHeld()) {
                mWakeLock.release();
            }
            if (mNoisyRegistered) {
                try {
                    unregisterReceiver(mNoisyReceiver);
                } catch (IllegalArgumentException ignored) {
                }
                mNoisyRegistered = false;
            }
        }

        if (!coverPath.equals(mCachedCoverPath)) {
            mCachedCoverPath = coverPath;
            mCachedCoverBitmap = null;
            if (!coverPath.isEmpty()) {
                File f = new File(coverPath);
                if (f.exists()) {
                    mCachedCoverBitmap = BitmapFactory.decodeFile(coverPath);
                }
            }
        }

        MediaMetadata.Builder metaBuilder = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE, title)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, artist)
                .putString(MediaMetadata.METADATA_KEY_ALBUM, album)
                .putLong(MediaMetadata.METADATA_KEY_DURATION, durationMs);
        if (mCachedCoverBitmap != null) {
            metaBuilder.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, mCachedCoverBitmap);
        }
        mSession.setMetadata(metaBuilder.build());

        long actions = PlaybackState.ACTION_PLAY
                | PlaybackState.ACTION_PAUSE
                | PlaybackState.ACTION_PLAY_PAUSE
                | PlaybackState.ACTION_SKIP_TO_NEXT
                | PlaybackState.ACTION_SKIP_TO_PREVIOUS
                | PlaybackState.ACTION_SEEK_TO
                | PlaybackState.ACTION_STOP;

        int stateCode = playing ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED;
        PlaybackState state = new PlaybackState.Builder()
                .setActions(actions)
                .setState(stateCode, positionMs, playing ? 1.0f : 0.0f)
                .build();
        mSession.setPlaybackState(state);

        Notification notification = buildNotification(title, artist, album, playing);
        if (playing) {
            startForeground(NOTIFICATION_ID, notification);
        } else {
            startForeground(NOTIFICATION_ID, notification);
            stopForeground(false);
        }
    }

    private Notification buildNotification(String title, String artist, String album, boolean playing) {
        Intent openIntent = getPackageManager().getLaunchIntentForPackage(getPackageName());
        int piFlags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 23) {
            piFlags |= PendingIntent.FLAG_IMMUTABLE;
        }
        PendingIntent contentPi = PendingIntent.getActivity(this, 0, openIntent != null ? openIntent : new Intent(), piFlags);

        PendingIntent prevPi = serviceActionPi(ACTION_PREV, 1, piFlags);
        PendingIntent playPausePi = serviceActionPi(ACTION_PLAY_PAUSE, 2, piFlags);
        PendingIntent nextPi = serviceActionPi(ACTION_NEXT, 3, piFlags);

        Notification.Builder builder;
        if (Build.VERSION.SDK_INT >= 26) {
            builder = new Notification.Builder(this, CHANNEL_ID);
        } else {
            builder = new Notification.Builder(this);
            builder.setPriority(Notification.PRIORITY_LOW);
        }

        builder.setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle(title)
                .setContentText(artist)
                .setSubText(album)
                .setContentIntent(contentPi)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setOngoing(playing)
                .setShowWhen(false);

        if (mCachedCoverBitmap != null) {
            builder.setLargeIcon(mCachedCoverBitmap);
        }

        int playPauseIcon = playing ? android.R.drawable.ic_media_pause : android.R.drawable.ic_media_play;
        String playPauseLabel = playing ? "Pausar" : "Reproducir";

        builder.addAction(new Notification.Action.Builder(android.R.drawable.ic_media_previous, "Anterior", prevPi).build());
        builder.addAction(new Notification.Action.Builder(playPauseIcon, playPauseLabel, playPausePi).build());
        builder.addAction(new Notification.Action.Builder(android.R.drawable.ic_media_next, "Siguiente", nextPi).build());

        Notification.MediaStyle style = new Notification.MediaStyle()
                .setMediaSession(mSession.getSessionToken())
                .setShowActionsInCompactView(0, 1, 2);
        builder.setStyle(style);

        return builder.build();
    }

    private PendingIntent serviceActionPi(String action, int reqCode, int flags) {
        Intent i = new Intent(this, PlaybackService.class);
        i.setAction(action);
        return PendingIntent.getService(this, reqCode, i, flags);
    }

    private void createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
            if (nm != null) {
                NotificationChannel ch = new NotificationChannel(
                        CHANNEL_ID, "Reproducción de música", NotificationManager.IMPORTANCE_LOW);
                ch.setDescription("Controles de reproducción de Music Player Qt");
                nm.createNotificationChannel(ch);
            }
        }
    }

    @Override
    public void onDestroy() {
        stopAudioVisualizer();
        if (mNoisyRegistered) {
            try {
                unregisterReceiver(mNoisyReceiver);
            } catch (IllegalArgumentException ignored) {
            }
            mNoisyRegistered = false;
        }
        if (mWakeLock != null && mWakeLock.isHeld()) {
            mWakeLock.release();
        }
        if (mSession != null) {
            mSession.setActive(false);
            mSession.release();
        }
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    // --- Static helpers invoked from C++ via QJniObject ---

    public static void updateNotification(Context ctx, String title, String artist, String album,
                                          String coverPath, boolean playing, long durationMs, long positionMs) {
        if (ctx == null) return;
        Intent i = new Intent(ctx, PlaybackService.class);
        i.setAction(ACTION_UPDATE);
        i.putExtra("title", title);
        i.putExtra("artist", artist);
        i.putExtra("album", album);
        i.putExtra("coverPath", coverPath);
        i.putExtra("playing", playing);
        i.putExtra("durationMs", durationMs);
        i.putExtra("positionMs", positionMs);
        try {
            if (Build.VERSION.SDK_INT >= 26 && playing) {
                ctx.startForegroundService(i);
            } else {
                ctx.startService(i);
            }
        } catch (Exception ignored) {
        }
    }

    public static boolean hasStoragePermission(Context ctx) {
        if (ctx == null) return false;
        if (Build.VERSION.SDK_INT >= 33) {
            return ctx.checkSelfPermission("android.permission.READ_MEDIA_AUDIO") == PackageManager.PERMISSION_GRANTED;
        }
        return ctx.checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    public static void requestStoragePermission(Activity act) {
        if (act == null) return;
        if (Build.VERSION.SDK_INT >= 33) {
            act.requestPermissions(new String[]{"android.permission.READ_MEDIA_AUDIO"}, 101);
        } else {
            act.requestPermissions(new String[]{
                    Manifest.permission.READ_EXTERNAL_STORAGE,
                    Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, 101);
        }
    }

    public static boolean hasRecordAudioPermission(Context ctx) {
        if (ctx == null) return false;
        return ctx.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    public static void requestRecordAudioPermission(Activity act) {
        if (act == null) return;
        act.requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, 102);
    }

    public static synchronized boolean startAudioVisualizer(Context ctx) {
        if (!hasRecordAudioPermission(ctx)) {
            return false;
        }
        if (sVisualizer != null) {
            try {
                if (!sVisualizer.getEnabled()) {
                    sVisualizer.setEnabled(true);
                }
                return true;
            } catch (Exception e) {
                stopAudioVisualizer();
            }
        }
        try {
            sVisualizer = new Visualizer(0);
            int[] range = Visualizer.getCaptureSizeRange();
            int capSize = Math.min(1024, range[1]);
            sVisualizer.setCaptureSize(capSize);
            int rate = Math.min(Visualizer.getMaxCaptureRate(), 30000); // ~30 Hz
            sVisualizer.setDataCaptureListener(new Visualizer.OnDataCaptureListener() {
                @Override
                public void onWaveFormDataCapture(Visualizer visualizer, byte[] waveform, int samplingRate) {
                    if (waveform != null && waveform.length > 0) {
                        try {
                            nativeOnWaveformData(waveform, samplingRate / 1000);
                        } catch (UnsatisfiedLinkError ignored) {
                        }
                    }
                }

                @Override
                public void onFftDataCapture(Visualizer visualizer, byte[] fft, int samplingRate) {
                }
            }, rate, true, false);
            sVisualizer.setEnabled(true);
            return true;
        } catch (Exception e) {
            stopAudioVisualizer();
            return false;
        }
    }

    public static synchronized void stopAudioVisualizer() {
        if (sVisualizer != null) {
            try {
                sVisualizer.setEnabled(false);
                sVisualizer.release();
            } catch (Exception ignored) {
            }
            sVisualizer = null;
        }
    }
}
