package com.romm.desktop.storage.secret

import jnr.ffi.LibraryLoader
import jnr.ffi.Memory
import jnr.ffi.Pointer
import jnr.ffi.Runtime
import jnr.ffi.byref.IntByReference
import jnr.ffi.byref.PointerByReference
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.nio.charset.StandardCharsets
import java.util.Properties

/**
 * macOS Keychain (`Security.framework`) implementation of [SecretBackend].
 *
 * Persists the serialized client-token properties payload as a single generic-password item
 * in the current user's default macOS Login Keychain (`service = [serviceName]`,
 * `account = [accountName]`). Disables interactive Keychain UI prompts before access so
 * headless CI/SSH sessions and locked keychains fail closed into [KeyringState.Locked] or
 * [KeyringState.Unavailable] (allowing [UnavailableSecretServiceFallback] to fall back to
 * [FileSecretBackend] without blocking).
 */
class MacOsKeychainSecretBackend(
    private val serviceName: String = DEFAULT_SERVICE_NAME,
    private val accountName: String = DEFAULT_ACCOUNT_NAME,
    private val store: KeychainStore = NativeMacOsKeychainStore,
) : SecretBackend {

    private val lock = Any()

    override fun state(): KeyringState = synchronized(lock) {
        if (!store.isAvailable()) return@synchronized KeyringState.Unavailable
        when (val result = store.read(serviceName, accountName)) {
            is KeychainReadResult.Found,
            KeychainReadResult.NotFound,
            -> KeyringState.Available
            KeychainReadResult.Locked -> KeyringState.Locked
            is KeychainReadResult.Denied -> KeyringState.Denied(result.reason)
            KeychainReadResult.Unavailable -> KeyringState.Unavailable
        }
    }

    override fun store(scope: String, secret: String): Boolean = synchronized(lock) {
        if (!store.isAvailable()) return@synchronized false
        try {
            val values = readValues() ?: return@synchronized false
            values.setProperty(scope, secret)
            if (!writeValues(values)) return@synchronized false
            readValues()?.getProperty(scope) == secret
        } catch (_: Exception) {
            false
        }
    }

    override fun retrieve(scope: String): String? = synchronized(lock) {
        if (!store.isAvailable()) return@synchronized null
        try {
            readValues()?.getProperty(scope)
        } catch (_: Exception) {
            null
        }
    }

    override fun delete(scope: String): Unit = synchronized(lock) {
        if (!store.isAvailable()) return@synchronized
        try {
            val values = readValues() ?: return@synchronized
            if (values.remove(scope) != null) {
                writeValues(values)
            }
        } catch (_: Exception) {
            Unit
        }
    }

    override fun deleteAll(): Unit = synchronized(lock) {
        if (!store.isAvailable()) return@synchronized
        try {
            store.delete(serviceName, accountName)
        } catch (_: Exception) {
            Unit
        }
    }

    private fun readValues(): Properties? {
        val values = Properties()
        return when (val result = store.read(serviceName, accountName)) {
            KeychainReadResult.NotFound -> values
            is KeychainReadResult.Found -> {
                if (result.data.isNotEmpty()) {
                    ByteArrayInputStream(result.data).use(values::load)
                }
                values
            }
            KeychainReadResult.Locked,
            is KeychainReadResult.Denied,
            KeychainReadResult.Unavailable,
            -> null
        }
    }

    private fun writeValues(values: Properties): Boolean {
        val plaintext = ByteArrayOutputStream().use { out ->
            values.store(out, "RomMulus client tokens")
            out.toByteArray()
        }
        return store.write(serviceName, accountName, plaintext)
    }

    companion object {
        const val DEFAULT_SERVICE_NAME = "com.devduford.rommulus"
        const val DEFAULT_ACCOUNT_NAME = "client-tokens"
    }
}

sealed interface KeychainReadResult {
    data class Found(val data: ByteArray) : KeychainReadResult
    data object NotFound : KeychainReadResult
    data object Locked : KeychainReadResult
    data class Denied(val reason: String) : KeychainReadResult
    data object Unavailable : KeychainReadResult
}

/** Injectable seam for macOS Keychain persistence (native `Security.framework` or test double). */
interface KeychainStore {
    fun isAvailable(): Boolean
    fun read(service: String, account: String): KeychainReadResult
    fun write(service: String, account: String, data: ByteArray): Boolean
    fun delete(service: String, account: String): Boolean
}

internal object NativeMacOsKeychainStore : KeychainStore {

    private const val ERR_SEC_SUCCESS = 0
    private const val ERR_SEC_ITEM_NOT_FOUND = -25300
    private const val ERR_SEC_DUPLICATE_ITEM = -25299
    private const val ERR_SEC_INTERACTION_NOT_ALLOWED = -25308
    private const val ERR_SEC_AUTH_FAILED = -25293
    private const val ERR_SEC_USER_CANCELED = -128
    private const val ERR_SEC_NO_DEFAULT_KEYCHAIN = -25307

    interface SecurityFramework {
        fun SecKeychainSetUserInteractionAllowed(state: Byte): Int
        fun SecKeychainFindGenericPassword(
            keychainOrArray: Pointer?,
            serviceNameLength: Int,
            serviceName: Pointer,
            accountNameLength: Int,
            accountName: Pointer,
            passwordLength: IntByReference?,
            passwordData: PointerByReference?,
            itemRef: PointerByReference?,
        ): Int
        fun SecKeychainAddGenericPassword(
            keychain: Pointer?,
            serviceNameLength: Int,
            serviceName: Pointer,
            accountNameLength: Int,
            accountName: Pointer,
            passwordLength: Int,
            passwordData: Pointer,
            itemRef: PointerByReference?,
        ): Int
        fun SecKeychainItemModifyAttributesAndData(
            itemRef: Pointer,
            attrList: Pointer?,
            length: Int,
            data: Pointer,
        ): Int
        fun SecKeychainItemDelete(itemRef: Pointer): Int
        fun SecKeychainItemFreeContent(attrList: Pointer?, data: Pointer?): Int
    }

    interface CoreFoundationFramework {
        fun CFRelease(cf: Pointer?)
    }

    private data class NativeLibs(
        val security: SecurityFramework,
        val cf: CoreFoundationFramework,
        val runtime: Runtime,
    )

    private val libs: NativeLibs? by lazy {
        if (!System.getProperty("os.name").orEmpty().lowercase().contains("mac")) {
            return@lazy null
        }
        runCatching {
            val security = LibraryLoader.create(SecurityFramework::class.java)
                .load("/System/Library/Frameworks/Security.framework/Security")
            val cf = LibraryLoader.create(CoreFoundationFramework::class.java)
                .load("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
            security.SecKeychainSetUserInteractionAllowed(0)
            NativeLibs(security = security, cf = cf, runtime = Runtime.getRuntime(security))
        }.getOrNull()
    }

    override fun isAvailable(): Boolean = libs != null

    override fun read(service: String, account: String): KeychainReadResult {
        val native = libs ?: return KeychainReadResult.Unavailable
        val serviceBytes = service.toByteArray(StandardCharsets.UTF_8)
        val accountBytes = account.toByteArray(StandardCharsets.UTF_8)
        val servicePtr = allocateBytes(native.runtime, serviceBytes)
        val accountPtr = allocateBytes(native.runtime, accountBytes)
        val outLen = IntByReference(0)
        val outData = PointerByReference()
        val status = native.security.SecKeychainFindGenericPassword(
            null,
            serviceBytes.size,
            servicePtr,
            accountBytes.size,
            accountPtr,
            outLen,
            outData,
            null,
        )
        return when (status) {
            ERR_SEC_SUCCESS -> {
                val ptr = outData.value
                try {
                    val length = outLen.value
                    val bytes = if (ptr != null && length > 0) {
                        ByteArray(length).also { ptr.get(0, it, 0, length) }
                    } else {
                        ByteArray(0)
                    }
                    KeychainReadResult.Found(bytes)
                } finally {
                    if (ptr != null) native.security.SecKeychainItemFreeContent(null, ptr)
                }
            }
            ERR_SEC_ITEM_NOT_FOUND -> KeychainReadResult.NotFound
            ERR_SEC_INTERACTION_NOT_ALLOWED -> KeychainReadResult.Locked
            ERR_SEC_AUTH_FAILED, ERR_SEC_USER_CANCELED ->
                KeychainReadResult.Denied("macOS Keychain refused access (OSStatus=$status)")
            ERR_SEC_NO_DEFAULT_KEYCHAIN -> KeychainReadResult.Unavailable
            else -> KeychainReadResult.Unavailable
        }
    }

    override fun write(service: String, account: String, data: ByteArray): Boolean {
        val native = libs ?: return false
        val serviceBytes = service.toByteArray(StandardCharsets.UTF_8)
        val accountBytes = account.toByteArray(StandardCharsets.UTF_8)
        val servicePtr = allocateBytes(native.runtime, serviceBytes)
        val accountPtr = allocateBytes(native.runtime, accountBytes)
        val dataPtr = allocateBytes(native.runtime, data)

        val existingItem = PointerByReference()
        val findStatus = native.security.SecKeychainFindGenericPassword(
            null,
            serviceBytes.size,
            servicePtr,
            accountBytes.size,
            accountPtr,
            null,
            null,
            existingItem,
        )
        if (findStatus == ERR_SEC_SUCCESS && existingItem.value != null) {
            val itemRef = existingItem.value
            return try {
                native.security.SecKeychainItemModifyAttributesAndData(
                    itemRef,
                    null,
                    data.size,
                    dataPtr,
                ) == ERR_SEC_SUCCESS
            } finally {
                native.cf.CFRelease(itemRef)
            }
        }
        if (findStatus != ERR_SEC_ITEM_NOT_FOUND) {
            return false
        }
        val addStatus = native.security.SecKeychainAddGenericPassword(
            null,
            serviceBytes.size,
            servicePtr,
            accountBytes.size,
            accountPtr,
            data.size,
            dataPtr,
            null,
        )
        return addStatus == ERR_SEC_SUCCESS || addStatus == ERR_SEC_DUPLICATE_ITEM
    }

    override fun delete(service: String, account: String): Boolean {
        val native = libs ?: return false
        val serviceBytes = service.toByteArray(StandardCharsets.UTF_8)
        val accountBytes = account.toByteArray(StandardCharsets.UTF_8)
        val servicePtr = allocateBytes(native.runtime, serviceBytes)
        val accountPtr = allocateBytes(native.runtime, accountBytes)
        val existingItem = PointerByReference()
        val findStatus = native.security.SecKeychainFindGenericPassword(
            null,
            serviceBytes.size,
            servicePtr,
            accountBytes.size,
            accountPtr,
            null,
            null,
            existingItem,
        )
        if (findStatus == ERR_SEC_ITEM_NOT_FOUND) return true
        if (findStatus != ERR_SEC_SUCCESS || existingItem.value == null) return false
        val itemRef = existingItem.value
        return try {
            native.security.SecKeychainItemDelete(itemRef) == ERR_SEC_SUCCESS
        } finally {
            native.cf.CFRelease(itemRef)
        }
    }

    private fun allocateBytes(runtime: Runtime, bytes: ByteArray): Pointer {
        val ptr = Memory.allocateDirect(runtime, maxOf(1, bytes.size))
        if (bytes.isNotEmpty()) {
            ptr.put(0, bytes, 0, bytes.size)
        }
        return ptr
    }
}
