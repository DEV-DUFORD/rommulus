package com.romm.androidtv.streaming

import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class StreamMultiplayerRoomTest {

    @Test
    fun `parses single integer, array, and null slots from romm-broker state_update`() {
        val json = """
            [
                {"publicId":"host1","username":"Alice","permission":"controller","online":true,"slot":[1,2]},
                {"publicId":"guest1","username":"Bob","permission":"participant","online":true,"slot":3},
                {"publicId":"guest2","username":"Cara","permission":"participant","online":true,"slot":null},
                {"publicId":"spectator","username":"Dave","permission":"readonly","online":true,"slot":4},
                {"publicId":"offline","username":"Eve","permission":"participant","online":false,"slot":[4]}
            ]
        """.trimIndent()

        val participants = parseStreamRoomParticipants(json)

        assertThat(participants).containsExactly(
            StreamRoomParticipant("host1", "Alice", "controller", online = true, slots = listOf(1, 2)),
            StreamRoomParticipant("guest1", "Bob", "participant", online = true, slots = listOf(3)),
            StreamRoomParticipant("guest2", "Cara", "participant", online = true, slots = emptyList()),
        )
        assertThat(findPortHolder(participants, 1)?.publicId).isEqualTo("host1")
        assertThat(findPortHolder(participants, 2)?.publicId).isEqualTo("host1")
        assertThat(findPortHolder(participants, 3)?.publicId).isEqualTo("guest1")
        assertThat(findPortHolder(participants, 4)).isNull()
        assertThat(participants.filter { it.isWaiting }.map { it.username }).containsExactly("Cara")
    }

    @Test
    fun `normalizes unsorted, duplicate, and invalid slot array elements`() {
        val json = """
            [
                {"publicId":"host1","username":"","permission":"controller","online":true,"slot":[4,2,2,0,5,1.5,"3",null]},
                {"publicId":"guest1","username":"BadSingle","permission":"participant","online":true,"slot":9}
            ]
        """.trimIndent()

        val participants = parseStreamRoomParticipants(json)

        assertThat(participants).containsExactly(
            StreamRoomParticipant("host1", "Player", "controller", online = true, slots = listOf(2, 4)),
            StreamRoomParticipant("guest1", "BadSingle", "participant", online = true, slots = emptyList()),
        )
    }

    @Test
    fun `formats multi-slot badges clearly for assign port menu`() {
        assertThat(formatParticipantSlotBadge(emptyList(), currentPort = 2)).isEmpty()
        assertThat(formatParticipantSlotBadge(listOf(2), currentPort = 2)).isEmpty()
        assertThat(formatParticipantSlotBadge(listOf(1), currentPort = 2)).isEqualTo(" • Port 1")
        assertThat(formatParticipantSlotBadge(listOf(1, 2), currentPort = 2)).isEqualTo(" • Ports 1, 2")
        assertThat(formatParticipantSlotBadge(listOf(1, 2), currentPort = 3)).isEqualTo(" • Ports 1, 2")
    }

    @Test
    fun `unassign uses release_slot for multi-slot holder and assign_slot null for single-slot holder`() {
        val multiSlotHost = StreamRoomParticipant("host1", "Alice", "controller", online = true, slots = listOf(1, 2))
        val singleSlotGuest = StreamRoomParticipant("guest1", "Bob", "participant", online = true, slots = listOf(3))

        assertThat(buildUnassignPortJs(multiSlotHost, 2))
            .isEqualTo("window.__rommReleaseSlot && window.__rommReleaseSlot(2);")
        assertThat(buildUnassignPortJs(singleSlotGuest, 3))
            .isEqualTo("""window.__rommAssignSlot && window.__rommAssignSlot("guest1", null);""")
    }

    @Test
    fun `host local controller shortcut assigns only missing ports up to four`() {
        val hostHoldingPort1 = StreamRoomParticipant("host1", "Alice", "controller", online = true, slots = listOf(1))
        val (missing, script) = buildAssignHostLocalPortsJs(hostHoldingPort1, controllerCount = 3)

        assertThat(missing).containsExactly(2, 3)
        assertThat(script).isEqualTo(
            """
            window.__rommAssignSlot && window.__rommAssignSlot("host1", 2);
            window.__rommAssignSlot && window.__rommAssignSlot("host1", 3);
            """.trimIndent(),
        )

        val hostHoldingAll = StreamRoomParticipant("host1", "Alice", "controller", online = true, slots = listOf(1, 2))
        val (noneMissing, emptyScript) = buildAssignHostLocalPortsJs(hostHoldingAll, controllerCount = 2)
        assertThat(noneMissing).isEmpty()
        assertThat(emptyScript).isEmpty()
    }

    @Test
    fun `room hook script exposes both assign_slot and release_slot actions`() {
        assertThat(MULTIPLAYER_ROOM_HOOK_JS).contains("window.__rommAssignSlot")
        assertThat(MULTIPLAYER_ROOM_HOOK_JS).contains("action: 'assign_slot'")
        assertThat(MULTIPLAYER_ROOM_HOOK_JS).contains("window.__rommReleaseSlot")
        assertThat(MULTIPLAYER_ROOM_HOOK_JS).contains("action: 'release_slot'")
    }

    @Test
    fun `excludes Android TV virtual helpers and remotes from local gamepad count`() {
        assertThat(isExcludedLocalGamepad(isVirtual = false, name = "virtual-search")).isTrue()
        assertThat(isExcludedLocalGamepad(isVirtual = false, name = "virtual-remote")).isTrue()
        assertThat(isExcludedLocalGamepad(isVirtual = true, name = "Virtual")).isTrue()
        assertThat(isExcludedLocalGamepad(isVirtual = false, name = "SHIELD Remote")).isTrue()
        assertThat(isExcludedLocalGamepad(isVirtual = false, name = "Xbox Wireless Controller")).isFalse()
    }
}
