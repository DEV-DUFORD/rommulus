package com.romm.androidtv.streaming

import com.squareup.moshi.JsonReader
import okio.Buffer

/**
 * Injected at document start into Webstation's top-level multiplayer room page before
 * Webstation's module initializes its `ws/room` collaboration socket.
 *
 * Captures the live room socket (Worker or direct WebSocket) to observe `state_update`
 * participant lists (`window.RommMultiplayerBridge.onRoomState(...)`) and lets the host
 * assign (`window.__rommAssignSlot(publicId, slot)`) or release a single port
 * (`window.__rommReleaseSlot(slot)`) directly from the native TV/phone Pause Menu without
 * needing drag-and-drop.
 */
internal val MULTIPLAYER_ROOM_HOOK_JS = """
    (function() {
        if (window !== window.top || window.__rommRoomHookInstalled) return;
        window.__rommRoomHookInstalled = true;
        window.__rommRoomSocket = null;
        window.__rommRoomViewers = [];

        function handleRoomJson(raw) {
            if (typeof raw !== 'string') return;
            try {
                var d = JSON.parse(raw);
                if (d && d.type === 'state_update' && Array.isArray(d.viewers)) {
                    window.__rommRoomViewers = d.viewers;
                    if (window.RommMultiplayerBridge && typeof window.RommMultiplayerBridge.onRoomState === 'function') {
                        window.RommMultiplayerBridge.onRoomState(JSON.stringify(d.viewers));
                    }
                }
            } catch (e) {}
        }

        function sendRoomPayload(payload) {
            var sock = window.__rommRoomSocket;
            if (!sock || !sock.target) return false;
            try {
                if (sock.kind === 'worker') {
                    sock.target.postMessage({ type: 'send', data: payload });
                    return true;
                }
                if (sock.kind === 'ws' && sock.target.readyState === 1) {
                    sock.target.send(payload);
                    return true;
                }
            } catch (e) {}
            return false;
        }

        if (typeof Worker !== 'undefined' && Worker.prototype && Worker.prototype.postMessage) {
            var origWorkerPost = Worker.prototype.postMessage;
            Worker.prototype.postMessage = function(msg) {
                try {
                    if (msg && msg.type === 'open' && typeof msg.url === 'string' && msg.url.indexOf('/ws/room') !== -1) {
                        if (!this.__rommHooked) {
                            this.__rommHooked = true;
                            window.__rommRoomSocket = { kind: 'worker', target: this };
                            this.addEventListener('message', function(ev) {
                                var payload = ev && ev.data;
                                if (payload && payload.type === 'message' && typeof payload.data === 'string') {
                                    handleRoomJson(payload.data);
                                }
                            });
                        }
                    }
                } catch (e) {}
                return origWorkerPost.apply(this, arguments);
            };
        }

        if (typeof WebSocket !== 'undefined') {
            var OrigWS = window.WebSocket;
            function WrappedWS(url, protocols) {
                var ws = arguments.length > 1 ? new OrigWS(url, protocols) : new OrigWS(url);
                try {
                    if (String(url).indexOf('/ws/room') !== -1) {
                        window.__rommRoomSocket = { kind: 'ws', target: ws };
                        ws.addEventListener('message', function(ev) {
                            if (ev && typeof ev.data === 'string') {
                                handleRoomJson(ev.data);
                            }
                        });
                    }
                } catch (e) {}
                return ws;
            }
            WrappedWS.prototype = OrigWS.prototype;
            WrappedWS.CONNECTING = OrigWS.CONNECTING;
            WrappedWS.OPEN = OrigWS.OPEN;
            WrappedWS.CLOSING = OrigWS.CLOSING;
            WrappedWS.CLOSED = OrigWS.CLOSED;
            window.WebSocket = WrappedWS;
        }

        window.__rommAssignSlot = function(viewerPublicId, slot) {
            if (!viewerPublicId) return false;
            var payload = JSON.stringify({
                action: 'assign_slot',
                viewer_public_id: String(viewerPublicId),
                slot: (slot === null || slot === undefined) ? null : Number(slot)
            });
            return sendRoomPayload(payload);
        };

        window.__rommReleaseSlot = function(slot) {
            var n = Number(slot);
            if (!isFinite(n) || Math.floor(n) !== n || n < 1 || n > 4) return false;
            var payload = JSON.stringify({
                action: 'release_slot',
                slot: n
            });
            return sendRoomPayload(payload);
        };
    })();
""".trimIndent()

/**
 * Online, input-eligible room participant reported by romm-broker `state_update` frames.
 *
 * Since romm-broker 0.16.0 (PR #134), a seat can hold zero (`null`), one (an int `1..4`),
 * or several gamepad slots (an int array in slot order, e.g. `[1, 2]`). All forms normalize
 * into sorted, deduplicated [slots].
 */
internal data class StreamRoomParticipant(
    val publicId: String,
    val username: String,
    val permission: String,
    val online: Boolean,
    val slots: List<Int>,
) {
    val isHost: Boolean get() = permission == "controller"
    val isWaiting: Boolean get() = slots.isEmpty()
    fun holdsPort(port: Int): Boolean = port in slots
}

internal fun parseStreamRoomParticipants(json: String): List<StreamRoomParticipant> {
    if (json.isBlank()) return emptyList()
    return runCatching {
        val reader = JsonReader.of(Buffer().writeUtf8(json))
        if (reader.peek() != JsonReader.Token.BEGIN_ARRAY) return emptyList()
        buildList {
            reader.beginArray()
            while (reader.hasNext()) {
                if (reader.peek() != JsonReader.Token.BEGIN_OBJECT) {
                    reader.skipValue()
                    continue
                }
                var publicId = ""
                var username = ""
                var permission = "participant"
                var online = false
                var slots: List<Int> = emptyList()

                reader.beginObject()
                while (reader.hasNext()) {
                    when (reader.nextName()) {
                        "publicId" -> publicId = readStringOrEmpty(reader).trim()
                        "username" -> username = readStringOrEmpty(reader)
                        "permission" -> permission = readStringOrEmpty(reader).ifBlank { "participant" }
                        "online" -> online = if (reader.peek() == JsonReader.Token.BOOLEAN) {
                            reader.nextBoolean()
                        } else {
                            reader.skipValue()
                            false
                        }
                        "slot" -> slots = readSlots(reader)
                        else -> reader.skipValue()
                    }
                }
                reader.endObject()

                if (publicId.isEmpty() || !online || permission == "readonly") continue
                add(
                    StreamRoomParticipant(
                        publicId = publicId,
                        username = username.ifBlank { "Player" },
                        permission = permission,
                        online = online,
                        slots = slots,
                    ),
                )
            }
            reader.endArray()
        }
    }.getOrDefault(emptyList())
}

private fun readStringOrEmpty(reader: JsonReader): String = when (reader.peek()) {
    JsonReader.Token.STRING -> reader.nextString()
    JsonReader.Token.NULL -> {
        reader.nextNull<Unit>()
        ""
    }
    else -> {
        reader.skipValue()
        ""
    }
}

private fun readSlots(reader: JsonReader): List<Int> = when (reader.peek()) {
    JsonReader.Token.NULL -> {
        reader.nextNull<Unit>()
        emptyList()
    }
    JsonReader.Token.NUMBER -> listOfNotNull(readPortNumber(reader))
    JsonReader.Token.BEGIN_ARRAY -> {
        val out = mutableListOf<Int>()
        reader.beginArray()
        while (reader.hasNext()) {
            if (reader.peek() == JsonReader.Token.NUMBER) {
                readPortNumber(reader)?.let(out::add)
            } else {
                reader.skipValue()
            }
        }
        reader.endArray()
        out.distinct().sorted()
    }
    else -> {
        reader.skipValue()
        emptyList()
    }
}

private fun readPortNumber(reader: JsonReader): Int? =
    reader.nextString().toIntOrNull()?.takeIf { it in 1..4 }

internal fun findPortHolder(
    participants: List<StreamRoomParticipant>,
    port: Int,
): StreamRoomParticipant? = participants.firstOrNull { it.holdsPort(port) }

internal fun formatParticipantSlotBadge(slots: List<Int>, currentPort: Int): String = when {
    slots.isEmpty() || slots == listOf(currentPort) -> ""
    slots.size == 1 -> " • Port ${slots[0]}"
    else -> " • Ports ${slots.joinToString(", ")}"
}

internal fun buildAssignSlotJs(publicId: String, port: Int): String =
    "window.__rommAssignSlot && window.__rommAssignSlot(${jsQuote(publicId)}, $port);"

/**
 * Builds the JS command to free a single [port] from [holder].
 *
 * Uses `release_slot` when [holder] holds multiple slots (romm-broker >= 0.16.0) so their
 * other slots remain assigned, and falls back to `assign_slot(..., null)` when [holder]
 * holds only this single slot so older romm-broker (< 0.16.0) servers still unassign cleanly.
 */
internal fun buildUnassignPortJs(holder: StreamRoomParticipant, port: Int): String =
    if (holder.slots.size > 1) {
        "window.__rommReleaseSlot && window.__rommReleaseSlot($port);"
    } else {
        "window.__rommAssignSlot && window.__rommAssignSlot(${jsQuote(holder.publicId)}, null);"
    }

/**
 * Computes which ports in `1..controllerCount` (capped at 4) are missing on [host] and
 * builds the JS calls to assign them in ascending slot order.
 */
internal fun buildAssignHostLocalPortsJs(
    host: StreamRoomParticipant,
    controllerCount: Int,
): Pair<List<Int>, String> {
    val count = controllerCount.coerceIn(1, 4)
    val missing = (1..count).filter { !host.holdsPort(it) }
    val script = missing.joinToString("\n") { port -> buildAssignSlotJs(host.publicId, port) }
    return missing to script
}

/**
 * Returns true if an Android [android.view.InputDevice] is a real physical gamepad rather than a
 * virtual system helper (e.g. Android TV's `virtual-search` / `virtual-remote` uinput devices,
 * which have `isVirtual == false` and advertise `SOURCE_GAMEPAD` via `Generic.kl`) or a TV remote.
 */
internal fun isExcludedLocalGamepad(
    isVirtual: Boolean,
    name: String?,
): Boolean {
    if (isVirtual) return true
    if (name?.startsWith("virtual-", ignoreCase = true) == true) return true
    if (com.romm.androidtv.controller.router.isLikelyTvRemoteName(name)) return true
    return false
}

private fun jsQuote(value: String): String = buildString(value.length + 2) {
    append('"')
    for (ch in value) {
        when (ch) {
            '\\' -> append("\\\\")
            '"' -> append("\\\"")
            '\n' -> append("\\n")
            '\r' -> append("\\r")
            '\t' -> append("\\t")
            '<' -> append("\\u003c")
            '>' -> append("\\u003e")
            else -> append(ch)
        }
    }
    append('"')
}
