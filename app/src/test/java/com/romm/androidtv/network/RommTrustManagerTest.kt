package com.romm.androidtv.network

import org.assertj.core.api.Assertions.assertThat
import org.assertj.core.api.Assertions.assertThatThrownBy
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir
import java.io.File
import java.io.FileInputStream
import java.nio.file.Path
import java.security.KeyStore
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import java.util.Base64
import javax.net.ssl.X509TrustManager

@DisplayName("CustomCertificateStore and RommTrustManager")
class RommTrustManagerTest {

    @TempDir
    lateinit var tempDir: Path

    private val rejectingPlatformTrustManager = object : X509TrustManager {
        override fun checkClientTrusted(chain: Array<X509Certificate>, authType: String) {
            throw CertificateException("untrusted client")
        }

        override fun checkServerTrusted(chain: Array<X509Certificate>, authType: String) {
            throw CertificateException("untrusted by platform")
        }

        override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
    }

    @Test
    fun `CustomCertificateStore imports PEM and DER, deduplicates, persists, and removes`() {
        val cert = generateSelfSignedCert("CN=RomM Home CA", isCa = true)
        val storeDir = tempDir.resolve("certs").toFile()
        val store = CustomCertificateStore(storeDir)

        val pem = toPem(cert).toByteArray(Charsets.UTF_8)
        val first = store.importCertificates(pem).getOrThrow()
        assertThat(first).hasSize(1)
        assertThat(first[0].subjectName).isEqualTo("RomM Home CA")

        // Re-importing DER bytes of the same cert is idempotent.
        val second = store.importCertificates(cert.encoded).getOrThrow()
        assertThat(second).hasSize(1)
        assertThat(store.listCertificates()).hasSize(1)

        // Survives reload from disk.
        val reloaded = CustomCertificateStore(storeDir)
        assertThat(reloaded.listCertificates()).hasSize(1)
        assertThat(reloaded.listCertificates()[0].fingerprintSha256).isEqualTo(first[0].fingerprintSha256)

        // Rejects invalid input without corrupting store.
        assertThat(reloaded.importCertificates("not a cert".toByteArray()).isFailure).isTrue()
        assertThat(reloaded.listCertificates()).hasSize(1)

        // Removal works cleanly.
        assertThat(reloaded.removeCertificate(first[0].fingerprintSha256)).isTrue()
        assertThat(reloaded.listCertificates()).isEmpty()
    }

    @Test
    fun `RommTrustManager rejects unknown cert and accepts custom-CA signed leaf`() {
        val chain = generateCaSignedChain(
            rootCn = "CN=RomM Root CA",
            leafCn = "CN=romm.lan",
        )

        // Unknown cert fails.
        val emptyTm = RommTrustManager(
            platformTrustManager = rejectingPlatformTrustManager,
            customCertsProvider = { emptyList() },
            deviceCaLoader = { DeviceCaCertificates(emptyList(), emptyList()) },
            aiaFetcher = { emptyList() },
        )
        assertThatThrownBy { emptyTm.checkServerTrusted(arrayOf(chain.leaf), "RSA") }
            .isInstanceOf(CertificateException::class.java)

        // Trusted via app-imported CustomCertificateStore.
        val store = CustomCertificateStore(tempDir.resolve("custom").toFile())
        store.importCertificates(chain.root.encoded).getOrThrow()
        val customTm = RommTrustManager(
            platformTrustManager = rejectingPlatformTrustManager,
            customCertsProvider = { store.allX509Certificates() },
            deviceCaLoader = { DeviceCaCertificates(emptyList(), emptyList()) },
            aiaFetcher = { emptyList() },
        )
        customTm.checkServerTrusted(arrayOf(chain.leaf), "RSA")
    }

    @Test
    fun `RommTrustManager trusts dynamically loaded AndroidCAStore user CA and self-signed leaf`() {
        val selfSignedLeaf = generateSelfSignedCert("CN=romm.home.arpa", isCa = false)
        val tm = RommTrustManager(
            platformTrustManager = rejectingPlatformTrustManager,
            customCertsProvider = { emptyList() },
            deviceCaLoader = {
                DeviceCaCertificates(
                    allCertificates = listOf(selfSignedLeaf),
                    userCertificates = listOf(selfSignedLeaf),
                )
            },
            aiaFetcher = { emptyList() },
        )
        tm.checkServerTrusted(arrayOf(selfSignedLeaf), "RSA")
        assertThat(tm.isCertificateTrusted(selfSignedLeaf)).isTrue()

        val unrelatedLeaf = generateSelfSignedCert("CN=evil.example.com", isCa = false)
        assertThat(tm.isCertificateTrusted(unrelatedLeaf)).isFalse()
    }

    @Test
    fun `RommTrustManager resolves missing intermediate via AIA only when root is trusted`() {
        val aiaUrl = "http://ca.romm.internal/intermediate.crt"
        val chain = generateThreeTierChain(
            rootCn = "CN=RomM Root",
            intermediateCn = "CN=RomM Intermediate",
            leafCn = "CN=romm.internal",
            leafAiaCaIssuersUrl = aiaUrl,
        )

        assertThat(RommTrustManager.extractCaIssuersUrls(chain.leaf)).containsExactly(aiaUrl)

        // Server sends ONLY the leaf (omitting intermediate). With trusted root + AIA fetcher, succeeds.
        val trustedTm = RommTrustManager(
            platformTrustManager = rejectingPlatformTrustManager,
            customCertsProvider = { listOf(chain.root) },
            deviceCaLoader = { DeviceCaCertificates(emptyList(), emptyList()) },
            aiaFetcher = { url -> if (url == aiaUrl) listOf(chain.intermediate) else emptyList() },
        )
        trustedTm.checkServerTrusted(arrayOf(chain.leaf), "RSA")

        // Without trusted root, AIA-fetched intermediate is NEVER trusted as a root anchor.
        val untrustedTm = RommTrustManager(
            platformTrustManager = rejectingPlatformTrustManager,
            customCertsProvider = { emptyList() },
            deviceCaLoader = { DeviceCaCertificates(emptyList(), emptyList()) },
            aiaFetcher = { url -> if (url == aiaUrl) listOf(chain.intermediate) else emptyList() },
        )
        assertThatThrownBy { untrustedTm.checkServerTrusted(arrayOf(chain.leaf), "RSA") }
            .isInstanceOf(CertificateException::class.java)
    }

    // ---- Keytool helpers (pure JDK 17, no external crypto dependencies) ----

    private data class TwoTierChain(val root: X509Certificate, val leaf: X509Certificate)
    private data class ThreeTierChain(
        val root: X509Certificate,
        val intermediate: X509Certificate,
        val leaf: X509Certificate,
    )

    private fun runKeytool(vararg args: String) {
        val keytool = File(System.getProperty("java.home"), "bin/keytool").path
        val proc = ProcessBuilder(listOf(keytool) + args)
            .redirectErrorStream(true)
            .start()
        val output = proc.inputStream.bufferedReader().readText()
        val code = proc.waitFor()
        check(code == 0) { "keytool failed ($code): $output" }
    }

    private fun loadCert(ksFile: File, alias: String): X509Certificate {
        val ks = KeyStore.getInstance("PKCS12")
        FileInputStream(ksFile).use { ks.load(it, "changeit".toCharArray()) }
        return ks.getCertificate(alias) as X509Certificate
    }

    private fun generateSelfSignedCert(dname: String, isCa: Boolean): X509Certificate {
        val dir = tempDir.resolve("self-${System.nanoTime()}").toFile().apply { mkdirs() }
        val ksFile = File(dir, "ks.p12")
        val args = mutableListOf(
            "-genkeypair", "-alias", "cert", "-keyalg", "RSA", "-keysize", "2048",
            "-storetype", "PKCS12", "-keystore", ksFile.path,
            "-storepass", "changeit", "-keypass", "changeit",
            "-dname", dname, "-validity", "365",
        )
        if (isCa) {
            args += listOf("-ext", "BasicConstraints:critical=ca:true")
        } else {
            args += listOf("-ext", "BasicConstraints:critical=ca:false")
        }
        runKeytool(*args.toTypedArray())
        return loadCert(ksFile, "cert")
    }

    private fun generateCaSignedChain(rootCn: String, leafCn: String): TwoTierChain {
        val dir = tempDir.resolve("chain2-${System.nanoTime()}").toFile().apply { mkdirs() }
        val ks = File(dir, "ks.p12")
        val csr = File(dir, "leaf.csr")
        val leafCertFile = File(dir, "leaf.crt")

        runKeytool(
            "-genkeypair", "-alias", "root", "-keyalg", "RSA", "-keysize", "2048",
            "-storetype", "PKCS12", "-keystore", ks.path,
            "-storepass", "changeit", "-keypass", "changeit",
            "-dname", rootCn, "-validity", "365",
            "-ext", "BasicConstraints:critical=ca:true",
            "-ext", "KeyUsage:critical=keyCertSign,cRLSign",
        )
        runKeytool(
            "-genkeypair", "-alias", "leaf", "-keyalg", "RSA", "-keysize", "2048",
            "-storetype", "PKCS12", "-keystore", ks.path,
            "-storepass", "changeit", "-keypass", "changeit",
            "-dname", leafCn, "-validity", "365",
        )
        runKeytool(
            "-certreq", "-alias", "leaf", "-keystore", ks.path,
            "-storepass", "changeit", "-file", csr.path,
        )
        runKeytool(
            "-gencert", "-alias", "root", "-keystore", ks.path,
            "-storepass", "changeit", "-infile", csr.path, "-outfile", leafCertFile.path,
            "-validity", "365", "-ext", "BasicConstraints:critical=ca:false",
        )
        val cf = java.security.cert.CertificateFactory.getInstance("X.509")
        val leaf = FileInputStream(leafCertFile).use { cf.generateCertificate(it) as X509Certificate }
        return TwoTierChain(root = loadCert(ks, "root"), leaf = leaf)
    }

    private fun generateThreeTierChain(
        rootCn: String,
        intermediateCn: String,
        leafCn: String,
        leafAiaCaIssuersUrl: String,
    ): ThreeTierChain {
        val dir = tempDir.resolve("chain3-${System.nanoTime()}").toFile().apply { mkdirs() }
        val ks = File(dir, "ks.p12")
        val interCsr = File(dir, "inter.csr")
        val interCertFile = File(dir, "inter.crt")
        val leafCsr = File(dir, "leaf.csr")
        val leafCertFile = File(dir, "leaf.crt")

        runKeytool(
            "-genkeypair", "-alias", "root", "-keyalg", "RSA", "-keysize", "2048",
            "-storetype", "PKCS12", "-keystore", ks.path,
            "-storepass", "changeit", "-keypass", "changeit",
            "-dname", rootCn, "-validity", "365",
            "-ext", "BasicConstraints:critical=ca:true",
            "-ext", "KeyUsage:critical=keyCertSign,cRLSign",
        )
        runKeytool(
            "-genkeypair", "-alias", "inter", "-keyalg", "RSA", "-keysize", "2048",
            "-storetype", "PKCS12", "-keystore", ks.path,
            "-storepass", "changeit", "-keypass", "changeit",
            "-dname", intermediateCn, "-validity", "365",
        )
        runKeytool(
            "-certreq", "-alias", "inter", "-keystore", ks.path,
            "-storepass", "changeit", "-file", interCsr.path,
        )
        runKeytool(
            "-gencert", "-alias", "root", "-keystore", ks.path,
            "-storepass", "changeit", "-infile", interCsr.path, "-outfile", interCertFile.path,
            "-validity", "365",
            "-ext", "BasicConstraints:critical=ca:true",
            "-ext", "KeyUsage:critical=keyCertSign,cRLSign",
        )
        runKeytool(
            "-importcert", "-alias", "inter", "-keystore", ks.path,
            "-storepass", "changeit", "-file", interCertFile.path, "-noprompt",
        )
        runKeytool(
            "-genkeypair", "-alias", "leaf", "-keyalg", "RSA", "-keysize", "2048",
            "-storetype", "PKCS12", "-keystore", ks.path,
            "-storepass", "changeit", "-keypass", "changeit",
            "-dname", leafCn, "-validity", "365",
        )
        runKeytool(
            "-certreq", "-alias", "leaf", "-keystore", ks.path,
            "-storepass", "changeit", "-file", leafCsr.path,
        )
        runKeytool(
            "-gencert", "-alias", "inter", "-keystore", ks.path,
            "-storepass", "changeit", "-infile", leafCsr.path, "-outfile", leafCertFile.path,
            "-validity", "365",
            "-ext", "BasicConstraints:critical=ca:false",
            "-ext", "AuthorityInfoAccess=caIssuers:URI:$leafAiaCaIssuersUrl",
        )

        val cf = java.security.cert.CertificateFactory.getInstance("X.509")
        val inter = FileInputStream(interCertFile).use { cf.generateCertificate(it) as X509Certificate }
        val leaf = FileInputStream(leafCertFile).use { cf.generateCertificate(it) as X509Certificate }
        return ThreeTierChain(root = loadCert(ks, "root"), intermediate = inter, leaf = leaf)
    }

    private fun toPem(cert: X509Certificate): String {
        val b64 = Base64.getMimeEncoder(64, "\n".toByteArray()).encodeToString(cert.encoded)
        return "-----BEGIN CERTIFICATE-----\n$b64\n-----END CERTIFICATE-----\n"
    }
}
