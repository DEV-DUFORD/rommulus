package com.romm.androidtv.romm

import okhttp3.OkHttpClient
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.AfterEach
import org.junit.jupiter.api.BeforeEach
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test

@DisplayName("RommStreamingApi — RomM 5.1+/5.4+ remote container streaming client")
class RommStreamingApiTest {

    private lateinit var server: MockWebServer
    private lateinit var client: OkHttpClient

    @BeforeEach
    fun setUp() {
        server = MockWebServer()
        server.start(0)
        client = OkHttpClient.Builder().build()
    }

    @AfterEach
    fun tearDown() {
        server.shutdown()
    }

    private fun baseUrl(): String = server.url("/").toString().removeSuffix("/")

    @Test
    fun `fetchConfig parses containers and capabilities from RomM 5_4_1 response`() {
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """
                {
                  "enabled": true,
                  "containers": [
                    {
                      "platform": "ps2",
                      "host": "/streaming-1",
                      "label": "PCSX2",
                      "emulator": "pcsx2",
                      "capabilities": {
                        "max_slots": 9,
                        "has_autosave": true,
                        "autosave_slot": 10,
                        "has_memory_card": true,
                        "supports_disc_swap": false,
                        "has_manual_disc_swap": true
                      },
                      "supports_memory_cards": false,
                      "supports_save_picker": false,
                      "supports_live_states": true,
                      "import_kinds": ["save"]
                    }
                  ],
                  "emulator_labels": {"pcsx2": "PCSX2"}
                }
                """.trimIndent(),
            ),
        )

        val result = RommStreamingApi.fetchConfig(client, baseUrl()) as StreamingConfigResult.Success
        assertThat(result.config.enabled).isTrue()
        val ps2 = result.config.containerForPlatform("ps2")
        assertThat(ps2).isNotNull()
        assertThat(ps2!!.label).isEqualTo("PCSX2")
        assertThat(ps2.capabilities.maxSlots).isEqualTo(9)
        assertThat(ps2.supportsLiveStates).isTrue()
        assertThat(result.config.containerForPlatform("gba")).isNull()
    }

    @Test
    fun `fetchConfig treats 404 on older RomM backends as disabled`() {
        server.enqueue(MockResponse().setResponseCode(404).setBody("""{"detail":"Not Found"}"""))

        val result = RommStreamingApi.fetchConfig(client, baseUrl()) as StreamingConfigResult.Success
        assertThat(result.config.enabled).isFalse()
        assertThat(result.config.containers).isEmpty()
    }

    @Test
    fun `resolveRoomUrl resolves relative reverse-proxy paths and rejects unsafe schemes`() {
        assertThat(RommStreamingApi.resolveRoomUrl("https://romm.dufserver.net", "/streaming-1/?token=abc"))
            .isEqualTo("https://romm.dufserver.net/streaming-1/?token=abc")
        assertThat(RommStreamingApi.resolveRoomUrl("https://romm.dufserver.net", "https://stream.example.com/?token=xyz"))
            .isEqualTo("https://stream.example.com/?token=xyz")
        assertThat(RommStreamingApi.resolveRoomUrl("https://romm.dufserver.net", "javascript:alert(1)")).isNull()
        assertThat(RommStreamingApi.resolveRoomUrl("https://romm.dufserver.net", "file:///etc/passwd")).isNull()
    }

    @Test
    fun `claimSession handles 202 claimed, 409 busy, 428 memory card import, and 403 forbidden`() {
        server.enqueue(
            MockResponse().setResponseCode(202).setBody(
                """{"platform":"ps2","container":"pcsx2-1","label":"PCSX2","rom_name":"Shadow","claimed_at":"2026-12-03T19:00:00Z"}""",
            ),
        )
        val claimed = RommStreamingApi.claimSession(client, baseUrl(), romId = 42L, multiplayer = true)
        assertThat(claimed).isInstanceOf(StreamingClaimResult.Claimed::class.java)
        assertThat((claimed as StreamingClaimResult.Claimed).claim.container).isEqualTo("pcsx2-1")
        val recordedClaim = server.takeRequest()
        assertThat(recordedClaim.body.readUtf8()).contains("\"multiplayer\":true")

        server.enqueue(
            MockResponse().setResponseCode(409).setBody(
                """{"detail":{"message":"All containers busy","rom_name":"God of War"}}""",
            ),
        )
        val busy = RommStreamingApi.claimSession(client, baseUrl(), romId = 42L)
        assertThat(busy).isInstanceOf(StreamingClaimResult.ContainerBusy::class.java)
        assertThat((busy as StreamingClaimResult.ContainerBusy).romName).isEqualTo("God of War")

        server.enqueue(
            MockResponse().setResponseCode(428).setBody(
                """{"detail":{"code":"memory_card_import_required","outcome":"found","summary":"Existing PS2 memory card"}}""",
            ),
        )
        val importReq = RommStreamingApi.claimSession(client, baseUrl(), romId = 42L)
        assertThat(importReq).isInstanceOf(StreamingClaimResult.MemoryCardImportRequired::class.java)

        server.enqueue(MockResponse().setResponseCode(403).setBody("""{"detail":"Insufficient permissions"}"""))
        val forbidden = RommStreamingApi.claimSession(client, baseUrl(), romId = 42L)
        assertThat(forbidden).isInstanceOf(StreamingClaimResult.Forbidden::class.java)
    }

    @Test
    fun `heartbeat and saveAndExit parse active, terminated, and released responses`() {
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """{"status":"ended","platform":"ps2","termination":{"ended_by":"admin","reason":"Maintenance"}}""",
            ),
        )
        val hb = RommStreamingApi.heartbeat(client, baseUrl(), "ps2", "pcsx2-1", "t1") as StreamingStatusResult.Success
        assertThat(hb.status.status).isEqualTo("ended")
        assertThat(hb.status.terminationReason).isEqualTo("Maintenance")

        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """{"status":"ok","saved":true,"platform":"ps2","released":true}""",
            ),
        )
        val exit = RommStreamingApi.saveAndExit(client, baseUrl(), "ps2") as StreamingSaveAndExitResult.Success
        assertThat(exit.info.saved).isTrue()
        assertThat(exit.info.released).isTrue()
    }

    @Test
    fun `resolveClaimTargets skips incompatible zip saves from other emulators for RetroArch`() {
        val container = StreamingContainerConfig(
            platform = "n64",
            host = "/streaming-1",
            label = "RA Mupen64Plus-Next",
            emulator = "retroarch",
            supportsSavePicker = true,
            supportsLiveStates = true,
            importKinds = listOf("save"),
        )
        // 1. Only an incompatible mupen64plus_next .zip save exists -> must NOT auto-select it.
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"native":[],"pickable":[]}"""))
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """[{"id":77,"file_name":"Super Mario 64 (USA).zip","emulator":"mupen64plus_next","updated_at":"2026-09-15T19:02:36Z"}]""",
            ),
        )
        val incompatibleResult = RommStreamingApi.resolveClaimTargets(
            client = client,
            origin = baseUrl(),
            romId = 155L,
            container = container,
            choice = StreamResumeChoice.Latest,
        )
        assertThat(incompatibleResult).isEqualTo(null to null)

        // 2. When a compatible .srm save exists alongside the .zip -> selects the .srm save.
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"native":[],"pickable":[]}"""))
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """[
                    {"id":77,"file_name":"Super Mario 64 (USA).zip","emulator":"mupen64plus_next","updated_at":"2026-09-15T19:02:36Z"},
                    {"id":88,"file_name":"Super Mario 64 (USA).srm","emulator":"mupen64plus_next","updated_at":"2026-09-14T19:02:36Z"}
                ]""",
            ),
        )
        val compatibleResult = RommStreamingApi.resolveClaimTargets(
            client = client,
            origin = baseUrl(),
            romId = 155L,
            container = container,
            choice = StreamResumeChoice.Latest,
        )
        assertThat(compatibleResult).isEqualTo(null to 88L)
    }

    @Test
    fun `fetchJoinableSessions parses live multiplayer sessions and resolves cover URLs`() {
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """{
                    "sessions": [{
                        "container": "dolphin-1",
                        "label": "Dolphin",
                        "platform": "wii",
                        "rom_id": 202,
                        "rom_name": "Mario Kart Wii",
                        "host_username": "alice",
                        "claimed_at": "2026-12-04T20:00:00Z",
                        "platform_display_name": "Wii",
                        "path_cover_large": "/assets/romm/resources/roms/202/cover/big.png"
                    }]
                }""",
            ),
        )
        val res = RommStreamingApi.fetchJoinableSessions(client, baseUrl()) as JoinableSessionsResult.Success
        assertThat(res.sessions).hasSize(1)
        val s = res.sessions.single()
        assertThat(s.container).isEqualTo("dolphin-1")
        assertThat(s.platform).isEqualTo("wii")
        assertThat(s.romName).isEqualTo("Mario Kart Wii")
        assertThat(s.hostUsername).isEqualTo("alice")
        assertThat(s.coverUrl).isEqualTo("${baseUrl()}/assets/romm/resources/roms/202/cover/big.png")

        // Older servers returning 404 degrade cleanly to empty list.
        server.enqueue(MockResponse().setResponseCode(404))
        val empty = RommStreamingApi.fetchJoinableSessions(client, baseUrl()) as JoinableSessionsResult.Success
        assertThat(empty.sessions).isEmpty()
    }

    @Test
    fun `joinSession posts to platform join endpoint with container query and parses room URL`() {
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """{"platform":"wii","host":"/streaming-1/?join=abc","label":"Dolphin","rom_id":202,"rom_name":"Mario Kart Wii"}""",
            ),
        )
        val joined = RommStreamingApi.joinSession(client, baseUrl(), "wii", "dolphin-1") as JoinStreamResult.Success
        val req = server.takeRequest()
        assertThat(req.method).isEqualTo("POST")
        assertThat(req.path).isEqualTo("/api/streaming/sessions/wii/join?container=dolphin-1")
        assertThat(joined.session.host).isEqualTo("/streaming-1/?join=abc")
        assertThat(joined.session.romName).isEqualTo("Mario Kart Wii")
    }
}
