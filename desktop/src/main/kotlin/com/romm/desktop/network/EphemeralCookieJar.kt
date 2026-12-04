package com.romm.desktop.network

import okhttp3.Cookie
import okhttp3.CookieJar
import okhttp3.HttpUrl

/**
 * Process-local cookies used to complete RomM's login and client-token exchange.
 * Durable authentication remains in the platform keyring; session cookies are
 * discarded when the desktop process exits.
 */
internal class EphemeralCookieJar(
    private val hasBearerToken: () -> Boolean = { false },
) : CookieJar {
    private val lock = Any()
    private val cookies = mutableListOf<Cookie>()

    override fun saveFromResponse(url: HttpUrl, cookies: List<Cookie>) {
        synchronized(lock) {
            val now = System.currentTimeMillis()
            cookies.forEach { cookie ->
                this.cookies.removeAll {
                    it.name == cookie.name && it.domain == cookie.domain && it.path == cookie.path
                }
                if (cookie.expiresAt > now) {
                    this.cookies += cookie
                }
            }
        }
    }

    override fun loadForRequest(url: HttpUrl): List<Cookie> {
        // Omit session cookies whenever a Bearer token is available so RomM 5.x's
        // CSRFMiddleware does not reject Bearer-authenticated POSTs with 403.
        if (hasBearerToken()) return emptyList()
        return synchronized(lock) {
            val now = System.currentTimeMillis()
            cookies.removeAll { it.expiresAt <= now }
            cookies.filter { it.matches(url) }
        }
    }
}
