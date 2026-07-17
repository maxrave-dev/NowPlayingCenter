package org.simpmusic.nowplayingcenter

import io.github.selemba1000.JMTC
import io.github.selemba1000.JMTCButtonCallback
import io.github.selemba1000.JMTCCallbacks
import io.github.selemba1000.JMTCSettings
import kotlinx.coroutines.asCoroutineDispatcher
import org.simpmusic.nowplayingcenter.data.NowPlayingCenterJmtcImpl
import org.simpmusic.nowplayingcenter.data.NowPlayingCenterMPImpl
import org.simpmusic.nowplayingcenter.domain.NowPlayingCenter
import org.simpmusic.nowplayingcenter.domain.NowPlayingListener
import org.simpmusic.nowplayingcenter.domain.Platform
import java.util.concurrent.Executors

class NPYC(
    platform: Platform,
) {
    private var listener: NowPlayingListener? = null
    private var nowPlayingCenter: NowPlayingCenter
    init {
        if (platform is Platform.MacOs) {
            nowPlayingCenter = NowPlayingCenterMPImpl()
        } else {
            // All JMTC access is confined to one dedicated daemon thread. On
            // Windows the native adapter initializes COM/WinRT, and doing that on
            // AWT's EventQueue thread (an STA apartment) is what broke every
            // 1.0.x Windows build: init failed and each later native call died
            // with "Invalid memory access" (Sentry SIMPMUSIC-DESKTOP-7).
            val executor = Executors.newSingleThreadExecutor { runnable ->
                Thread(runnable, "JMTC").apply { isDaemon = true }
            }
            val control = executor.submit<JMTC> {
                val jmtc = JMTC.getInstance(JMTCSettings(
                    when (platform) {
                        is Platform.Windows -> "SimpMusic"
                        is Platform.Linux -> platform.playerName
                        else -> "SimpMusic"
                    },
                    when (platform) {
                        is Platform.Linux -> platform.desktopEntryFile
                        else -> ""
                    }
                ))
                val callback = JMTCCallbacks()
                callback.onPlay = JMTCButtonCallback { listener?.onPlayPause() }
                callback.onPause = JMTCButtonCallback { listener?.onPlayPause() }
                callback.onNext = JMTCButtonCallback { listener?.onNext() }
                callback.onPrevious = JMTCButtonCallback { listener?.onPrevious() }
                callback.onStop = JMTCButtonCallback { listener?.onStop() }
                jmtc.setCallbacks(callback)
                jmtc.enabled = true
                jmtc
            }.get()
            nowPlayingCenter = NowPlayingCenterJmtcImpl(control, executor.asCoroutineDispatcher())
        }
    }

    fun setListener(listener: NowPlayingListener) {
        this.listener = listener
    }

    fun removeListener() {
        this.listener = null
    }

    suspend fun setNowPlaying(title: String, artist: String, album: String, artworkUrl: String?) {
        nowPlayingCenter.setNowPlaying(
            title,
            artist,
            album,
            artworkUrl
        )
    }
    suspend fun setDuration(durationMs: Long) {
        nowPlayingCenter.setDuration(durationMs)
    }
    suspend fun setCurrentPosition(currentMs: Long) {
        nowPlayingCenter.setCurrentPosition(currentMs)
    }
    suspend fun setButtonEnabled(
        isPlaying: Boolean,
        canGoNext: Boolean,
        canGoPrevious: Boolean,
    ) {
        nowPlayingCenter.setButtonEnabled(
            isPlaying,
            canGoNext,
            canGoPrevious
        )
    }
}
