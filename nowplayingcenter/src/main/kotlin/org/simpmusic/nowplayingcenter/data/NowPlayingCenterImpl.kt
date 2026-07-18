package org.simpmusic.nowplayingcenter.data

import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.withContext
import org.simpmusic.nowplayingcenter.domain.NowPlayingCenter
import io.github.selemba1000.JMTC
import io.github.selemba1000.JMTCEnabledButtons
import io.github.selemba1000.JMTCMediaType
import io.github.selemba1000.JMTCMusicProperties
import io.github.selemba1000.JMTCPlayingState
import io.github.selemba1000.JMTCTimelineProperties
import org.simpmusic.nowplayingcenter.domain.ImageLoader

internal class NowPlayingCenterJmtcImpl(
    private val control: JMTC,
    // Single-thread dispatcher backing the "JMTC" thread created in NPYC —
    // every native call must go through it (COM thread confinement).
    private val jmtcDispatcher: CoroutineDispatcher,
): NowPlayingCenter {
    private val imageLoader = ImageLoader()

    override suspend fun setNowPlaying(
        title: String,
        artist: String,
        album: String,
        artworkUrl: String?
    ) {
        // Artwork download stays on the caller's context; only native JMTC
        // calls hop onto the confined thread.
        val artworkFile = artworkUrl?.let { url ->
            runCatching {
                imageLoader.loadImage(url)
            }.getOrNull()
        }
        withContext(jmtcDispatcher) {
            // Windows SMTC requires the media Type to be set BEFORE MusicProperties;
            // otherwise the title/artist are dropped and only the app name shows.
            // (Microsoft: "set the type of media... Then populate MusicProperties".)
            control.mediaType = JMTCMediaType.Music
            control.mediaProperties = JMTCMusicProperties(
                title,
                artist,
                album,
                artist,
                arrayOf<String>(),
                0,
                0,
                artworkFile
            )
            control.updateDisplay()
        }
    }

    override suspend fun setDuration(durationMs: Long) {
        withContext(jmtcDispatcher) {
            control.setTimelineProperties(
                JMTCTimelineProperties(
                    0L,
                    durationMs,
                    0L,
                    durationMs
                )
            )
            control.updateDisplay()
        }
    }

    override suspend fun setCurrentPosition(currentMs: Long) {
        withContext(jmtcDispatcher) {
            control.setPosition(currentMs)
            control.updateDisplay()
        }
    }

    override suspend fun setButtonEnabled(
        isPlaying: Boolean,
        canGoNext: Boolean,
        canGoPrevious: Boolean,
    ) {
        withContext(jmtcDispatcher) {
            control.enabledButtons = JMTCEnabledButtons(
                true,
                isPlaying,
                true,
                canGoNext,
                canGoPrevious,
            )
            control.playingState = if(isPlaying) JMTCPlayingState.PLAYING else JMTCPlayingState.PAUSED
            control.updateDisplay()
        }
    }
}
