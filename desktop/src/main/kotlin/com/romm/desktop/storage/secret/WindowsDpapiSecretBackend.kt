package com.romm.desktop.storage.secret

import com.romm.desktop.storage.paths.WindowsAppPaths
import jnr.ffi.LibraryLoader
import jnr.ffi.Memory
import jnr.ffi.Pointer
import jnr.ffi.Runtime
import jnr.ffi.Struct
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.nio.channels.FileChannel
import java.nio.file.AtomicMoveNotSupportedException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.nio.file.StandardOpenOption
import java.util.Properties

/**
 * Windows DPAPI (`CryptProtectData` / `CryptUnprotectData`) implementation of [SecretBackend].
 *
 * Encrypts the serialized client-token properties payload using the current Windows user's
 * DPAPI master key (`CRYPTPROTECT_UI_FORBIDDEN`) and persists the ciphertext atomically to
 * [credentialsFile]. No plaintext tokens are ever written to disk, and no interactive OS prompt
 * can ever block startup.
 *
 * All methods follow the fail-closed [SecretBackend] contract (no exceptions escape).
 */
class WindowsDpapiSecretBackend(
    private val credentialsFile: Path,
    private val protector: DpapiProtector = NativeWindowsDpapiProtector,
) : SecretBackend {

    private val lock = Any()

    override fun state(): KeyringState = synchronized(lock) {
        if (!protector.isAvailable()) return@synchronized KeyringState.Unavailable
        try {
            ensureParent()
            KeyringState.Available
        } catch (_: IOException) {
            KeyringState.Unavailable
        } catch (_: SecurityException) {
            KeyringState.Unavailable
        }
    }

    override fun store(scope: String, secret: String): Boolean = synchronized(lock) {
        if (!protector.isAvailable()) return@synchronized false
        try {
            val values = readValues()
            values.setProperty(scope, secret)
            writeValues(values)
            readValues().getProperty(scope) == secret
        } catch (_: Exception) {
            false
        }
    }

    override fun retrieve(scope: String): String? = synchronized(lock) {
        if (!protector.isAvailable()) return@synchronized null
        try {
            readValues().getProperty(scope)
        } catch (_: Exception) {
            null
        }
    }

    override fun delete(scope: String): Unit = synchronized(lock) {
        if (!protector.isAvailable()) return@synchronized
        try {
            val values = readValues()
            if (values.remove(scope) != null) {
                writeValues(values)
            }
        } catch (_: Exception) {
            Unit
        }
    }

    override fun deleteAll(): Unit = synchronized(lock) {
        try {
            Files.deleteIfExists(credentialsFile)
            Unit
        } catch (_: Exception) {
            Unit
        }
    }

    private fun readValues(): Properties {
        ensureParent()
        val values = Properties()
        if (!Files.exists(credentialsFile)) return values
        val encrypted = Files.readAllBytes(credentialsFile)
        if (encrypted.isEmpty()) return values
        val decrypted = protector.unprotect(encrypted)
            ?: throw IOException("DPAPI unprotect failed for $credentialsFile")
        ByteArrayInputStream(decrypted).use(values::load)
        return values
    }

    private fun writeValues(values: Properties) {
        ensureParent()
        val plaintext = ByteArrayOutputStream().use { out ->
            values.store(out, "RomMulus client tokens")
            out.toByteArray()
        }
        val encrypted = protector.protect(plaintext)
            ?: throw IOException("DPAPI protect failed for $credentialsFile")
        val temp = Files.createTempFile(credentialsFile.parent, ".client-tokens.", ".tmp")
        try {
            Files.write(temp, encrypted, StandardOpenOption.WRITE, StandardOpenOption.TRUNCATE_EXISTING)
            WindowsAppPaths.applyOwnerOnlyAclQuietly(temp)
            FileChannel.open(temp, StandardOpenOption.WRITE).use { it.force(true) }
            try {
                Files.move(
                    temp,
                    credentialsFile,
                    StandardCopyOption.ATOMIC_MOVE,
                    StandardCopyOption.REPLACE_EXISTING,
                )
            } catch (_: AtomicMoveNotSupportedException) {
                Files.move(temp, credentialsFile, StandardCopyOption.REPLACE_EXISTING)
            }
            WindowsAppPaths.applyOwnerOnlyAclQuietly(credentialsFile)
        } finally {
            Files.deleteIfExists(temp)
        }
    }

    private fun ensureParent() {
        val parent = credentialsFile.parent ?: return
        if (!Files.exists(parent)) {
            Files.createDirectories(parent)
            WindowsAppPaths.applyOwnerOnlyAclQuietly(parent)
        }
    }
}

/** Injectable DPAPI seam for deterministic unit testing without Windows Crypt32. */
interface DpapiProtector {
    fun isAvailable(): Boolean
    fun protect(plaintext: ByteArray): ByteArray?
    fun unprotect(ciphertext: ByteArray): ByteArray?
}

internal object NativeWindowsDpapiProtector : DpapiProtector {

    private const val CRYPTPROTECT_UI_FORBIDDEN = 0x1
    private const val ENTROPY_LABEL = "RomMulus.ClientTokens.v1"

    interface Crypt32 {
        fun CryptProtectData(
            pDataIn: DataBlob,
            szDataDescr: Pointer?,
            pOptionalEntropy: DataBlob?,
            pvReserved: Pointer?,
            pPromptStruct: Pointer?,
            dwFlags: Int,
            pDataOut: DataBlob,
        ): Boolean

        fun CryptUnprotectData(
            pDataIn: DataBlob,
            ppszDataDescr: Pointer?,
            pOptionalEntropy: DataBlob?,
            pvReserved: Pointer?,
            pPromptStruct: Pointer?,
            dwFlags: Int,
            pDataOut: DataBlob,
        ): Boolean
    }

    interface Kernel32 {
        fun LocalFree(hMem: Pointer?): Pointer?
    }

    class DataBlob(runtime: Runtime) : Struct(runtime) {
        val cbData = Unsigned32()
        val pbData = Pointer()
    }

    private data class NativeLibs(
        val crypt32: Crypt32,
        val kernel32: Kernel32,
        val runtime: Runtime,
    )

    private val libs: NativeLibs? by lazy {
        val os = System.getProperty("os.name").orEmpty().lowercase()
        if (!os.contains("win")) return@lazy null
        runCatching {
            val crypt32 = LibraryLoader.create(Crypt32::class.java).load("Crypt32")
            val kernel32 = LibraryLoader.create(Kernel32::class.java).load("Kernel32")
            val runtime = Runtime.getRuntime(crypt32)
            NativeLibs(crypt32, kernel32, runtime)
        }.getOrNull()
    }

    override fun isAvailable(): Boolean = libs != null

    override fun protect(plaintext: ByteArray): ByteArray? {
        val native = libs ?: return null
        val inBlob = toBlob(native.runtime, plaintext)
        val entropyBlob = toBlob(native.runtime, ENTROPY_LABEL.toByteArray(Charsets.UTF_8))
        val outBlob = DataBlob(native.runtime)
        val ok = native.crypt32.CryptProtectData(
            pDataIn = inBlob,
            szDataDescr = null,
            pOptionalEntropy = entropyBlob,
            pvReserved = null,
            pPromptStruct = null,
            dwFlags = CRYPTPROTECT_UI_FORBIDDEN,
            pDataOut = outBlob,
        )
        if (!ok) return null
        return extractAndFree(native, outBlob)
    }

    override fun unprotect(ciphertext: ByteArray): ByteArray? {
        val native = libs ?: return null
        val inBlob = toBlob(native.runtime, ciphertext)
        val entropyBlob = toBlob(native.runtime, ENTROPY_LABEL.toByteArray(Charsets.UTF_8))
        val outBlob = DataBlob(native.runtime)
        val ok = native.crypt32.CryptUnprotectData(
            pDataIn = inBlob,
            ppszDataDescr = null,
            pOptionalEntropy = entropyBlob,
            pvReserved = null,
            pPromptStruct = null,
            dwFlags = CRYPTPROTECT_UI_FORBIDDEN,
            pDataOut = outBlob,
        )
        if (!ok) return null
        return extractAndFree(native, outBlob)
    }

    private fun toBlob(runtime: Runtime, bytes: ByteArray): DataBlob {
        val blob = DataBlob(runtime)
        val buffer = Memory.allocateDirect(runtime, maxOf(1, bytes.size))
        if (bytes.isNotEmpty()) {
            buffer.put(0, bytes, 0, bytes.size)
        }
        blob.cbData.set(bytes.size.toLong())
        blob.pbData.set(buffer)
        return blob
    }

    private fun extractAndFree(native: NativeLibs, outBlob: DataBlob): ByteArray? {
        val ptr = outBlob.pbData.get() ?: return null
        return try {
            val size = outBlob.cbData.get().toInt()
            if (size < 0) return null
            ByteArray(size).also { out ->
                if (size > 0) ptr.get(0, out, 0, size)
            }
        } finally {
            native.kernel32.LocalFree(ptr)
        }
    }
}
