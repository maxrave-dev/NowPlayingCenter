package org.simpmusic.nowplayingcenter.data

import com.sun.net.httpserver.HttpServer
import io.github.selemba1000.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import org.junit.jupiter.api.Assertions.assertArrayEquals
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertFalse
import org.junit.jupiter.api.Assertions.assertNull
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test
import java.io.File
import java.net.InetSocketAddress

class ArtworkTempFileTest {
    private class FakeJmtc : JMTC() {
        var music: JMTCMusicProperties? = null
        override fun getPlayingState(): JMTCPlayingState = JMTCPlayingState.STOPPED
        override fun setPlayingState(state: JMTCPlayingState?) = Unit
        override fun getEnabled(): Boolean = true
        override fun setEnabled(enabled: Boolean) = Unit
        override fun getEnabledButtons(): JMTCEnabledButtons = JMTCEnabledButtons(true, true, true, true, true)
        override fun setEnabledButtons(enabledButtons: JMTCEnabledButtons?) = Unit
        override fun setCallbacks(callbacks: JMTCCallbacks?) = Unit
        override fun getParameters(): JMTCParameters = JMTCParameters(JMTCParameters.LoopStatus.None, 1.0, 1.0, false)
        override fun setParameters(parameters: JMTCParameters?) = Unit
        override fun setTimelineProperties(timelineProperties: JMTCTimelineProperties?) = Unit
        override fun setPosition(position: Long?) = Unit
        override fun updateDisplay() = Unit
        override fun resetDisplay() = Unit
        override fun getMediaType(): JMTCMediaType = JMTCMediaType.Music
        override fun setMediaType(mediaType: JMTCMediaType?) = Unit
        override fun getMediaProperties(): JMTCMediaProperties? = music
        override fun setMediaProperties(mediaProperties: JMTCMediaProperties?) {
            music = mediaProperties as? JMTCMusicProperties
        }
    }

    @Test
    fun artworkTempFilesAreReusedAndDeleted() = runBlocking {
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/a.jpg") { exchange ->
            val bytes = "cover-a".toByteArray()
            exchange.sendResponseHeaders(200, bytes.size.toLong())
            exchange.responseBody.use { it.write(bytes) }
        }
        server.createContext("/b.jpg") { exchange ->
            val bytes = "cover-b".toByteArray()
            exchange.sendResponseHeaders(200, bytes.size.toLong())
            exchange.responseBody.use { it.write(bytes) }
        }
        server.start()
        val temp = File(System.getProperty("java.io.tmpdir"))
        fun artworkFiles() = temp.listFiles { f -> f.name.startsWith("nowplaying_artwork_") }.orEmpty().toSet()
        val before = artworkFiles()
        val jmtc = FakeJmtc()
        val center = NowPlayingCenterJmtcImpl(jmtc, Dispatchers.Unconfined)
        try {
            val base = "http://127.0.0.1:${server.address.port}"
            center.setNowPlaying("A", "Artist", "Album", "$base/a.jpg")
            val first = jmtc.music?.art!!
            assertTrue(first.isFile)
            assertArrayEquals("cover-a".toByteArray(), first.readBytes())
            assertEquals(before + first, artworkFiles())

            center.setNowPlaying("A", "Artist", "Album", "$base/a.jpg")
            assertEquals(first, jmtc.music?.art)
            assertEquals(before + first, artworkFiles())

            center.setNowPlaying("B", "Artist", "Album", "$base/b.jpg")
            val second = jmtc.music?.art!!
            assertFalse(first.exists())
            assertTrue(second.exists())
            assertArrayEquals("cover-b".toByteArray(), second.readBytes())
            assertEquals(before + second, artworkFiles())

            center.setNowPlaying("No art", "Artist", "Album", null)
            assertNull(jmtc.music?.art)
            assertFalse(second.exists())
            assertEquals(before, artworkFiles())
        } finally {
            (artworkFiles() - before).forEach { it.delete() }
            server.stop(0)
        }
    }
}
