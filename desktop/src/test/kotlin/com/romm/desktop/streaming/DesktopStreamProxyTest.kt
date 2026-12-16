package com.romm.desktop.streaming

import com.romm.androidtv.controller.config.PhysicalBinding
import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.androidtv.controller.model.NeutralKey
import com.sun.net.httpserver.HttpServer
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test
import java.io.BufferedReader
import java.io.InputStreamReader
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

class DesktopStreamProxyTest {

    private fun defaultConfig(token: String) = DesktopStreamOverlayScript.Config(
        controlToken = token,
        romTitle = "Super Mario 64",
        containerLabel = "Dolphin",
        multiplayer = false,
        supportsLiveStates = true,
        maxSlots = 3,
        initialBitrateKbps = 8_000,
    )

    @Test
    fun `injects overlay script into proxied HTML and patches selkies-core cursor`() {
        val upstream = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0)
        upstream.createContext("/streaming-1/") { ex ->
            val html = "<!doctype html><html><head><title>Webstation</title></head><body><iframe id=\"session-frame\"></iframe></body></html>"
                .toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "text/html; charset=utf-8")
            ex.responseHeaders.add("Content-Security-Policy", "default-src 'self'")
            ex.sendResponseHeaders(200, html.size.toLong())
            ex.responseBody.use { it.write(html) }
        }
        upstream.createContext("/streaming-1/selkies-core.js") { ex ->
            val js = "class X{async updateServerCursor(e){this.draw(e);}}".toByteArray(Charsets.UTF_8)
            ex.responseHeaders.add("Content-Type", "application/javascript")
            ex.sendResponseHeaders(200, js.size.toLong())
            ex.responseBody.use { it.write(js) }
        }
        upstream.start()

        val client = OkHttpClient()
        val upstreamOrigin = "http://127.0.0.1:${upstream.address.port}"
        val proxy = DesktopStreamProxy(
            upstreamOrigin = upstreamOrigin,
            client = client,
            overlayConfigBuilder = ::defaultConfig,
            onSlotControl = { _, _ -> true to "ok" },
            onBitrateSelected = {},
            onExit = {},
        )

        try {
            val localUrl = proxy.toLocalRoomUrl("$upstreamOrigin/streaming-1/?token=abc")
            assertThat(localUrl).isEqualTo("http://127.0.0.1:${proxy.port}/streaming-1/?token=abc")

            client.newCall(Request.Builder().url(localUrl).get().build()).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                assertThat(resp.header("Content-Security-Policy")).isNull()
                val body = resp.body!!.string()
                assertThat(body).contains("""<head><script src="/__rommulus/overlay.js"></script><title>Webstation</title>""")
            }

            client.newCall(Request.Builder().url("${proxy.localOrigin}/__rommulus/overlay.js").get().build()).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                val js = resp.body!!.string()
                assertThat(js).contains("Super Mario 64")
                assertThat(js).contains("__rommulusPaused")
                assertThat(js).contains("getGamepads")
            }

            client.newCall(Request.Builder().url("${proxy.localOrigin}/streaming-1/selkies-core.js").get().build()).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                val js = resp.body!!.string()
                assertThat(js).contains("cursorDiv.style.display=`none`")
            }
        } finally {
            proxy.close()
            upstream.stop(0)
        }
    }

    @Test
    fun `control API enforces per-session token and dispatches state bitrate and exit callbacks`() {
        val client = OkHttpClient()
        val slotCall = AtomicReference<Pair<Boolean, Int>>()
        val bitrateCall = AtomicReference<Int?>()
        val shortcutCall = AtomicReference<StreamPauseShortcut>()
        val fullscreenState = AtomicReference(true)
        val exitLatch = CountDownLatch(1)
        val exitSave = AtomicReference<Boolean>()

        val proxy = DesktopStreamProxy(
            upstreamOrigin = "http://127.0.0.1:1",
            client = client,
            overlayConfigBuilder = { token ->
                defaultConfig(token).copy(
                    initialPauseShortcut = shortcutCall.get() ?: StreamPauseShortcut.DEFAULT,
                    initialFullscreen = fullscreenState.get(),
                )
            },
            onSlotControl = { isSave, slot ->
                slotCall.set(isSave to slot)
                true to "Saved state to slot #$slot"
            },
            onBitrateSelected = { kbps -> bitrateCall.set(kbps) },
            onPauseShortcutUpdated = { shortcut -> shortcutCall.set(shortcut) },
            onQueryDisplayMode = { fullscreenState.get() },
            onDisplayModeToggle = { requested ->
                val next = requested ?: !fullscreenState.get()
                fullscreenState.set(next)
                true to next
            },
            onExit = { save ->
                exitSave.set(save)
                exitLatch.countDown()
            },
        )

        try {
            val json = "application/json".toMediaType()
            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/state")
                    .post("""{"action":"save","slot":2}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(403)
            }

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/state")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .post("""{"action":"save","slot":2}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                assertThat(resp.body!!.string()).contains("Saved state to slot #2")
            }
            assertThat(slotCall.get()).isEqualTo(true to 2)

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/bitrate")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .post("""{"kbps":12000}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
            }
            assertThat(bitrateCall.get()).isEqualTo(12_000)

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/pause-shortcut")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .post("""{"primary":{"kind":"button","index":8},"secondary":{"kind":"button","index":9}}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
            }
            assertThat(shortcutCall.get()).isEqualTo(
                StreamPauseShortcut(
                    primary = PhysicalBinding.Key(NeutralKey.BUTTON_SELECT.platformCode),
                    secondary = PhysicalBinding.Key(NeutralKey.BUTTON_START.platformCode),
                ),
            )

            // Re-fetching overlay.js picks up the updated shortcut and display mode toggle.
            client.newCall(Request.Builder().url("${proxy.localOrigin}/__rommulus/overlay.js").get().build()).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                val js = resp.body!!.string()
                assertThat(js).contains(""""index":8,"label":"Select"""")
                assertThat(js).contains(""""index":9,"label":"Start"""")
                assertThat(js).contains("Display Mode:")
                assertThat(js).contains("/__rommulus/api/display-mode")
                assertThat(js).contains("1280 × 800 (16:10)")
                assertThat(js).contains("width: 1280, height: 800")
            }

            // Display mode API enforces token, queries live state, and toggles fullscreen <-> windowed.
            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/display-mode")
                    .get()
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(403)
            }

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/display-mode")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .get()
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                assertThat(resp.body!!.string()).isEqualTo("""{"ok":true,"fullscreen":true}""")
            }

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/display-mode")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .post("""{"toggle":true}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                assertThat(resp.body!!.string()).isEqualTo("""{"ok":true,"fullscreen":false}""")
            }
            assertThat(fullscreenState.get()).isFalse()

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/display-mode")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .post("""{"fullscreen":true}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
                assertThat(resp.body!!.string()).isEqualTo("""{"ok":true,"fullscreen":true}""")
            }
            assertThat(fullscreenState.get()).isTrue()

            client.newCall(
                Request.Builder()
                    .url("${proxy.localOrigin}/__rommulus/api/exit")
                    .header("X-Rommulus-Token", proxy.sessionControlToken)
                    .post("""{"save":true}""".toRequestBody(json))
                    .build(),
            ).execute().use { resp ->
                assertThat(resp.code).isEqualTo(200)
            }
            assertThat(exitLatch.await(3, TimeUnit.SECONDS)).isTrue()
            assertThat(exitSave.get()).isTrue()
        } finally {
            proxy.close()
        }
    }

    @Test
    fun `relays WebSocket upgrade as a raw bidirectional TCP tunnel`() {
        val echoServer = ServerSocket(0, 8, InetAddress.getLoopbackAddress())
        val serverThread = Thread {
            echoServer.accept().use { sock ->
                val reader = BufferedReader(InputStreamReader(sock.getInputStream(), Charsets.ISO_8859_1))
                val reqLine = reader.readLine()
                var hostHeader = ""
                while (true) {
                    val line = reader.readLine() ?: break
                    if (line.isEmpty()) break
                    if (line.startsWith("Host:", ignoreCase = true)) hostHeader = line
                }
                val out = sock.getOutputStream()
                val resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nX-Seen: $reqLine|$hostHeader\r\n\r\n"
                out.write(resp.toByteArray(Charsets.ISO_8859_1))
                out.flush()
                val payload = reader.readLine()
                out.write("ECHO:$payload\n".toByteArray(Charsets.UTF_8))
                out.flush()
            }
        }.apply { isDaemon = true; start() }

        val upstreamOrigin = "http://127.0.0.1:${echoServer.localPort}"
        val proxy = DesktopStreamProxy(
            upstreamOrigin = upstreamOrigin,
            client = OkHttpClient(),
            overlayConfigBuilder = ::defaultConfig,
            onSlotControl = { _, _ -> true to "ok" },
            onBitrateSelected = {},
            onExit = {},
        )

        try {
            Socket("127.0.0.1", proxy.port).use { clientSock ->
                clientSock.soTimeout = 3_000
                val out = clientSock.getOutputStream()
                val upgradeReq = "GET /streaming-1/ws/room?token=xyz HTTP/1.1\r\n" +
                    "Host: 127.0.0.1:${proxy.port}\r\n" +
                    "Upgrade: websocket\r\n" +
                    "Connection: Upgrade\r\n" +
                    "Origin: http://127.0.0.1:${proxy.port}\r\n\r\n"
                out.write(upgradeReq.toByteArray(Charsets.ISO_8859_1))
                out.flush()

                val reader = BufferedReader(InputStreamReader(clientSock.getInputStream(), Charsets.ISO_8859_1))
                val statusLine = reader.readLine()
                assertThat(statusLine).isEqualTo("HTTP/1.1 101 Switching Protocols")
                var seenHeader = ""
                while (true) {
                    val line = reader.readLine() ?: break
                    if (line.isEmpty()) break
                    if (line.startsWith("X-Seen:")) seenHeader = line
                }
                assertThat(seenHeader).contains("GET /streaming-1/ws/room?token=xyz HTTP/1.1")
                assertThat(seenHeader).contains("Host: 127.0.0.1:${echoServer.localPort}")

                out.write("hello-selkies\n".toByteArray(Charsets.UTF_8))
                out.flush()
                assertThat(reader.readLine()).isEqualTo("ECHO:hello-selkies")
            }
        } finally {
            proxy.close()
            echoServer.close()
            serverThread.join(2_000)
        }
    }
}
