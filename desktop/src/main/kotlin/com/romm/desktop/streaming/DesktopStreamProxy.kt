package com.romm.desktop.streaming

import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.MediaType.Companion.toMediaTypeOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.Closeable
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.security.SecureRandom
import java.util.Collections
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.logging.Level
import java.util.logging.Logger
import javax.net.ssl.SNIHostName
import javax.net.ssl.SSLSocket

/**
 * Lightweight loopback (`127.0.0.1`) HTTP/1.1 + raw WebSocket TCP/TLS reverse proxy
 * used during Linux remote container streaming.
 *
 * Launching Chromium against `http://127.0.0.1:<port>/...` (a Chromium secure context)
 * lets RomMulus:
 *  - Inject [DesktopStreamOverlayScript] into both the outer Webstation page and the
 *    same-origin `#session-frame` Selkies iframe so `L3 + R3` opens an in-stream Pause
 *    Menu right over the live game video while neutralizing `navigator.getGamepads()` for
 *    Selkies (eliminating dual-window focus fighting and dual-input bugs).
 *  - Patch `selkies-core.js` to hide the remote OS cursor (Android v0.4.0 parity).
 *  - Relay WebSocket upgrades as a raw TCP/TLS byte tunnel with `TCP_NODELAY` for
 *    sub-millisecond video/audio/input forwarding.
 *  - Expose `/__rommulus/api/{state,bitrate,exit}` protected by a random per-session
 *    `X-Rommulus-Token` header so in-stream actions call RomM with the app's Bearer auth.
 */
internal class DesktopStreamProxy(
    upstreamOrigin: String,
    private val client: OkHttpClient,
    private val overlayConfigBuilder: (controlToken: String) -> DesktopStreamOverlayScript.Config,
    private val onSlotControl: (isSave: Boolean, slot: Int) -> Pair<Boolean, String>,
    private val onBitrateSelected: (kbps: Int?) -> Unit,
    private val onPauseShortcutUpdated: (com.romm.androidtv.controller.config.StreamPauseShortcut) -> Unit = {},
    private val onQueryDisplayMode: () -> Boolean? = { null },
    private val onDisplayModeToggle: (fullscreen: Boolean?) -> Pair<Boolean, Boolean> = { false to (it ?: true) },
    private val onExit: (save: Boolean) -> Unit,
) : Closeable {

    private val upstreamBaseUrl: HttpUrl = upstreamOrigin.trimEnd('/').toHttpUrl()
    private val controlToken: String = generateToken()

    private val closed = AtomicBoolean(false)
    private val serverSocket: ServerSocket = ServerSocket(0, 64, InetAddress.getLoopbackAddress())
    private val activeSockets: MutableSet<Socket> = Collections.synchronizedSet(HashSet())
    private val executor: ExecutorService = Executors.newCachedThreadPool { r ->
        Thread(r, "romm-stream-proxy").apply { isDaemon = true }
    }

    val port: Int get() = serverSocket.localPort
    val localOrigin: String get() = "http://127.0.0.1:$port"
    internal val sessionControlToken: String get() = controlToken

    init {
        executor.execute { acceptLoop() }
    }

    /** Rewrites a resolved upstream room URL (e.g. `https://romm.../streaming-2/?token=...`) onto `127.0.0.1:<port>`. */
    fun toLocalRoomUrl(upstreamRoomUrl: String): String {
        val parsed = upstreamRoomUrl.toHttpUrl()
        val path = parsed.encodedPath.ifBlank { "/" }
        val query = parsed.encodedQuery?.let { "?$it" }.orEmpty()
        return "$localOrigin$path$query"
    }

    private fun acceptLoop() {
        while (!closed.get()) {
            val sock = try {
                serverSocket.accept()
            } catch (_: IOException) {
                break
            }
            sock.tcpNoDelay = true
            activeSockets.add(sock)
            executor.execute {
                try {
                    handleConnection(sock)
                } catch (_: IOException) {
                    // Normal client disconnect / shutdown.
                } catch (e: Exception) {
                    log.log(Level.FINE, "Stream proxy connection error", e)
                } finally {
                    activeSockets.remove(sock)
                    runCatching { sock.close() }
                }
            }
        }
    }

    private fun handleConnection(clientSocket: Socket) {
        val input = BufferedInputStream(clientSocket.getInputStream(), 16 * 1024)
        val output = clientSocket.getOutputStream()

        val requestLine = readLine(input) ?: return
        if (requestLine.isBlank()) return
        val parts = requestLine.split(' ', limit = 3)
        if (parts.size < 3) return
        val method = parts[0]
        val rawTarget = parts[1]
        val httpVersion = parts[2]

        val headers = LinkedHashMap<String, MutableList<String>>()
        while (true) {
            val line = readLine(input) ?: return
            if (line.isEmpty()) break
            val colon = line.indexOf(':')
            if (colon <= 0) continue
            val name = line.substring(0, colon).trim()
            val value = line.substring(colon + 1).trim()
            headers.getOrPut(name.lowercase()) { mutableListOf() }.add(value)
        }

        val upgrade = headers["upgrade"]?.firstOrNull()
        if (upgrade != null && upgrade.equals("websocket", ignoreCase = true)) {
            handleWebSocketTunnel(clientSocket, input, output, method, rawTarget, httpVersion, headers)
            return
        }

        val contentLength = headers["content-length"]?.firstOrNull()?.toIntOrNull()?.coerceAtLeast(0) ?: 0
        val requestBodyBytes = if (contentLength > 0 && contentLength <= MAX_REQUEST_BODY_BYTES) {
            readExact(input, contentLength)
        } else {
            ByteArray(0)
        }

        val pathOnly = rawTarget.substringBefore('?')
        when {
            method.equals("GET", ignoreCase = true) && pathOnly == "/__rommulus/overlay.js" -> {
                val scriptBytes = DesktopStreamOverlayScript
                    .render(overlayConfigBuilder(controlToken))
                    .toByteArray(Charsets.UTF_8)
                writeResponse(
                    output = output,
                    statusCode = 200,
                    statusMessage = "OK",
                    contentType = "application/javascript; charset=utf-8",
                    extraHeaders = listOf("Cache-Control" to "no-store"),
                    body = scriptBytes,
                )
            }
            pathOnly.startsWith("/__rommulus/api/") -> {
                handleControlApi(output, method, pathOnly, headers, requestBodyBytes)
            }
            else -> {
                forwardHttpRequest(output, method, rawTarget, headers, requestBodyBytes)
            }
        }
    }

    private fun handleControlApi(
        output: OutputStream,
        method: String,
        pathOnly: String,
        headers: Map<String, List<String>>,
        bodyBytes: ByteArray,
    ) {
        val suppliedToken = headers["x-rommulus-token"]?.firstOrNull()
        if (suppliedToken != controlToken) {
            writeJson(output, 403, """{"ok":false,"message":"Forbidden"}""")
            return
        }
        if (pathOnly == "/__rommulus/api/display-mode" && method.equals("GET", ignoreCase = true)) {
            val current = runCatching { onQueryDisplayMode() }.getOrNull()
            if (current != null) {
                writeJson(output, 200, """{"ok":true,"fullscreen":$current}""")
            } else {
                writeJson(output, 200, """{"ok":false}""")
            }
            return
        }
        if (!method.equals("POST", ignoreCase = true)) {
            writeJson(output, 405, """{"ok":false,"message":"Method Not Allowed"}""")
            return
        }
        val body = bodyBytes.toString(Charsets.UTF_8)
        when (pathOnly) {
            "/__rommulus/api/display-mode" -> {
                val explicitFullscreen = when {
                    Regex(""""fullscreen"\s*:\s*true""").containsMatchIn(body) -> true
                    Regex(""""fullscreen"\s*:\s*false""").containsMatchIn(body) -> false
                    else -> null
                }
                val (ok, currentFullscreen) = runCatching { onDisplayModeToggle(explicitFullscreen) }
                    .getOrElse { false to (explicitFullscreen ?: true) }
                writeJson(output, 200, """{"ok":$ok,"fullscreen":$currentFullscreen}""")
            }
            "/__rommulus/api/state" -> {
                val isSave = Regex(""""action"\s*:\s*"save"""").containsMatchIn(body)
                val slot = Regex(""""slot"\s*:\s*(\d+)""").find(body)?.groupValues?.get(1)?.toIntOrNull() ?: 1
                val (ok, message) = runCatching { onSlotControl(isSave, slot) }
                    .getOrElse { false to (it.message ?: "State action failed") }
                writeJson(output, 200, """{"ok":$ok,"message":${jsonEscape(message)}}""")
            }
            "/__rommulus/api/bitrate" -> {
                val kbps = Regex(""""kbps"\s*:\s*(\d+)""").find(body)?.groupValues?.get(1)?.toIntOrNull()
                runCatching { onBitrateSelected(kbps) }
                writeJson(output, 200, """{"ok":true}""")
            }
            "/__rommulus/api/pause-shortcut" -> {
                val parsed = DesktopStreamPauseShortcutCodec.parseShortcutUpdateJson(body)
                if (parsed == null) {
                    writeJson(output, 400, """{"ok":false,"message":"Invalid shortcut payload"}""")
                } else {
                    runCatching { onPauseShortcutUpdated(parsed) }
                    writeJson(output, 200, """{"ok":true}""")
                }
            }
            "/__rommulus/api/exit" -> {
                val save = Regex(""""save"\s*:\s*true""").containsMatchIn(body)
                writeJson(output, 200, """{"ok":true}""")
                executor.execute { runCatching { onExit(save) } }
            }
            else -> writeJson(output, 404, """{"ok":false,"message":"Not Found"}""")
        }
    }

    private fun forwardHttpRequest(
        output: OutputStream,
        method: String,
        rawTarget: String,
        headers: Map<String, List<String>>,
        bodyBytes: ByteArray,
    ) {
        val targetPath = if (rawTarget.startsWith("/")) rawTarget else "/$rawTarget"
        val upstreamUrl = upstreamBaseUrl.newBuilder()
            .encodedPath(targetPath.substringBefore('?'))
            .encodedQuery(if ('?' in targetPath) targetPath.substringAfter('?') else null)
            .build()

        val pathNoQuery = targetPath.substringBefore('?')
        val reqBuilder = Request.Builder().url(upstreamUrl)
        for ((key, values) in headers) {
            // Omit accept-encoding so OkHttp negotiates gzip transparently and delivers
            // uncompressed bytes for clean HTML/JS rewriting over loopback.
            if (key in HOP_BY_HOP_HEADERS || key == "host" || key == "content-length" || key == "accept-encoding") {
                continue
            }
            for (v in values) {
                val rewritten = when (key) {
                    "origin" -> upstreamOriginHeader()
                    "referer" -> v.replace(localOrigin, upstreamOriginHeader())
                    else -> v
                }
                reqBuilder.addHeader(key, rewritten)
            }
        }

        val reqBody = if (method.equals("GET", true) || method.equals("HEAD", true)) {
            null
        } else {
            val ct = headers["content-type"]?.firstOrNull()?.toMediaTypeOrNull()
            bodyBytes.toRequestBody(ct)
        }
        reqBuilder.method(method, reqBody)

        try {
            val noRedirectClient = client.newBuilder()
                .followRedirects(false)
                .followSslRedirects(false)
                .build()
            noRedirectClient.newCall(reqBuilder.build()).execute().use { resp ->
                val rawBytes = resp.body?.bytes() ?: ByteArray(0)
                val contentType = resp.header("Content-Type").orEmpty()

                var finalBytes = rawBytes
                if (resp.isSuccessful) {
                    if (contentType.contains("text/html", ignoreCase = true)) {
                        finalBytes = injectOverlayIntoHtml(rawBytes.toString(Charsets.UTF_8))
                            .toByteArray(Charsets.UTF_8)
                    } else if (pathNoQuery.endsWith("/selkies-core.js", ignoreCase = true)) {
                        finalBytes = patchSelkiesCursorJs(rawBytes.toString(Charsets.UTF_8))
                            .toByteArray(Charsets.UTF_8)
                    } else if (contentType.contains("application/json", ignoreCase = true)) {
                        val text = rawBytes.toString(Charsets.UTF_8)
                        val rewritten = text.replace(upstreamOriginHeader(), localOrigin)
                        if (rewritten !== text) finalBytes = rewritten.toByteArray(Charsets.UTF_8)
                    }
                }

                val extraHeaders = mutableListOf<Pair<String, String>>()
                for (i in 0 until resp.headers.size) {
                    val name = resp.headers.name(i)
                    val lower = name.lowercase()
                    if (lower in STRIPPED_RESPONSE_HEADERS) continue
                    val value = if (lower == "location") {
                        resp.headers.value(i).replace(upstreamOriginHeader(), localOrigin)
                    } else {
                        resp.headers.value(i)
                    }
                    extraHeaders += name to value
                }
                if (finalBytes !== rawBytes) {
                    extraHeaders += "Cache-Control" to "no-store"
                }

                writeResponse(
                    output = output,
                    statusCode = resp.code,
                    statusMessage = resp.message.ifBlank { "OK" },
                    contentType = contentType.ifBlank { null },
                    extraHeaders = extraHeaders,
                    body = finalBytes,
                )
            }
        } catch (e: IOException) {
            writeResponse(
                output = output,
                statusCode = 502,
                statusMessage = "Bad Gateway",
                contentType = "text/plain; charset=utf-8",
                extraHeaders = emptyList(),
                body = "Upstream streaming proxy error: ${e.message}".toByteArray(Charsets.UTF_8),
            )
        }
    }

    private fun handleWebSocketTunnel(
        clientSocket: Socket,
        clientIn: BufferedInputStream,
        clientOut: OutputStream,
        method: String,
        rawTarget: String,
        httpVersion: String,
        headers: Map<String, List<String>>,
    ) {
        val upstreamSocket = openUpstreamSocket()
        activeSockets.add(upstreamSocket)
        try {
            val upOut = upstreamSocket.getOutputStream()
            val upIn = upstreamSocket.getInputStream()

            val sb = StringBuilder()
            sb.append(method).append(' ').append(rawTarget).append(' ').append(httpVersion).append("\r\n")
            sb.append("Host: ").append(upstreamHostHeader()).append("\r\n")
            for ((key, values) in headers) {
                if (key == "host") continue
                for (v in values) {
                    val rewritten = when (key) {
                        "origin" -> upstreamOriginHeader()
                        "referer" -> v.replace(localOrigin, upstreamOriginHeader())
                        else -> v
                    }
                    sb.append(key).append(": ").append(rewritten).append("\r\n")
                }
            }
            sb.append("\r\n")
            upOut.write(sb.toString().toByteArray(Charsets.ISO_8859_1))
            upOut.flush()

            // Pump client -> upstream in a background thread, upstream -> client on this thread.
            val c2u = executor.submit {
                pumpStream(clientIn, upOut)
                runCatching { upstreamSocket.shutdownOutput() }
            }
            pumpStream(upIn, clientOut)
            runCatching { clientSocket.shutdownOutput() }
            runCatching { c2u.get() }
        } finally {
            activeSockets.remove(upstreamSocket)
            runCatching { upstreamSocket.close() }
        }
    }

    private fun openUpstreamSocket(): Socket {
        val host = upstreamBaseUrl.host
        val port = upstreamBaseUrl.port
        val socket = if (upstreamBaseUrl.isHttps) {
            val ssl = client.sslSocketFactory.createSocket(host, port) as SSLSocket
            val params = ssl.sslParameters
            if (!InetAddress.getByName(host).hostAddress.equals(host)) {
                params.serverNames = listOf(SNIHostName(host))
            }
            params.endpointIdentificationAlgorithm = "HTTPS"
            ssl.sslParameters = params
            ssl.tcpNoDelay = true
            ssl.startHandshake()
            ssl
        } else {
            Socket(host, port).apply { tcpNoDelay = true }
        }
        return socket
    }

    private fun upstreamHostHeader(): String {
        val defaultPort = if (upstreamBaseUrl.isHttps) 443 else 80
        return if (upstreamBaseUrl.port == defaultPort) {
            upstreamBaseUrl.host
        } else {
            "${upstreamBaseUrl.host}:${upstreamBaseUrl.port}"
        }
    }

    private fun upstreamOriginHeader(): String = "${upstreamBaseUrl.scheme}://${upstreamHostHeader()}"

    override fun close() {
        if (!closed.compareAndSet(false, true)) return
        runCatching { serverSocket.close() }
        val snapshot = synchronized(activeSockets) { activeSockets.toList() }
        snapshot.forEach { runCatching { it.close() } }
        activeSockets.clear()
        executor.shutdownNow()
    }

    companion object {
        private val log: Logger = Logger.getLogger(DesktopStreamProxy::class.java.name)
        private const val MAX_REQUEST_BODY_BYTES = 2 * 1024 * 1024
        private val OVERLAY_TAG = """<script src="/__rommulus/overlay.js"></script>"""

        private val HOP_BY_HOP_HEADERS = setOf(
            "connection",
            "keep-alive",
            "proxy-authenticate",
            "proxy-authorization",
            "te",
            "trailer",
            "transfer-encoding",
            "upgrade",
        )

        private val STRIPPED_RESPONSE_HEADERS = HOP_BY_HOP_HEADERS + setOf(
            "content-encoding",
            "content-length",
            "content-type",
            "content-security-policy",
            "content-security-policy-report-only",
            "x-frame-options",
        )

        internal fun injectOverlayIntoHtml(html: String): String {
            if (html.contains("/__rommulus/overlay.js")) return html
            val headMatch = Regex("<head(?:\\s[^>]*)?>", RegexOption.IGNORE_CASE).find(html)
            return if (headMatch != null) {
                val idx = headMatch.range.last + 1
                html.substring(0, idx) + OVERLAY_TAG + html.substring(idx)
            } else {
                OVERLAY_TAG + html
            }
        }

        internal fun patchSelkiesCursorJs(js: String): String =
            js.replace(
                "async updateServerCursor(e){",
                "async updateServerCursor(e){if(this.cursorDiv)this.cursorDiv.style.display=`none`;if(this.element)this.element.style.setProperty(`cursor`,`none`,`important`);return;",
            )

        private fun generateToken(): String {
            val bytes = ByteArray(16)
            SecureRandom().nextBytes(bytes)
            return bytes.joinToString("") { "%02x".format(it) }
        }

        private fun jsonEscape(value: String): String = buildString(value.length + 2) {
            append('"')
            for (ch in value) {
                when (ch) {
                    '\\' -> append("\\\\")
                    '"' -> append("\\\"")
                    '\n' -> append("\\n")
                    '\r' -> append("\\r")
                    else -> append(ch)
                }
            }
            append('"')
        }

        private fun writeJson(output: OutputStream, code: Int, json: String) {
            writeResponse(
                output = output,
                statusCode = code,
                statusMessage = if (code == 200) "OK" else "Error",
                contentType = "application/json; charset=utf-8",
                extraHeaders = listOf("Cache-Control" to "no-store"),
                body = json.toByteArray(Charsets.UTF_8),
            )
        }

        private fun writeResponse(
            output: OutputStream,
            statusCode: Int,
            statusMessage: String,
            contentType: String?,
            extraHeaders: List<Pair<String, String>>,
            body: ByteArray,
        ) {
            val sb = StringBuilder()
            sb.append("HTTP/1.1 ").append(statusCode).append(' ').append(statusMessage).append("\r\n")
            if (!contentType.isNullOrBlank()) {
                sb.append("Content-Type: ").append(contentType).append("\r\n")
            }
            sb.append("Content-Length: ").append(body.size).append("\r\n")
            sb.append("Connection: close\r\n")
            for ((k, v) in extraHeaders) {
                sb.append(k).append(": ").append(v).append("\r\n")
            }
            sb.append("\r\n")
            output.write(sb.toString().toByteArray(Charsets.ISO_8859_1))
            if (body.isNotEmpty()) output.write(body)
            output.flush()
        }

        private fun readLine(input: InputStream): String? {
            val baos = ByteArrayOutputStream(128)
            while (true) {
                val b = input.read()
                if (b == -1) return if (baos.size() == 0) null else baos.toString(Charsets.ISO_8859_1)
                if (b == '\n'.code) break
                if (b != '\r'.code) baos.write(b)
            }
            return baos.toString(Charsets.ISO_8859_1)
        }

        private fun readExact(input: InputStream, count: Int): ByteArray {
            val buf = ByteArray(count)
            var offset = 0
            while (offset < count) {
                val read = input.read(buf, offset, count - offset)
                if (read == -1) break
                offset += read
            }
            return if (offset == count) buf else buf.copyOf(offset)
        }

        private fun pumpStream(input: InputStream, output: OutputStream) {
            val buf = ByteArray(64 * 1024)
            try {
                while (true) {
                    val n = input.read(buf)
                    if (n <= 0) break
                    output.write(buf, 0, n)
                    output.flush()
                }
            } catch (_: IOException) {
                // Tunnel closed.
            }
        }
    }
}
