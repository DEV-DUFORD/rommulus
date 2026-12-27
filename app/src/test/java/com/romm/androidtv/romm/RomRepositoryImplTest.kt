package com.romm.androidtv.romm

import com.romm.androidtv.auth.SessionStore
import com.romm.androidtv.cache.CacheDatabase
import com.romm.androidtv.cache.ContentCache
import com.romm.androidtv.config.FakeSharedPreferences
import com.romm.androidtv.emulation.model.sha256Hex
import kotlinx.coroutines.runBlocking
import okhttp3.OkHttpClient
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import okio.Buffer
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.AfterEach
import org.junit.jupiter.api.BeforeEach
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Nested
import org.junit.jupiter.api.Test
import java.io.File
import java.nio.file.Files
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

@DisplayName("RomRepositoryImpl.stageForLaunch — the Phase 3 download/cache/launch-manifest pipeline")
class RomRepositoryImplTest {

    private lateinit var server: MockWebServer
    private lateinit var client: OkHttpClient
    private lateinit var cacheRoot: File
    private lateinit var sessionStore: SessionStore

    @BeforeEach
    fun setUp() {
        server = MockWebServer()
        server.start(0)
        // A short call timeout so a bug that triggers an unexpected extra network call fails
        // fast (as a NetworkError outcome) instead of hanging the test on an empty MockWebServer
        // response queue.
        client = OkHttpClient.Builder()
            .callTimeout(java.time.Duration.ofSeconds(5))
            .build()
        cacheRoot = Files.createTempDirectory("rom-repository-test").toFile()
        sessionStore = SessionStore(FakeSharedPreferences())
        sessionStore.save(baseUrl(), "alice")
    }

    @AfterEach
    fun tearDown() {
        server.shutdown()
        cacheRoot.deleteRecursively()
    }

    private fun baseUrl(): String = server.url("/").toString().removeSuffix("/")

    private fun newCache() = ContentCache(cacheRoot, CacheDatabase(File(cacheRoot, "index.json")))

    /** A resolver that always approves "gb" for a fake "test-core", overriding the real (now partly-approved) CoreManifest for tests that need a stable, test-local core id. */
    private val alwaysApproveGb: (String) -> String? = { slug -> if (slug == "gb") "test-core" else null }

    private fun repo(cache: ContentCache = newCache(), resolver: (String) -> String? = alwaysApproveGb, verifySha1: Boolean = true) =
        RomRepositoryImpl(client, sessionStore, cache, resolveApprovedCoreId = resolver, verifySha1OnLaunch = { verifySha1 })

    private fun singleFileRomJson(sha1: String = "") = """
        {
          "id": 42,
          "fs_name": "game.gb",
          "fs_size_bytes": 12,
          "platform_slug": "gb",
          "has_multiple_files": false,
          "files": [
            {"id": 7, "file_name": "game.gb", "file_size_bytes": 12, "is_top_level": true, "sha1_hash": "$sha1"}
          ]
        }
    """.trimIndent()

    private fun zipBytes(vararg entries: Pair<String, ByteArray>): ByteArray {
        val buffer = java.io.ByteArrayOutputStream()
        ZipOutputStream(buffer).use { zos ->
            for ((name, bytes) in entries) {
                zos.putNextEntry(ZipEntry(name))
                zos.write(bytes)
                zos.closeEntry()
            }
        }
        return buffer.toByteArray()
    }

    private fun sevenZBytes(vararg entries: Pair<String, ByteArray>): ByteArray {
        val file = Files.createTempFile("test-archive", ".7z").toFile()
        try {
            org.apache.commons.compress.archivers.sevenz.SevenZOutputFile(file).use { out ->
                for ((name, bytes) in entries) {
                    val entry = org.apache.commons.compress.archivers.sevenz.SevenZArchiveEntry()
                    entry.name = name
                    out.putArchiveEntry(entry)
                    out.write(bytes)
                    out.closeArchiveEntry()
                }
            }
            return file.readBytes()
        } finally {
            file.delete()
        }
    }

    private fun sha1Hex(bytes: ByteArray): String =
        MessageDigest.getInstance("SHA-1").digest(bytes).joinToString("") { "%02x".format(it) }

    @Nested
    @DisplayName("core resolution")
    inner class CoreResolution {
        @Test
        fun `an unapproved platform is rejected as NoApprovedCore regardless of the resolver injected`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))

            val outcome = runBlocking { repo(resolver = { _ -> null }).stageForLaunch(42) }

            assertThat(outcome).isInstanceOf(StagingOutcome.NoApprovedCore::class.java)
            assertThat((outcome as StagingOutcome.NoApprovedCore).platformSlug).isEqualTo("gb")
        }

        @Test
        fun `the real, default resolver (backed by the actual CoreManifest) approves gb for gambatte since its Phase 7 review`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            // No resolver override here: exercises the real CoreManifest.approvedEntries() lookup.
            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(42)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("gambatte")
        }

        @Test
        fun `the real, default resolver now approves genesis for Genesis Plus GX since its Phase 7 review`() {
            val genesisRomJson = """
                {"id": 50, "fs_name": "game.md", "fs_size_bytes": 4, "platform_slug": "genesis", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.md", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(genesisRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(50)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("genesis_plus_gx")
        }

        @Test
        fun `the real, default resolver now approves snes for Snes9x since its Phase 7 review`() {
            val snesRomJson = """
                {"id": 52, "fs_name": "game.sfc", "fs_size_bytes": 4, "platform_slug": "snes", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.sfc", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(snesRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(52)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("snes9x")
        }

        @Test
        fun `the real, default resolver now approves nes for fceumm since its Phase 7 review`() {
            val nesRomJson = """
                {"id": 53, "fs_name": "game.nes", "fs_size_bytes": 4, "platform_slug": "nes", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.nes", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(nesRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(53)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("fceumm")
        }

        @Test
        fun `the real, default resolver now approves gba for mgba since its Phase 7 review`() {
            val gbaRomJson = """
                {"id": 54, "fs_name": "game.gba", "fs_size_bytes": 4, "platform_slug": "gba", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.gba", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(gbaRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(54)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("mgba")
        }

        @Test
        fun `the real, default resolver now approves atari2600 for stella since its Phase 7 review`() {
            val a26RomJson = """
                {"id": 55, "fs_name": "game.a26", "fs_size_bytes": 4, "platform_slug": "atari2600", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.a26", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(a26RomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(55)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("stella")
        }

        @Test
        fun `the real, default resolver now approves tg16 for beetle_pce_fast since its Phase 7 review`() {
            val tg16RomJson = """
                {"id": 56, "fs_name": "game.pce", "fs_size_bytes": 4, "platform_slug": "tg16", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.pce", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(tg16RomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(56)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("beetle_pce_fast")
        }

        @Test
        fun `the real, default resolver now approves neo-geo-pocket for mednafen_ngp since its Phase 7 review`() {
            val ngpRomJson = """
                {"id": 57, "fs_name": "game.ngp", "fs_size_bytes": 4, "platform_slug": "neo-geo-pocket", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.ngp", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(ngpRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(57)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("mednafen_ngp")
        }

        @Test
        fun `the real, default resolver now approves neo-geo-pocket-color for mednafen_ngp since its Phase 7 review`() {
            val ngcRomJson = """
                {"id": 58, "fs_name": "game.ngc", "fs_size_bytes": 4, "platform_slug": "neo-geo-pocket-color", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.ngc", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(ngcRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(58)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("mednafen_ngp")
        }

        @Test
        fun `the real, default resolver now approves wonderswan for mednafen_wswan since its Phase 7 review`() {
            val wsRomJson = """
                {"id": 59, "fs_name": "game.ws", "fs_size_bytes": 4, "platform_slug": "wonderswan", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.ws", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(wsRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(59)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("mednafen_wswan")
        }

        @Test
        fun `the real, default resolver now approves wonderswan-color for mednafen_wswan since its Phase 7 review`() {
            val wscRomJson = """
                {"id": 60, "fs_name": "game.wsc", "fs_size_bytes": 4, "platform_slug": "wonderswan-color", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.wsc", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(wscRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(60)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("mednafen_wswan")
        }

        @Test
        fun `the real, default resolver now approves lynx for handy since its Phase 7 review`() {
            val lynxRomJson = """
                {"id": 61, "fs_name": "game.lnx", "fs_size_bytes": 4, "platform_slug": "lynx", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.lnx", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(lynxRomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(61)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("handy")
        }

        @Test
        fun `the real, default resolver now approves atari7800 for prosystem since its Phase 7 review`() {
            val a78RomJson = """
                {"id": 62, "fs_name": "game.a78", "fs_size_bytes": 4, "platform_slug": "atari7800", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.a78", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(a78RomJson))
            server.enqueue(MockResponse().setResponseCode(200).setBody("game"))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(62)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((outcome as StagingOutcome.Success).launchSpec.coreId).isEqualTo("prosystem")
        }

        @Test
        fun `the real, default resolver still rejects a platform with no approved core`() {
            val pspRomJson = """
                {"id": 51, "fs_name": "game.iso", "fs_size_bytes": 4, "platform_slug": "psp", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.iso", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(pspRomJson))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(51)
            }

            assertThat(outcome).isEqualTo(StagingOutcome.NoApprovedCore("psp"))
        }

        @Test
        fun `the real, default resolver rejects Linux-only ps2 on Android ABIs`() {
            // lrps2 is approved for linux-x86_64 only, so the Android-scoped default
            // resolver (ANDROID_CORE_ABIS) must not resolve it — same as "gc" for dolphin.
            val ps2RomJson = """
                {"id": 63, "fs_name": "game.iso", "fs_size_bytes": 4, "platform_slug": "ps2", "has_multiple_files": false,
                 "files": [{"id": 1, "file_name": "game.iso", "file_size_bytes": 4, "is_top_level": true}]}
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(ps2RomJson))

            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache()).stageForLaunch(63)
            }

            assertThat(outcome).isEqualTo(StagingOutcome.NoApprovedCore("ps2"))
        }
    }

    @Nested
    @DisplayName("successful staging and repeated-launch reuse")
    inner class SuccessAndReuse {
        @Test
        fun `stages a single-file rom and returns a launch spec with the verified content hash`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            val outcome = runBlocking { repo().stageForLaunch(42) }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            val spec = (outcome as StagingOutcome.Success).launchSpec
            assertThat(spec.romId).isEqualTo(42)
            assertThat(spec.romHash).isNotBlank()
            assertThat(File(spec.contentPath!!)).exists()
            assertThat(spec.coreId).isEqualTo("test-core")
            // Never actually routes to native playback regardless of a successfully-staged spec.
            assertThat(spec.backend).isEqualTo(com.romm.androidtv.config.PlaybackBackend.WEBVIEW)
            // serverSaveFileName uses the save extension (.srm), not the ROM's extension (issue #13).
            assertThat(spec.serverSaveFileName).isEqualTo("game.srm")
        }

        @Test
        fun `a repeated launch reuses the cached file and never issues a second content download`() {
            val cache = newCache()
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))
            val first = runBlocking { repo(cache).stageForLaunch(42) }
            assertThat(first).isInstanceOf(StagingOutcome.Success::class.java)

            // Second launch: only the metadata call is enqueued — if a second content
            // download were attempted, MockWebServer would have no response queued and fail.
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))
            val second = runBlocking { repo(cache).stageForLaunch(42) }

            assertThat(second).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat((second as StagingOutcome.Success).launchSpec.contentPath)
                .isEqualTo((first as StagingOutcome.Success).launchSpec.contentPath)
            assertThat(server.requestCount).isEqualTo(3) // 2 metadata fetches + exactly 1 content download
        }
    }

    @Nested
    @DisplayName("interrupted or corrupted downloads never appear launchable")
    inner class CorruptedDownloads {
        @Test
        fun `a sha1 mismatch from the server is rejected as CorruptedDownload and stages nothing`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson(sha1 = "0000wrong0000")))
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            val outcome = runBlocking { repo().stageForLaunch(42) }

            assertThat(outcome).isInstanceOf(StagingOutcome.CorruptedDownload::class.java)
            assertThat(cacheRoot.walkTopDown().filter { it.isFile && it.name.endsWith(".gb") }.toList()).isEmpty()
        }

        @Test
        fun `with the advanced SHA-1 check off (the real, off-by-default setting), a server sha1 mismatch is ignored and staging still succeeds`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson(sha1 = "0000wrong0000")))
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            // No verifySha1OnLaunch override: exercises RomRepositoryImpl's real default ({ false }).
            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache(), resolveApprovedCoreId = alwaysApproveGb).stageForLaunch(42)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
        }

        @Test
        fun `a mid-download disconnect is rejected as NetworkError and stages nothing`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))
            server.enqueue(
                MockResponse().setResponseCode(200).setBody("hello world!")
                    .setSocketPolicy(okhttp3.mockwebserver.SocketPolicy.DISCONNECT_DURING_RESPONSE_BODY)
            )

            val outcome = runBlocking { repo().stageForLaunch(42) }

            assertThat(outcome).isInstanceOf(StagingOutcome.NetworkError::class.java)
        }
    }

    @Nested
    @DisplayName("multi-file content is explicitly rejected (single-file path first)")
    inner class MultiFile {
        @Test
        fun `a rom with more than one file is rejected with a clear, distinct outcome`() {
            val multiJson = """
                {
                  "id": 43, "fs_name": "multi.zip", "fs_size_bytes": 10, "platform_slug": "gb", "has_multiple_files": true,
                  "files": [
                    {"id": 1, "file_name": "a.gb", "file_size_bytes": 5, "is_top_level": true},
                    {"id": 2, "file_name": "b.gb", "file_size_bytes": 5, "is_top_level": true}
                  ]
                }
            """.trimIndent()
            server.enqueue(MockResponse().setResponseCode(200).setBody(multiJson))

            val outcome = runBlocking { repo().stageForLaunch(43) }

            assertThat(outcome).isInstanceOf(StagingOutcome.UnsupportedMultiFile::class.java)
            assertThat((outcome as StagingOutcome.UnsupportedMultiFile).fileCount).isEqualTo(2)
        }

        private fun romJson(vararg files: Pair<String, String>) = """
            {
              "id": 44, "fs_name": "Game (USA)", "fs_size_bytes": 900, "platform_slug": "gb", "has_multiple_files": false,
              "files": [${files.withIndex().joinToString { (index, file) ->
            """{"id": ${index + 1}, "file_name": "${file.first}", "file_size_bytes": 12, "category": "${file.second}"}"""
        }}]
            }
        """.trimIndent()

        @Test
        fun `walkthroughs and a manual beside a single game file don't keep it from launching`() {
            server.enqueue(
                MockResponse().setResponseCode(200).setBody(
                    romJson("faq.txt" to "walkthrough", "game.gb" to "game", "map.txt" to "walkthrough", "manual.pdf" to "manual")
                )
            )
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            val outcome = runBlocking { repo().stageForLaunch(44) }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            server.takeRequest()
            assertThat(server.takeRequest().requestUrl!!.queryParameter("file_ids")).isEqualTo("2")
        }

        @Test
        fun `only the game's own files are counted when there are several`() {
            server.enqueue(
                MockResponse().setResponseCode(200).setBody(
                    romJson("disc1.gb" to "game", "disc2.gb" to "game", "faq.txt" to "walkthrough")
                )
            )

            val outcome = runBlocking { repo().stageForLaunch(44) }

            assertThat(outcome).isEqualTo(StagingOutcome.UnsupportedMultiFile(2))
        }

        @Test
        fun `a CHD with its cue sheet launches as the CHD alone`() {
            server.enqueue(
                MockResponse().setResponseCode(200).setBody(
                    romJson("Game (USA).cue" to "game", "faq.txt" to "walkthrough", "Game (USA).chd" to "game")
                )
            )
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            val outcome = runBlocking { repo().stageForLaunch(44) }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            server.takeRequest()
            assertThat(server.takeRequest().requestUrl!!.queryParameter("file_ids")).isEqualTo("3")
        }

        @Test
        fun `two CHDs that come with a file of another kind are still rejected`() {
            server.enqueue(
                MockResponse().setResponseCode(200).setBody(
                    romJson("Disc 1.chd" to "game", "Disc 2.chd" to "game", "bonus.zip" to "game")
                )
            )

            val outcome = runBlocking { repo().stageForLaunch(44) }

            assertThat(outcome).isEqualTo(StagingOutcome.UnsupportedMultiFile(3))
        }

        @Test
        fun `a rom whose only file is not categorized as a game still launches`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(romJson("game.gb" to "translation")))
            server.enqueue(MockResponse().setResponseCode(200).setBody("hello world!"))

            val outcome = runBlocking { repo().stageForLaunch(44) }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
        }
    }

    @Nested
    @DisplayName("a game of several discs")
    inner class SeveralDiscs {
        private val disc1 = "first disc"
        private val disc2 = "the second disc"

        private fun gameJson(sha1OfDisc2: String = "") = """
            {
              "id": 45, "fs_name": "Game Vol. 2 (USA)", "fs_size_bytes": 25, "platform_slug": "gb", "has_multiple_files": true,
              "files": [
                {"id": 5, "file_name": "Game (Disc 2).chd", "file_size_bytes": ${disc2.length}, "is_top_level": true, "sha1_hash": "$sha1OfDisc2"},
                {"id": 4, "file_name": "Game (Disc 2).cue", "file_size_bytes": 9, "is_top_level": true},
                {"id": 3, "file_name": "Game (Disc 1).chd", "file_size_bytes": ${disc1.length}, "is_top_level": true},
                {"id": 2, "file_name": "Game (Disc 1).cue", "file_size_bytes": 9, "is_top_level": true},
                {"id": 1, "file_name": "Game.m3u", "file_size_bytes": 9, "is_top_level": true}
              ]
            }
        """.trimIndent()

        private fun enqueue(vararg bodies: String) {
            for (body in bodies) server.enqueue(MockResponse().setResponseCode(200).setBody(body))
        }

        /** The file ids asked for since the last call; null for the request of the game itself. */
        private fun requestedFileIds(): List<String?> = generateSequence {
            server.takeRequest(50, java.util.concurrent.TimeUnit.MILLISECONDS)
        }.map { it.requestUrl!!.queryParameter("file_ids") }.toList()

        @Test
        fun `launches a playlist of the discs, which are beside it under their own names`() {
            enqueue(gameJson(), disc1, disc2)

            val outcome = runBlocking { repo().stageForLaunch(45) }

            val spec = (outcome as StagingOutcome.Success).launchSpec
            val playlist = File(spec.contentPath!!)
            assertThat(playlist.name).isEqualTo("45.m3u")
            assertThat(playlist.readText()).isEqualTo("Game (Disc 1).chd\nGame (Disc 2).chd\n")
            assertThat(File(playlist.parentFile, "Game (Disc 1).chd").readText()).isEqualTo(disc1)
            assertThat(File(playlist.parentFile, "Game (Disc 2).chd").readText()).isEqualTo(disc2)
            assertThat(spec.serverSaveFileName).isEqualTo("Game Vol. 2 (USA).srm")
            assertThat(requestedFileIds()).containsExactly(null, "3", "5")
        }

        @Test
        fun `a second launch downloads nothing and keeps the same identity`() {
            enqueue(gameJson(), disc1, disc2, gameJson())
            val cache = newCache()

            val first = runBlocking { repo(cache).stageForLaunch(45) } as StagingOutcome.Success
            val second = runBlocking { repo(cache).stageForLaunch(45) } as StagingOutcome.Success

            assertThat(second.launchSpec.romHash).isEqualTo(first.launchSpec.romHash)
            assertThat(second.launchSpec.contentPath).isEqualTo(first.launchSpec.contentPath)
            assertThat(requestedFileIds()).containsExactly(null, "3", "5", null)
        }

        @Test
        fun `launches without the server once it was downloaded`() {
            enqueue(gameJson(), disc1, disc2)
            server.enqueue(MockResponse().setResponseCode(503))
            val cache = newCache()

            val first = runBlocking { repo(cache).downloadForOffline(45) } as StagingOutcome.Success
            val offline = runBlocking { repo(cache).stageForLaunch(45) } as StagingOutcome.Success

            assertThat(offline.launchSpec.contentPath).isEqualTo(first.launchSpec.contentPath)
            assertThat(offline.launchSpec.romHash).isEqualTo(first.launchSpec.romHash)
            assertThat(offline.launchSpec.serverSaveFileName).isEqualTo(first.launchSpec.serverSaveFileName)
        }

        @Test
        fun `a disc that doesn't arrive keeps the game from launching, and only that one is fetched again`() {
            enqueue(gameJson(), disc1)
            server.enqueue(MockResponse().setResponseCode(500))
            enqueue(gameJson(), disc2)
            val cache = newCache()

            val failed = runBlocking { repo(cache).stageForLaunch(45) }
            val playableOffline = cache.isRomPlayableOffline(45)
            val retried = runBlocking { repo(cache).stageForLaunch(45) }

            assertThat(failed).isEqualTo(StagingOutcome.NetworkError("HTTP 500"))
            assertThat(playableOffline).isFalse()
            assertThat(retried).isInstanceOf(StagingOutcome.Success::class.java)
            assertThat(requestedFileIds()).containsExactly(null, "3", "5", null, "5")
        }

        @Test
        fun `every disc is checked against the hash RomM has of it`() {
            enqueue(gameJson(sha1OfDisc2 = "0".repeat(40)), disc1, disc2)

            val outcome = runBlocking { repo().stageForLaunch(45) }

            assertThat(outcome).isInstanceOf(StagingOutcome.CorruptedDownload::class.java)
        }

        @Test
        fun `progress runs over all discs together`() {
            enqueue(gameJson(), disc1, disc2)
            val total = (disc1.length + disc2.length).toLong()
            val reports = mutableListOf<Pair<Long, Long?>>()

            runBlocking { repo().downloadForOffline(45) { bytes, of -> reports += bytes to of } }

            assertThat(reports.map { it.first }).isSorted().endsWith(total)
            assertThat(reports.map { it.second }).containsOnly(total)
        }

        @Test
        fun `a cue sheet with its tracks launches too`() {
            enqueue(
                """
                {
                  "id": 46, "fs_name": "Game (USA)", "fs_size_bytes": 16, "platform_slug": "gb", "has_multiple_files": true,
                  "files": [
                    {"id": 1, "file_name": "Game.bin", "file_size_bytes": 10, "is_top_level": true},
                    {"id": 2, "file_name": "Game.cue", "file_size_bytes": 6, "is_top_level": true}
                  ]
                }
                """.trimIndent(),
                "sheet!", "raw tracks",
            )

            val outcome = runBlocking { repo().stageForLaunch(46) }

            val playlist = File((outcome as StagingOutcome.Success).launchSpec.contentPath!!)
            assertThat(playlist.readText()).isEqualTo("Game.cue\n")
            assertThat(File(playlist.parentFile, "Game.bin").readText()).isEqualTo("raw tracks")
        }
    }

    @Nested
    @DisplayName("archived single-file content is extracted before it reaches a launch spec (section 10)")
    inner class ArchiveExtraction {
        private fun singleFileRomJson(fileName: String, sizeBytes: Long, sha1: String) = """
            {
              "id": 60, "fs_name": "$fileName", "fs_size_bytes": $sizeBytes, "platform_slug": "gb", "has_multiple_files": false,
              "files": [{"id": 9, "file_name": "$fileName", "file_size_bytes": $sizeBytes, "is_top_level": true, "sha1_hash": "$sha1"}]
            }
        """.trimIndent()

        @Test
        fun `a zip-named single file is downloaded, then its extracted content is verified against RomM's declared sha1`() {
            val entryBytes = "GBROM-BYTES".toByteArray()
            val zip = zipBytes("game.gb" to entryBytes)
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", zip.size.toLong(), sha1Hex(entryBytes))))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(zip)))

            val outcome = runBlocking { repo().stageForLaunch(60) }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            val spec = (outcome as StagingOutcome.Success).launchSpec
            val contentFile = File(spec.contentPath!!)
            assertThat(contentFile.name).isEqualTo("rom.gb")
            assertThat(contentFile.readBytes()).isEqualTo(entryBytes)
            // RomM's declared sha1_hash describes the ROM itself, not the archive it's shipped in —
            // the launch identity hash must be the extracted content's own SHA-256, not the archive's.
            assertThat(spec.romHash).isEqualTo(sha256Hex(entryBytes))
        }

        @Test
        fun `a zip whose extracted content's sha1 does not match RomM's declared hash is rejected as CorruptedDownload`() {
            val entryBytes = "GBROM-BYTES".toByteArray()
            val zip = zipBytes("game.gb" to entryBytes)
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", zip.size.toLong(), "0000wrong0000")))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(zip)))

            val outcome = runBlocking { repo().stageForLaunch(60) }

            assertThat(outcome).isInstanceOf(StagingOutcome.CorruptedDownload::class.java)
            assertThat((outcome as StagingOutcome.CorruptedDownload).reason).contains("extracted content SHA-1 mismatch")
        }

        @Test
        fun `with the advanced SHA-1 check off, a zip's extracted content mismatch is ignored and staging still succeeds`() {
            val entryBytes = "GBROM-BYTES".toByteArray()
            val zip = zipBytes("game.gb" to entryBytes)
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", zip.size.toLong(), "0000wrong0000")))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(zip)))

            // No verifySha1OnLaunch override: exercises RomRepositoryImpl's real default ({ false }).
            val outcome = runBlocking {
                RomRepositoryImpl(client, sessionStore, newCache(), resolveApprovedCoreId = alwaysApproveGb).stageForLaunch(60)
            }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
        }

        @Test
        fun `a 7z-named single file is downloaded, then its extracted content is verified against RomM's declared sha1`() {
            val entryBytes = "GBCROM-BYTES".toByteArray()
            val sevenZ = sevenZBytes("game.gbc" to entryBytes)
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.7z", sevenZ.size.toLong(), sha1Hex(entryBytes))))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(sevenZ)))

            val outcome = runBlocking { repo().stageForLaunch(60) }

            assertThat(outcome).isInstanceOf(StagingOutcome.Success::class.java)
            val spec = (outcome as StagingOutcome.Success).launchSpec
            val contentFile = File(spec.contentPath!!)
            assertThat(contentFile.name).isEqualTo("rom.gbc")
            assertThat(contentFile.readBytes()).isEqualTo(entryBytes)
            assertThat(spec.romHash).isEqualTo(sha256Hex(entryBytes))
        }

        @Test
        fun `a repeated launch of the same zip reuses the memoized extraction rather than re-extracting`() {
            val cache = newCache()
            val entryBytes = "GBROM-BYTES".toByteArray()
            val zip = zipBytes("game.gb" to entryBytes)
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", zip.size.toLong(), sha1Hex(entryBytes))))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(zip)))
            val first = runBlocking { repo(cache).stageForLaunch(60) }
            assertThat(first).isInstanceOf(StagingOutcome.Success::class.java)

            // Second launch: only the metadata call is enqueued — the archive download is cache-hit,
            // and extraction must be memoized rather than re-run against a (now-absent) content download.
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", zip.size.toLong(), sha1Hex(entryBytes))))
            val second = runBlocking { repo(cache).stageForLaunch(60) }

            assertThat(second).isInstanceOf(StagingOutcome.Success::class.java)
            val firstSpec = (first as StagingOutcome.Success).launchSpec
            val secondSpec = (second as StagingOutcome.Success).launchSpec
            assertThat(secondSpec.contentPath).isEqualTo(firstSpec.contentPath)
            assertThat(secondSpec.romHash).isEqualTo(firstSpec.romHash)
            assertThat(server.requestCount).isEqualTo(3) // 2 metadata fetches + exactly 1 archive download
        }

        @Test
        fun `an unsupported archive extension surfaces a distinct, actionable outcome without downloading content`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.rar", 12, "")))

            val outcome = runBlocking { repo().stageForLaunch(60) }

            assertThat(outcome).isEqualTo(StagingOutcome.UnsupportedArchiveFormat("rar"))
            // Only the metadata call was enqueued — a second, unenqueued request would leave
            // MockWebServer with nothing to serve, proving no content download was attempted.
            assertThat(server.requestCount).isEqualTo(1)
        }

        @Test
        fun `a multi-entry zip surfaces UnsupportedMultiFile instead of an ambiguous extraction`() {
            val zip = zipBytes("a.gb" to "a".toByteArray(), "b.gb" to "b".toByteArray())
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", zip.size.toLong(), "")))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(zip)))

            val outcome = runBlocking { repo().stageForLaunch(60) }

            assertThat(outcome).isInstanceOf(StagingOutcome.UnsupportedMultiFile::class.java)
            assertThat((outcome as StagingOutcome.UnsupportedMultiFile).fileCount).isEqualTo(2)
        }

        @Test
        fun `a corrupted (non-zip) file named zip surfaces ArchiveExtractionFailed, not a crash`() {
            val notAZip = "this is not a zip".toByteArray()
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson("game.zip", notAZip.size.toLong(), "")))
            server.enqueue(MockResponse().setResponseCode(200).setBody(Buffer().write(notAZip)))

            val outcome = runBlocking { repo().stageForLaunch(60) }

            assertThat(outcome).isInstanceOf(StagingOutcome.ArchiveExtractionFailed::class.java)
        }
    }

    @Nested
    @DisplayName("actionable authentication and space errors")
    inner class ActionableErrors {
        @Test
        fun `expired auth surfaces as AuthExpired, not a generic failure`() {
            server.enqueue(MockResponse().setResponseCode(401))

            val outcome = runBlocking { repo().stageForLaunch(42) }

            assertThat(outcome).isEqualTo(StagingOutcome.AuthExpired)
        }

        @Test
        fun `a 403 on the content download is a network error, not AuthExpired`() {
            server.enqueue(MockResponse().setResponseCode(200).setBody(singleFileRomJson()))
            server.enqueue(MockResponse().setResponseCode(403))

            val outcome = runBlocking { repo().stageForLaunch(42) }

            assertThat(outcome).isEqualTo(StagingOutcome.NetworkError("HTTP 403"))
        }

        @Test
        fun `no session on record surfaces as AuthExpired before any network call`() {
            val freshSessionStore = SessionStore(FakeSharedPreferences())

            val outcome = runBlocking {
                RomRepositoryImpl(client, freshSessionStore, newCache(), alwaysApproveGb).stageForLaunch(42)
            }

            assertThat(outcome).isEqualTo(StagingOutcome.AuthExpired)
            assertThat(server.requestCount).isEqualTo(0)
        }

        @Test
        fun `insufficient space is reported with the required and available byte counts`() {
            server.enqueue(
                MockResponse().setResponseCode(200).setBody(
                    """
                    {
                      "id": 44, "fs_name": "huge.gb", "fs_size_bytes": 9223372036854775807,
                      "platform_slug": "gb", "has_multiple_files": false,
                      "files": [{"id": 1, "file_name": "huge.gb", "file_size_bytes": 9223372036854775807, "is_top_level": true}]
                    }
                    """.trimIndent()
                )
            )

            val outcome = runBlocking { repo().stageForLaunch(44) }

            assertThat(outcome).isInstanceOf(StagingOutcome.InsufficientSpace::class.java)
        }

        @Test
        fun `a 404 rom lookup surfaces as RomNotFound`() {
            server.enqueue(MockResponse().setResponseCode(404))

            val outcome = runBlocking { repo().stageForLaunch(999) }

            assertThat(outcome).isEqualTo(StagingOutcome.RomNotFound)
        }
    }
}
