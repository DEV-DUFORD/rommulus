package com.romm.androidtv.library.ui

import com.romm.androidtv.controller.config.CoreControllerProfiles
import com.romm.androidtv.romm.StagingOutcome
import com.romm.androidtv.romm.StagingOutcomeMessage
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class LocalizedMessagesTest {
    private val names = com.romm.androidtv.R.string::class.java.fields.associate { it.getInt(null) to it.name }
    private val english = strings("values")
    private val german = strings("values-de")

    private fun strings(folder: String): Map<String, String> {
        val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder()
            .parse(File("src/main/res/$folder/strings.xml")).getElementsByTagName("string")
        return (0 until nodes.length).associate {
            nodes.item(it).attributes.getNamedItem("name").nodeValue to nodes.item(it).textContent.replace("\\'", "'")
        }
    }

    private fun resolve(message: String, table: Map<String, String>) = resolveMessage(message) { id, arguments ->
        table.getValue(names.getValue(id)).let { if (arguments.isEmpty()) it else it.format(*arguments.toTypedArray()) }
    }

    @Test
    fun `dynamic messages are translated including their arguments`() {
        assertThat(resolve("A (Primary) mapped to D-Pad Up", german)).isEqualTo("A (Erste) belegt mit Steuerkreuz hoch")
        assertThat(resolve("Hold L3 + R3", german)).isEqualTo("L3 + R3 gleichzeitig halten")
        assertThat(resolve("B secondary mapping cleared", german)).isEqualTo("B: zweite Belegung gelöscht")
        assertThat(resolve(StagingOutcomeMessage.toUserMessage(StagingOutcome.NetworkError("server error")), german))
            .isEqualTo("Serverfehler")
        assertThat(resolve("Relaunch failed: Network error", german)).isEqualTo("Neustart fehlgeschlagen: Netzwerkfehler")
    }

    @Test
    fun `english output is unchanged`() {
        val samples = presenterMessageResources.keys +
            presenterMessageTemplates.map { (template, _) -> template.replace("{1}", "xx").replace("{2}", "yy") } +
            CoreControllerProfiles.all.flatMap { it.controls }.map { it.label }
        samples.forEach { assertThat(resolve(it, english)).isEqualTo(it) }
    }

    @Test
    fun `unknown server text is shown as is`() {
        assertThat(resolve("Something only the server knows", german)).isEqualTo("Something only the server knows")
    }

    @Test
    fun `german covers every translatable string`() {
        val untranslatable = setOf("app_name", "onboarding_logo_description", "onboarding_server_placeholder")
        assertThat(german.keys).isEqualTo(english.keys - untranslatable)
    }
}
