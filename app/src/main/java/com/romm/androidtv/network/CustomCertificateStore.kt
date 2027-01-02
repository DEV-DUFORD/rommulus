package com.romm.androidtv.network

import java.io.ByteArrayInputStream
import java.io.File
import java.io.FileOutputStream
import java.security.MessageDigest
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.util.concurrent.atomic.AtomicLong

/**
 * Metadata for one user-imported X.509 certificate stored in [CustomCertificateStore].
 */
data class ImportedCertificate(
    val fingerprintSha256: String,
    val subjectName: String,
    val issuerName: String,
    val notAfterEpochMs: Long,
    val certificate: X509Certificate,
)

/**
 * App-private durable store for user-imported HTTPS CA or self-signed server certificates
 * (PEM or DER `.crt`/`.cer`/`.pem`/`.der`, including multi-certificate PEM bundles).
 *
 * Pure JVM (`java.io` + `java.security.cert`) so it can be unit tested without Android
 * framework dependencies. Files are named solely by their SHA-256 hex digest, making
 * duplicate imports idempotent and path traversal structurally impossible.
 */
class CustomCertificateStore(private val directory: File) {

    private val lock = Any()
    private val versionCounter = AtomicLong(0L)
    @Volatile
    private var cachedVersion: Long = -1L
    @Volatile
    private var cachedCerts: List<ImportedCertificate> = emptyList()

    /** Monotonically increasing revision bumped on every import or removal. */
    val version: Long get() = versionCounter.get()

    /**
     * Parses and persists one or more X.509 certificates from PEM or DER [bytes].
     * Rejects empty, oversized, or non-X.509 inputs without mutating stored files.
     */
    fun importCertificates(bytes: ByteArray): Result<List<ImportedCertificate>> = runCatching {
        require(bytes.isNotEmpty()) { "Certificate file is empty" }
        require(bytes.size <= MAX_IMPORT_BYTES) {
            "Certificate file exceeds maximum size (${MAX_IMPORT_BYTES / 1024} KiB)"
        }
        val factory = CertificateFactory.getInstance("X.509")
        val parsed = factory.generateCertificates(ByteArrayInputStream(bytes))
            .filterIsInstance<X509Certificate>()
        require(parsed.isNotEmpty()) { "No valid X.509 certificates found in file" }

        synchronized(lock) {
            directory.mkdirs()
            val imported = parsed.map { cert ->
                val encoded = cert.encoded
                val fp = sha256Hex(encoded)
                val target = File(directory, "$fp.der")
                val tmp = File(directory, "$fp.der.tmp")
                FileOutputStream(tmp).use { out ->
                    out.write(encoded)
                    out.flush()
                    runCatching { out.fd.sync() }
                }
                if (!tmp.renameTo(target)) {
                    target.writeBytes(encoded)
                    tmp.delete()
                }
                toImportedCertificate(fp, cert)
            }
            versionCounter.incrementAndGet()
            reloadLocked()
            imported
        }
    }

    /** Removes a previously imported certificate by its SHA-256 fingerprint. */
    fun removeCertificate(fingerprintSha256: String): Boolean {
        val clean = fingerprintSha256.lowercase()
        if (!SHA256_HEX_REGEX.matches(clean)) return false
        synchronized(lock) {
            val file = File(directory, "$clean.der")
            val deleted = file.isFile && file.delete()
            if (deleted) {
                versionCounter.incrementAndGet()
                reloadLocked()
            }
            return deleted
        }
    }

    /** Returns all currently stored custom certificates sorted by display name. */
    fun listCertificates(): List<ImportedCertificate> {
        val currentVersion = versionCounter.get()
        if (cachedVersion == currentVersion) {
            return cachedCerts
        }
        synchronized(lock) {
            return reloadLocked()
        }
    }

    /** Returns the raw [X509Certificate] list for TLS trust validation. */
    fun allX509Certificates(): List<X509Certificate> = listCertificates().map { it.certificate }

    private fun reloadLocked(): List<ImportedCertificate> {
        val factory = CertificateFactory.getInstance("X.509")
        val files = directory.takeIf { it.isDirectory }
            ?.listFiles { f -> f.isFile && f.extension == "der" }
            ?.sortedBy { it.name }
            .orEmpty()

        val loaded = files.mapNotNull { file ->
            runCatching {
                val bytes = file.readBytes()
                val cert = factory.generateCertificate(ByteArrayInputStream(bytes)) as X509Certificate
                toImportedCertificate(sha256Hex(cert.encoded), cert)
            }.getOrNull()
        }.sortedBy { it.subjectName.lowercase() }

        cachedCerts = loaded
        cachedVersion = versionCounter.get()
        return loaded
    }

    companion object {
        const val MAX_IMPORT_BYTES = 256 * 1024
        private val SHA256_HEX_REGEX = Regex("^[0-9a-f]{64}$")

        internal fun sha256Hex(bytes: ByteArray): String =
            MessageDigest.getInstance("SHA-256")
                .digest(bytes)
                .joinToString("") { "%02x".format(it) }

        internal fun extractCommonName(dn: String): String {
            val cn = dn.split(',')
                .map { it.trim() }
                .firstOrNull { it.startsWith("CN=", ignoreCase = true) }
                ?.substringAfter('=')
                ?.trim()
            return cn?.takeIf { it.isNotEmpty() } ?: dn.ifBlank { "Custom Certificate" }
        }

        private fun toImportedCertificate(fp: String, cert: X509Certificate): ImportedCertificate =
            ImportedCertificate(
                fingerprintSha256 = fp,
                subjectName = extractCommonName(cert.subjectX500Principal.name),
                issuerName = extractCommonName(cert.issuerX500Principal.name),
                notAfterEpochMs = cert.notAfter.time,
                certificate = cert,
            )
    }
}
