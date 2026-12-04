package com.romm.desktop.streaming

import com.romm.androidtv.romm.StreamingContainerConfig
import com.sun.net.httpserver.HttpServer
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import okhttp3.OkHttpClient
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test
import java.net.InetAddress
import java.net.InetSocketAddress

class DesktopStreamSessionManagerTest {

    private val n64Container = StreamingContainerConfig(
        platform = "n64",
        host = "/streaming-1",
        label = "RA Mupen64Plus-Next",
        emulator = "retroarch",
        supportsSavePicker = true,
        supportsLiveStates = true,
        importKinds = listOf("save"),
    )

    private val wiiContainer = StreamingContainerConfig(
        platform = "wii",
        host = "/streaming-1",
        label = "Dolphin",
        emulator = "dolphin",
        supportsSavePicker = false,
        supportsLiveStates = true,
        importKinds = listOf("save", "state"),
    )

    @Test
    fun `resolveResumeTargets picks newest native state from streaming states endpoint`() {
        val server = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0)
        server.createContext("/api/streaming/states/277") { ex ->
            val body = """{"native":[44,43,28],"pickable":[44,43,28]}""".toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "application/json")
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.start()
        val origin = "http://127.0.0.1:${server.address.port}"
        val manager = DesktopStreamSessionManager(
            scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined),
            client = OkHttpClient(),
            originProvider = { origin },
        )
        try {
            assertThat(manager.resolveResumeTargets(origin, 277L, wiiContainer)).isEqualTo(44L to null)
            // Explicit save pick wins over auto-state when container supports save picker.
            assertThat(manager.resolveResumeTargets(origin, 277L, n64Container, explicitSaveId = 705L))
                .isEqualTo(null to 705L)
        } finally {
            server.stop(0)
        }
    }

    @Test
    fun `resolveResumeTargets falls back to newest matching server save when no native state exists`() {
        val server = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0)
        server.createContext("/api/streaming/states/277") { ex ->
            val body = """{"native":[],"pickable":[]}""".toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "application/json")
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.createContext("/api/saves") { ex ->
            val body = """[
                {"id":701,"rom_id":277,"file_name":"old.srm","emulator":"mupen64plus_next","updated_at":"2026-12-01T10:00:00Z"},
                {"id":705,"rom_id":277,"file_name":"newest.srm","emulator":"mupen64plus_next","updated_at":"2026-12-04T10:00:00Z"}
            ]""".toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "application/json")
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.start()
        val origin = "http://127.0.0.1:${server.address.port}"
        val manager = DesktopStreamSessionManager(
            scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined),
            client = OkHttpClient(),
            originProvider = { origin },
        )
        try {
            assertThat(manager.resolveResumeTargets(origin, 277L, n64Container)).isEqualTo(null to 705L)
            // Non-save-picker container lets RomM auto-restore container saves without save_id.
            assertThat(manager.resolveResumeTargets(origin, 277L, wiiContainer)).isEqualTo(null to null)
        } finally {
            server.stop(0)
        }
    }
}
