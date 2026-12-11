package com.romm.desktop.streaming

import com.romm.androidtv.romm.RommStreamingApi
import com.romm.androidtv.romm.StreamResumeChoice
import com.romm.androidtv.romm.StreamStateListResult
import com.romm.androidtv.romm.StreamingContainerConfig
import com.sun.net.httpserver.HttpServer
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
    fun `resolveClaimTargets handles Latest Fresh State and Save choices`() {
        val server = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0)
        server.createContext("/api/streaming/states/277") { ex ->
            val body = """{"native":[44,43,28],"pickable":[44,43,28]}""".toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "application/json")
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.createContext("/api/states") { ex ->
            val body = """[
                {"id":28,"file_name":"older.state","emulator":"mupen64plus_next","file_size_bytes":1024,"updated_at":"2026-12-03T10:00:00Z"},
                {"id":44,"file_name":"newest.state","emulator":"mupen64plus_next","file_size_bytes":2048,"updated_at":"2026-12-04T10:00:00Z","is_favorite":true,"labels":["boss"]},
                {"id":99,"file_name":"unpickable.state","emulator":"other","file_size_bytes":512,"updated_at":"2026-12-04T11:00:00Z"}
            ]""".toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "application/json")
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.start()
        val client = OkHttpClient()
        val origin = "http://127.0.0.1:${server.address.port}"
        try {
            // Latest defaults to booting fresh with latest save file (never auto-loading a save state)
            assertThat(RommStreamingApi.resolveClaimTargets(client, origin, 277L, wiiContainer, StreamResumeChoice.Latest))
                .isEqualTo(null to null)
            assertThat(RommStreamingApi.resolveClaimTargets(client, origin, 277L, wiiContainer, StreamResumeChoice.Fresh))
                .isEqualTo(null to null)
            assertThat(RommStreamingApi.resolveClaimTargets(client, origin, 277L, wiiContainer, StreamResumeChoice.State(28L, "older.state")))
                .isEqualTo(28L to null)
            assertThat(RommStreamingApi.resolveClaimTargets(client, origin, 277L, n64Container, StreamResumeChoice.Save(705L, "save.srm")))
                .isEqualTo(null to 705L)

            val listed = RommStreamingApi.listPickableStates(client, origin, 277L) as StreamStateListResult.Success
            assertThat(listed.states.map { it.stateId }).containsExactly(44L, 28L)
            assertThat(listed.states.first().isFavorite).isTrue()
            assertThat(listed.states.first().labels).containsExactly("boss")
        } finally {
            server.stop(0)
        }
    }

    @Test
    fun `resolveClaimTargets Latest boots with newest matching server save and never auto-loads a save state`() {
        val server = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0)
        server.createContext("/api/streaming/states/277") { ex ->
            val body = """{"native":[44],"pickable":[44]}""".toByteArray(Charsets.UTF_8)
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
        val client = OkHttpClient()
        val origin = "http://127.0.0.1:${server.address.port}"
        try {
            assertThat(RommStreamingApi.resolveClaimTargets(client, origin, 277L, n64Container, StreamResumeChoice.Latest))
                .isEqualTo(null to 705L)
            assertThat(RommStreamingApi.resolveClaimTargets(client, origin, 277L, wiiContainer, StreamResumeChoice.Latest))
                .isEqualTo(null to null)
        } finally {
            server.stop(0)
        }
    }

    @Test
    fun `overlay script marks joiner config and renders Leave Stream`() {
        val script = DesktopStreamOverlayScript.render(
            DesktopStreamOverlayScript.Config(
                controlToken = "tok",
                romTitle = "Mario Kart 64",
                containerLabel = "N64",
                multiplayer = true,
                isJoiner = true,
                hostUsername = "alice",
                supportsLiveStates = false,
                maxSlots = 0,
                initialBitrateKbps = 8000,
            ),
        )

        assertThat(script).contains("isJoiner: true")
        assertThat(script).contains("hostUsername: \"alice\"")
        assertThat(script).contains("Leave Stream")
        assertThat(script).contains("Joined ' + CFG.hostUsername")
    }

    @Test
    fun `overlay script includes multiplayer room socket hook and Controller Ports menu`() {
        val script = DesktopStreamOverlayScript.render(
            DesktopStreamOverlayScript.Config(
                controlToken = "tok",
                romTitle = "Mario Kart Wii",
                containerLabel = "Dolphin",
                multiplayer = true,
                isJoiner = false,
                supportsLiveStates = true,
                maxSlots = 7,
                initialBitrateKbps = null,
            ),
        )

        assertThat(script).contains("Controller Ports")
        assertThat(script).contains("assign_slot")
        assertThat(script).contains("release_slot")
        assertThat(script).contains("parseSlots")
        assertThat(script).contains("unassignRoomPort")
        assertThat(script).contains("Assign Ports 1–")
        assertThat(script).contains("/ws/room")
        assertThat(script).contains("Unassign Port ")
    }
}
