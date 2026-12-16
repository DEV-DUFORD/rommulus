package com.romm.desktop.storage.sqlite

import org.junit.jupiter.api.extension.AfterEachCallback
import org.junit.jupiter.api.extension.ExtensionContext

/**
 * Closes any [SqliteDatabase] left open by a test before JUnit's `@TempDir` teardown runs.
 * On Windows, open JDBC handles lock the SQLite file and cause `@TempDir` deletion to fail.
 */
class SqliteTestCleanupExtension : AfterEachCallback {
    override fun afterEach(context: ExtensionContext) {
        SqliteDatabase.closeAllOpenForTests()
    }
}
