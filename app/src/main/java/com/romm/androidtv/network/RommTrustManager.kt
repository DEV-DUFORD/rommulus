package com.romm.androidtv.network

import java.io.ByteArrayInputStream
import java.net.HttpURLConnection
import java.net.URL
import java.security.KeyStore
import java.security.cert.CertPathBuilder
import java.security.cert.CertStore
import java.security.cert.CertificateException
import java.security.cert.CertificateFactory
import java.security.cert.CollectionCertStoreParameters
import java.security.cert.PKIXBuilderParameters
import java.security.cert.TrustAnchor
import java.security.cert.X509CertSelector
import java.security.cert.X509Certificate
import javax.net.ssl.TrustManagerFactory
import javax.net.ssl.X509TrustManager

/**
 * Result of reading Android's `AndroidCAStore` dynamically.
 * [userCertificates] holds certificates explicitly installed by the device owner (`user:*`),
 * while [allCertificates] holds both system and user entries.
 */
data class DeviceCaCertificates(
    val allCertificates: List<X509Certificate>,
    val userCertificates: List<X509Certificate>,
)

/**
 * Composite [X509TrustManager] that fixes custom and user-installed HTTPS CA certificate
 * failures while preserving strict X.509 validation (never blindly trusts unknown certs):
 *
 * 1. Fast path: delegates to the platform default [X509TrustManager] (honors Android's
 *    `network_security_config.xml` system + user CAs).
 * 2. Dynamic `AndroidCAStore` + app-imported [CustomCertificateStore]: reloads user-installed
 *    CA certificates dynamically (so CAs installed after app start or missed by platform caches
 *    are recognized immediately) and supports exact-match pinned/self-signed leaf certificates
 *    explicitly installed in Android's user store or imported in RomMulus Settings (while still
 *    enforcing certificate validity dates).
 * 3. Bounded AIA (`id-ad-caIssuers`) intermediate certificate resolution: matches Chrome on
 *    Android when a self-hosted reverse proxy serves only the leaf certificate and omits its
 *    intermediate CA. Fetched intermediates are NEVER added as trust anchors — they are only
 *    supplied as untrusted intermediates for PKIX chain building to an already-trusted root CA.
 */
class RommTrustManager(
    private val platformTrustManager: X509TrustManager = defaultPlatformTrustManager(),
    private val customCertsProvider: () -> List<X509Certificate> = { emptyList() },
    private val deviceCaLoader: () -> DeviceCaCertificates = ::loadAndroidCaStore,
    private val aiaFetcher: (String) -> List<X509Certificate> = ::fetchAiaCertificates,
) : X509TrustManager {

    override fun checkClientTrusted(chain: Array<X509Certificate>, authType: String) {
        platformTrustManager.checkClientTrusted(chain, authType)
    }

    override fun checkServerTrusted(chain: Array<X509Certificate>, authType: String) {
        if (chain.isEmpty()) {
            throw CertificateException("Empty server certificate chain")
        }

        // 1. Fast path: platform default trust manager (system + network_security_config user CAs).
        val platformError: CertificateException = try {
            platformTrustManager.checkServerTrusted(chain, authType)
            return
        } catch (e: CertificateException) {
            e
        }

        val customCerts = runCatching { customCertsProvider() }.getOrDefault(emptyList())
        val deviceCerts = runCatching { deviceCaLoader() }
            .getOrDefault(DeviceCaCertificates(emptyList(), emptyList()))

        // 2. Exact match against explicitly user-installed or app-imported leaf certificates
        //    (covers self-signed leaf certs that lack BasicConstraints CA=TRUE).
        val leaf = chain[0]
        val explicitUserCerts = customCerts + deviceCerts.userCertificates
        if (explicitUserCerts.isNotEmpty() && matchesExactCertificate(leaf, explicitUserCerts)) {
            leaf.checkValidity()
            return
        }

        // 3. PKIX chain verification against combined trusted anchors
        //    (platform issuers + dynamically loaded AndroidCAStore + app-imported custom CAs).
        val anchors = buildTrustAnchors(
            platformTrustManager.acceptedIssuers.toList(),
            deviceCerts.allCertificates,
            customCerts,
        )
        val initialIntermediates = chain.toList() + customCerts
        if (anchors.isNotEmpty() && verifyPkixChain(leaf, initialIntermediates, anchors)) {
            return
        }

        // 4. Bounded AIA intermediate CA fetch (Chrome parity for servers missing intermediates).
        //    Fetched intermediates are NEVER added to `anchors`; they only assist chain building.
        if (anchors.isNotEmpty()) {
            val fetched = resolveAiaIntermediates(chain.toList(), aiaFetcher)
            if (fetched.isNotEmpty() &&
                verifyPkixChain(leaf, initialIntermediates + fetched, anchors)
            ) {
                return
            }
        }

        throw platformError
    }

    /**
     * Checks whether a single leaf [certificate] (e.g. from WebView's `SslError`) is trusted
     * by our dynamic user/custom certificate stores. Never weakens trust for unknown certs.
     */
    fun isCertificateTrusted(certificate: X509Certificate): Boolean =
        try {
            checkServerTrusted(arrayOf(certificate), "RSA")
            true
        } catch (_: Exception) {
            false
        }

    override fun getAcceptedIssuers(): Array<X509Certificate> {
        val custom = runCatching { customCertsProvider() }.getOrDefault(emptyList())
        return (platformTrustManager.acceptedIssuers.toList() + custom).toTypedArray()
    }

    companion object {
        private const val AIA_EXTENSION_OID = "1.3.6.1.5.5.7.1.1"
        private const val MAX_AIA_HOPS = 2
        private const val MAX_AIA_CERT_BYTES = 16 * 1024
        private const val AIA_TIMEOUT_MS = 3_000

        /** OID 1.3.6.1.5.5.7.48.2 (`id-ad-caIssuers`) encoded as DER OID value bytes. */
        private val CA_ISSUERS_OID_BYTES = byteArrayOf(
            0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x02,
        )

        fun defaultPlatformTrustManager(): X509TrustManager {
            val factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm())
            factory.init(null as KeyStore?)
            return factory.trustManagers.filterIsInstance<X509TrustManager>().firstOrNull()
                ?: error("No default X509TrustManager available")
        }

        internal fun loadAndroidCaStore(): DeviceCaCertificates {
            return try {
                val ks = KeyStore.getInstance("AndroidCAStore")
                ks.load(null)
                val all = mutableListOf<X509Certificate>()
                val user = mutableListOf<X509Certificate>()
                val aliases = ks.aliases()
                while (aliases.hasMoreElements()) {
                    val alias = aliases.nextElement()
                    val cert = ks.getCertificate(alias) as? X509Certificate ?: continue
                    all.add(cert)
                    if (alias.startsWith("user:")) {
                        user.add(cert)
                    }
                }
                DeviceCaCertificates(allCertificates = all, userCertificates = user)
            } catch (_: Exception) {
                DeviceCaCertificates(emptyList(), emptyList())
            }
        }

        internal fun matchesExactCertificate(
            leaf: X509Certificate,
            candidates: List<X509Certificate>,
        ): Boolean {
            val leafEncoded = runCatching { leaf.encoded }.getOrNull() ?: return false
            return candidates.any { candidate ->
                runCatching { candidate.encoded.contentEquals(leafEncoded) }.getOrDefault(false)
            }
        }

        internal fun buildTrustAnchors(
            vararg groups: List<X509Certificate>,
        ): Set<TrustAnchor> {
            val seen = HashSet<String>()
            val anchors = LinkedHashSet<TrustAnchor>()
            for (group in groups) {
                for (cert in group) {
                    val key = runCatching { CustomCertificateStore.sha256Hex(cert.encoded) }
                        .getOrNull() ?: continue
                    if (seen.add(key)) {
                        anchors.add(TrustAnchor(cert, null))
                    }
                }
            }
            return anchors
        }

        internal fun verifyPkixChain(
            leaf: X509Certificate,
            intermediates: List<X509Certificate>,
            anchors: Set<TrustAnchor>,
        ): Boolean {
            return try {
                val selector = X509CertSelector().apply { certificate = leaf }
                val params = PKIXBuilderParameters(anchors, selector).apply {
                    isRevocationEnabled = false
                    addCertStore(
                        CertStore.getInstance(
                            "Collection",
                            CollectionCertStoreParameters(intermediates),
                        ),
                    )
                }
                CertPathBuilder.getInstance("PKIX").build(params)
                true
            } catch (_: Exception) {
                false
            }
        }

        internal fun resolveAiaIntermediates(
            initialChain: List<X509Certificate>,
            fetcher: (String) -> List<X509Certificate>,
        ): List<X509Certificate> {
            val fetched = mutableListOf<X509Certificate>()
            val visitedUrls = HashSet<String>()
            var frontier = initialChain
            repeat(MAX_AIA_HOPS) {
                val next = mutableListOf<X509Certificate>()
                for (cert in frontier) {
                    for (url in extractCaIssuersUrls(cert)) {
                        if (!visitedUrls.add(url)) continue
                        val certs = runCatching { fetcher(url) }.getOrDefault(emptyList())
                        for (c in certs) {
                            fetched.add(c)
                            next.add(c)
                        }
                    }
                }
                if (next.isEmpty()) return fetched
                frontier = next
            }
            return fetched
        }

        /**
         * Parses HTTP/HTTPS `id-ad-caIssuers` URLs from a certificate's X.509 AIA extension
         * (`1.3.6.1.5.5.7.1.1`) using minimal DER decoding (no BouncyCastle dependency).
         */
        internal fun extractCaIssuersUrls(cert: X509Certificate): List<String> {
            val extValue = cert.getExtensionValue(AIA_EXTENSION_OID) ?: return emptyList()
            val innerOctets = unwrapDerTag(extValue, 0x04) ?: return emptyList()
            val seqContent = unwrapDerTag(innerOctets, 0x30) ?: return emptyList()

            val urls = mutableListOf<String>()
            var offset = 0
            while (offset < seqContent.size) {
                val item = readDerElement(seqContent, offset) ?: break
                offset = item.nextOffset
                if (item.tag != 0x30) continue // AccessDescription SEQUENCE

                val oidElem = readDerElement(item.value, 0) ?: continue
                if (oidElem.tag != 0x06 || !oidElem.value.contentEquals(CA_ISSUERS_OID_BYTES)) {
                    continue
                }
                val locElem = readDerElement(item.value, oidElem.nextOffset) ?: continue
                // GeneralName uniformResourceIdentifier is context-specific primitive [6] = 0x86
                if (locElem.tag == 0x86) {
                    val uri = String(locElem.value, Charsets.US_ASCII).trim()
                    if (uri.startsWith("http://", ignoreCase = true) ||
                        uri.startsWith("https://", ignoreCase = true)
                    ) {
                        urls.add(uri)
                    }
                }
            }
            return urls
        }

        internal fun fetchAiaCertificates(urlString: String): List<X509Certificate> {
            val conn = (URL(urlString).openConnection() as? HttpURLConnection) ?: return emptyList()
            return try {
                conn.connectTimeout = AIA_TIMEOUT_MS
                conn.readTimeout = AIA_TIMEOUT_MS
                conn.instanceFollowRedirects = true
                conn.requestMethod = "GET"
                if (conn.responseCode !in 200..299) return emptyList()
                val bytes = conn.inputStream.use { input ->
                    val buf = java.io.ByteArrayOutputStream()
                    val chunk = ByteArray(4096)
                    var total = 0
                    while (true) {
                        val n = input.read(chunk)
                        if (n <= 0) break
                        total += n
                        if (total > MAX_AIA_CERT_BYTES) return emptyList()
                        buf.write(chunk, 0, n)
                    }
                    buf.toByteArray()
                }
                CertificateFactory.getInstance("X.509")
                    .generateCertificates(ByteArrayInputStream(bytes))
                    .filterIsInstance<X509Certificate>()
            } catch (_: Exception) {
                emptyList()
            } finally {
                conn.disconnect()
            }
        }

        private data class DerElement(val tag: Int, val value: ByteArray, val nextOffset: Int)

        private fun unwrapDerTag(bytes: ByteArray, expectedTag: Int): ByteArray? {
            val elem = readDerElement(bytes, 0) ?: return null
            return if (elem.tag == expectedTag) elem.value else null
        }

        private fun readDerElement(bytes: ByteArray, start: Int): DerElement? {
            if (start >= bytes.size) return null
            val tag = bytes[start].toInt() and 0xFF
            var pos = start + 1
            if (pos >= bytes.size) return null
            val firstLen = bytes[pos++].toInt() and 0xFF
            val length: Int = if (firstLen < 0x80) {
                firstLen
            } else {
                val numBytes = firstLen and 0x7F
                if (numBytes == 0 || numBytes > 4 || pos + numBytes > bytes.size) return null
                var acc = 0
                repeat(numBytes) {
                    acc = (acc shl 8) or (bytes[pos++].toInt() and 0xFF)
                }
                acc
            }
            if (length < 0 || pos + length > bytes.size) return null
            return DerElement(
                tag = tag,
                value = bytes.copyOfRange(pos, pos + length),
                nextOffset = pos + length,
            )
        }
    }
}
