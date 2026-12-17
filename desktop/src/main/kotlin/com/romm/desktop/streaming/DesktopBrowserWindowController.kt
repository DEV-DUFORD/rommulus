package com.romm.desktop.streaming

import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import java.util.concurrent.CompletableFuture
import java.util.concurrent.TimeUnit
import java.util.logging.Level
import java.util.logging.Logger

/**
 * Controls a Chromium-family streaming app window's fullscreen / windowed state in-place
 * via its loopback-only Chrome DevTools Protocol (`--remote-debugging-port`) endpoint.
 *
 * Unlike `document.exitFullscreen()`, CDP's `Browser.setWindowBounds` can exit browser-level
 * `--start-fullscreen` mode and toggle back to fullscreen seamlessly across Windows, Linux
 * (X11/Wayland/Flatpak), and macOS without reloading the page or interrupting WebRTC video.
 */
internal object DesktopBrowserWindowController {

    private val log: Logger = Logger.getLogger(DesktopBrowserWindowController::class.java.name)
    private const val CDP_TIMEOUT_SECONDS = 3L

    private val cdpHttpClient: OkHttpClient by lazy {
        OkHttpClient.Builder()
            .connectTimeout(2, TimeUnit.SECONDS)
            .readTimeout(3, TimeUnit.SECONDS)
            .writeTimeout(2, TimeUnit.SECONDS)
            .build()
    }

    internal data class WindowStateResult(
        val applied: Boolean,
        val fullscreen: Boolean,
    )

    /** Queries whether the active page window is currently fullscreen, or `null` if unavailable. */
    fun queryFullscreen(cdpPort: Int, client: OkHttpClient = cdpHttpClient): Boolean? = runCatching {
        withBrowserWebSocket(cdpPort, client) { ws, pageTargetId ->
            val info = sendCdpCommand(
                ws = ws,
                id = 1,
                method = "Browser.getWindowForTarget",
                paramsJson = """{"targetId":${jsonString(pageTargetId)}}""",
            ) ?: return@withBrowserWebSocket null
            parseWindowState(info)?.equals("fullscreen", ignoreCase = true)
        }
    }.getOrNull()

    /**
     * Switches the Chromium window to fullscreen or windowed (`normal`) mode in-place.
     * When [targetFullscreen] is `null`, queries the live window state first and flips it.
     */
    fun setOrToggleFullscreen(
        cdpPort: Int,
        targetFullscreen: Boolean?,
        client: OkHttpClient = cdpHttpClient,
    ): WindowStateResult? = runCatching {
        withBrowserWebSocket(cdpPort, client) { ws, pageTargetId ->
            val info = sendCdpCommand(
                ws = ws,
                id = 1,
                method = "Browser.getWindowForTarget",
                paramsJson = """{"targetId":${jsonString(pageTargetId)}}""",
            ) ?: return@withBrowserWebSocket null
            val windowId = parseWindowId(info) ?: return@withBrowserWebSocket null
            val currentlyFullscreen = parseWindowState(info)?.equals("fullscreen", ignoreCase = true) ?: false
            val desiredFullscreen = targetFullscreen ?: !currentlyFullscreen
            val desiredState = if (desiredFullscreen) "fullscreen" else "normal"

            val resp = sendCdpCommand(
                ws = ws,
                id = 2,
                method = "Browser.setWindowBounds",
                paramsJson = """{"windowId":$windowId,"bounds":{"windowState":"$desiredState"}}""",
            ) ?: return@withBrowserWebSocket null
            val ok = !resp.contains(""""error"""")
            WindowStateResult(applied = ok, fullscreen = if (ok) desiredFullscreen else currentlyFullscreen)
        }
    }.onFailure { e ->
        log.log(Level.FINE, "CDP window state control failed on port $cdpPort", e)
    }.getOrNull()

    /** Closes the Chromium instance cleanly via CDP `Browser.close` (needed on macOS LaunchServices launches). */
    fun closeBrowser(cdpPort: Int, client: OkHttpClient = cdpHttpClient): Boolean = runCatching {
        val versionBody = httpGet(client, "http://127.0.0.1:$cdpPort/json/version") ?: return false
        val wsUrl = parseWebSocketDebuggerUrl(versionBody) ?: return false
        val session = CdpSession()
        val ws = client.newWebSocket(Request.Builder().url(wsUrl).build(), session)
        try {
            if (!session.awaitOpen(CDP_TIMEOUT_SECONDS)) return false
            val resp = sendCdpCommand(session, id = 1, method = "Browser.close", paramsJson = "{}")
            resp != null && !resp.contains(""""error"""")
        } finally {
            runCatching { ws.close(1000, "done") }
        }
    }.onFailure { e ->
        log.log(Level.FINE, "CDP Browser.close failed on port $cdpPort", e)
    }.getOrDefault(false)

    private fun <T> withBrowserWebSocket(
        cdpPort: Int,
        client: OkHttpClient,
        block: (CdpSession, String) -> T?,
    ): T? {
        val versionBody = httpGet(client, "http://127.0.0.1:$cdpPort/json/version") ?: return null
        val wsUrl = parseWebSocketDebuggerUrl(versionBody) ?: return null
        val listBody = httpGet(client, "http://127.0.0.1:$cdpPort/json/list") ?: return null
        val pageTargetId = parseFirstPageTargetId(listBody) ?: return null

        val session = CdpSession()
        val req = Request.Builder().url(wsUrl).build()
        val ws = client.newWebSocket(req, session)
        try {
            if (!session.awaitOpen(CDP_TIMEOUT_SECONDS)) return null
            return block(session, pageTargetId)
        } finally {
            runCatching { ws.close(1000, "done") }
        }
    }

    private fun sendCdpCommand(
        ws: CdpSession,
        id: Int,
        method: String,
        paramsJson: String,
    ): String? {
        val payload = """{"id":$id,"method":"$method","params":$paramsJson}"""
        return ws.sendAndAwait(id, payload, CDP_TIMEOUT_SECONDS)
    }

    private fun httpGet(client: OkHttpClient, url: String): String? = runCatching {
        client.newCall(Request.Builder().url(url).get().build()).execute().use { resp ->
            if (!resp.isSuccessful) null else resp.body?.string()
        }
    }.getOrNull()

    internal fun parseWebSocketDebuggerUrl(json: String): String? =
        WS_URL_REGEX.find(json)?.groupValues?.get(1)

    internal fun parseFirstPageTargetId(json: String): String? {
        // Match target objects containing `"type": "page"` and extract `"id"`.
        for (objMatch in JSON_OBJECT_REGEX.findAll(json)) {
            val obj = objMatch.value
            if (PAGE_TYPE_REGEX.containsMatchIn(obj)) {
                val id = ID_STRING_REGEX.find(obj)?.groupValues?.get(1)
                if (!id.isNullOrBlank()) return id
            }
        }
        return null
    }

    internal fun parseWindowId(json: String): Long? =
        WINDOW_ID_REGEX.find(json)?.groupValues?.get(1)?.toLongOrNull()

    internal fun parseWindowState(json: String): String? =
        WINDOW_STATE_REGEX.find(json)?.groupValues?.get(1)

    private fun jsonString(value: String): String = buildString(value.length + 2) {
        append('"')
        for (ch in value) {
            when (ch) {
                '\\' -> append("\\\\")
                '"' -> append("\\\"")
                else -> append(ch)
            }
        }
        append('"')
    }

    private class CdpSession : WebSocketListener() {
        private val openFuture = CompletableFuture<Boolean>()
        @Volatile
        private var socket: WebSocket? = null
        @Volatile
        private var expectedId: Int = -1
        @Volatile
        private var responseFuture: CompletableFuture<String?>? = null

        override fun onOpen(webSocket: WebSocket, response: Response) {
            socket = webSocket
            openFuture.complete(true)
        }

        override fun onMessage(webSocket: WebSocket, text: String) {
            val id = expectedId
            val fut = responseFuture ?: return
            if (id >= 0 && Regex(""""id"\s*:\s*$id\b""").containsMatchIn(text)) {
                fut.complete(text)
            }
        }

        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
            openFuture.complete(false)
            responseFuture?.complete(null)
        }

        override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
            openFuture.complete(false)
            responseFuture?.complete(null)
        }

        fun awaitOpen(timeoutSeconds: Long): Boolean =
            runCatching { openFuture.get(timeoutSeconds, TimeUnit.SECONDS) }.getOrDefault(false)

        fun sendAndAwait(id: Int, payload: String, timeoutSeconds: Long): String? {
            val ws = socket ?: return null
            val fut = CompletableFuture<String?>()
            expectedId = id
            responseFuture = fut
            if (!ws.send(payload)) return null
            return runCatching { fut.get(timeoutSeconds, TimeUnit.SECONDS) }.getOrNull()
        }
    }

    private val WS_URL_REGEX = Regex(""""webSocketDebuggerUrl"\s*:\s*"([^"]+)"""")
    private val JSON_OBJECT_REGEX = Regex("""\{[^{}]*}""")
    private val PAGE_TYPE_REGEX = Regex(""""type"\s*:\s*"page"""")
    private val ID_STRING_REGEX = Regex(""""id"\s*:\s*"([^"]+)"""")
    private val WINDOW_ID_REGEX = Regex(""""windowId"\s*:\s*(\d+)""")
    private val WINDOW_STATE_REGEX = Regex(""""windowState"\s*:\s*"([^"]+)"""")
}
