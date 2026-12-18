import Foundation
import SQLite3

private let SQLITE_TRANSIENT_DESTRUCTOR = unsafeBitCast(-1, to: sqlite3_destructor_type.self)

public enum SQLiteError: Error, Sendable {
    case openFailed(String)
    case prepareFailed(String)
    case stepFailed(String)
}

public enum SQLiteValue: Sendable {
    case null
    case int(Int64)
    case double(Double)
    case text(String)
    case blob(Data)
}

/// Minimal thread-safe wrapper around system `libsqlite3` (zero external dependencies).
public final class SQLiteDatabase: @unchecked Sendable {
    private var db: OpaquePointer?
    private let lock = NSRecursiveLock()

    public init(path: String) throws {
        var handle: OpaquePointer?
        let flags = SQLITE_OPEN_CREATE | SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX
        let rc = sqlite3_open_v2(path, &handle, flags, nil)
        guard rc == SQLITE_OK, let handle else {
            let msg = handle.map { String(cString: sqlite3_errmsg($0)) } ?? "sqlite3_open_v2 failed (\(rc))"
            if let handle { sqlite3_close(handle) }
            throw SQLiteError.openFailed(msg)
        }
        self.db = handle
        try execute("PRAGMA journal_mode=WAL;")
        try execute("PRAGMA foreign_keys=ON;")
    }

    deinit {
        lock.lock()
        if let db { sqlite3_close(db) }
        db = nil
        lock.unlock()
    }

    public func execute(_ sql: String, params: [SQLiteValue] = []) throws {
        lock.lock()
        defer { lock.unlock() }
        guard let db else { throw SQLiteError.stepFailed("Database closed") }
        var stmt: OpaquePointer?
        guard sqlite3_prepare_v2(db, sql, -1, &stmt, nil) == SQLITE_OK, let stmt else {
            throw SQLiteError.prepareFailed(String(cString: sqlite3_errmsg(db)))
        }
        defer { sqlite3_finalize(stmt) }
        bind(stmt: stmt, params: params)
        let rc = sqlite3_step(stmt)
        guard rc == SQLITE_DONE || rc == SQLITE_ROW else {
            throw SQLiteError.stepFailed(String(cString: sqlite3_errmsg(db)))
        }
    }

    public func lastInsertRowId() -> Int64 {
        lock.lock()
        defer { lock.unlock() }
        guard let db else { return 0 }
        return sqlite3_last_insert_rowid(db)
    }

    public func query<T>(_ sql: String, params: [SQLiteValue] = [], map: (SQLiteRow) -> T) throws -> [T] {
        lock.lock()
        defer { lock.unlock() }
        guard let db else { throw SQLiteError.stepFailed("Database closed") }
        var stmt: OpaquePointer?
        guard sqlite3_prepare_v2(db, sql, -1, &stmt, nil) == SQLITE_OK, let stmt else {
            throw SQLiteError.prepareFailed(String(cString: sqlite3_errmsg(db)))
        }
        defer { sqlite3_finalize(stmt) }
        bind(stmt: stmt, params: params)

        var rows: [T] = []
        while true {
            let rc = sqlite3_step(stmt)
            if rc == SQLITE_ROW {
                rows.append(map(SQLiteRow(stmt: stmt)))
            } else if rc == SQLITE_DONE {
                break
            } else {
                throw SQLiteError.stepFailed(String(cString: sqlite3_errmsg(db)))
            }
        }
        return rows
    }

    private func bind(stmt: OpaquePointer, params: [SQLiteValue]) {
        for (idx, val) in params.enumerated() {
            let pos = Int32(idx + 1)
            switch val {
            case .null:
                sqlite3_bind_null(stmt, pos)
            case .int(let v):
                sqlite3_bind_int64(stmt, pos, v)
            case .double(let v):
                sqlite3_bind_double(stmt, pos, v)
            case .text(let s):
                sqlite3_bind_text(stmt, pos, s, -1, SQLITE_TRANSIENT_DESTRUCTOR)
            case .blob(let data):
                _ = data.withUnsafeBytes { raw in
                    sqlite3_bind_blob(stmt, pos, raw.baseAddress, Int32(data.count), SQLITE_TRANSIENT_DESTRUCTOR)
                }
            }
        }
    }
}

public struct SQLiteRow {
    fileprivate let stmt: OpaquePointer

    public func int64(_ col: Int32) -> Int64 { sqlite3_column_int64(stmt, col) }
    public func optionalInt64(_ col: Int32) -> Int64? {
        sqlite3_column_type(stmt, col) == SQLITE_NULL ? nil : sqlite3_column_int64(stmt, col)
    }
    public func int(_ col: Int32) -> Int { Int(sqlite3_column_int64(stmt, col)) }
    public func string(_ col: Int32) -> String {
        guard let ptr = sqlite3_column_text(stmt, col) else { return "" }
        return String(cString: ptr)
    }
    public func optionalString(_ col: Int32) -> String? {
        guard sqlite3_column_type(stmt, col) != SQLITE_NULL,
              let ptr = sqlite3_column_text(stmt, col) else { return nil }
        return String(cString: ptr)
    }
}
