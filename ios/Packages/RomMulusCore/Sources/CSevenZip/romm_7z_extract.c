#include "romm_7z_extract.h"

#include "7z.h"
#include "7zAlloc.h"
#include "7zBuf.h"
#include "7zCrc.h"
#include "7zFile.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void set_err(char *buf, size_t len, const char *msg) {
    if (buf && len > 0) {
        snprintf(buf, len, "%s", msg ? msg : "unknown 7z error");
    }
}

static int mkdir_p(const char *dir) {
    char tmp[2048];
    size_t len = strlen(dir);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, dir, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int utf16_to_utf8(const UInt16 *src, size_t srcLen, char *dst, size_t dstCap) {
    size_t out = 0;
    for (size_t i = 0; i < srcLen && src[i] != 0; i++) {
        UInt32 cp = src[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && (i + 1) < srcLen && src[i + 1] >= 0xDC00 && src[i + 1] <= 0xDFFF) {
            cp = 0x10000 + (((cp - 0xD800) << 10) | (src[i + 1] - 0xDC00));
            i++;
        }
        if (cp < 0x80) {
            if (out + 1 >= dstCap) return -1;
            dst[out++] = (char)cp;
        } else if (cp < 0x800) {
            if (out + 2 >= dstCap) return -1;
            dst[out++] = (char)(0xC0 | (cp >> 6));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            if (out + 3 >= dstCap) return -1;
            dst[out++] = (char)(0xE0 | (cp >> 12));
            dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        } else {
            if (out + 4 >= dstCap) return -1;
            dst[out++] = (char)(0xF0 | (cp >> 18));
            dst[out++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    if (out >= dstCap) return -1;
    dst[out] = '\0';
    return 0;
}

static int is_safe_relative_path(const char *path) {
    if (!path || path[0] == '\0' || path[0] == '/' || path[0] == '\\') return 0;
    const char *p = path;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '\0' || p[2] == '/' || p[2] == '\\')) {
            return 0;
        }
        while (*p && *p != '/' && *p != '\\') p++;
        while (*p == '/' || *p == '\\') p++;
    }
    return 1;
}

int romm_extract_7z(const char *archive_path, const char *dest_dir, char *err_buf, size_t err_buf_len) {
    static int crc_initialized = 0;
    if (!crc_initialized) {
        CrcGenerateTable();
        crc_initialized = 1;
    }

    CFileInStream archiveStream;
    CLookToRead2 lookStream;
    CSzArEx db;
    ISzAlloc allocImp = { SzAlloc, SzFree };
    ISzAlloc allocTempImp = { SzAllocTemp, SzFreeTemp };

    if (InFile_Open(&archiveStream.file, archive_path) != 0) {
        set_err(err_buf, err_buf_len, "Cannot open 7z archive file");
        return -1;
    }

    FileInStream_CreateVTable(&archiveStream);
    LookToRead2_CreateVTable(&lookStream, False);
    const size_t kInputBufSize = (size_t)1 << 18;
    lookStream.buf = (Byte *)ISzAlloc_Alloc(&allocImp, kInputBufSize);
    if (!lookStream.buf) {
        File_Close(&archiveStream.file);
        set_err(err_buf, err_buf_len, "Out of memory allocating 7z read buffer");
        return -2;
    }
    lookStream.bufSize = kInputBufSize;
    lookStream.realStream = &archiveStream.vt;
    LookToRead2_Init(&lookStream);

    SzArEx_Init(&db);
    SRes res = SzArEx_Open(&db, &lookStream.vt, &allocImp, &allocTempImp);
    if (res != SZ_OK) {
        SzArEx_Free(&db, &allocImp);
        ISzAlloc_Free(&allocImp, lookStream.buf);
        File_Close(&archiveStream.file);
        set_err(err_buf, err_buf_len, "Invalid or corrupt 7z archive");
        return -3;
    }

    if (mkdir_p(dest_dir) != 0) {
        SzArEx_Free(&db, &allocImp);
        ISzAlloc_Free(&allocImp, lookStream.buf);
        File_Close(&archiveStream.file);
        set_err(err_buf, err_buf_len, "Failed to create extraction directory");
        return -4;
    }

    UInt32 blockIndex = 0xFFFFFFFF;
    Byte *outBuffer = NULL;
    size_t outBufferSize = 0;
    UInt16 *utf16Name = NULL;
    size_t utf16Cap = 0;
    int extractedCount = 0;
    int rc = 0;

    for (UInt32 i = 0; i < db.NumFiles; i++) {
        if (SzArEx_IsDir(&db, i)) continue;

        size_t len = SzArEx_GetFileNameUtf16(&db, i, NULL);
        if (len > utf16Cap) {
            free(utf16Name);
            utf16Name = (UInt16 *)malloc(len * sizeof(UInt16));
            if (!utf16Name) {
                set_err(err_buf, err_buf_len, "Out of memory reading 7z entry name");
                rc = -5;
                break;
            }
            utf16Cap = len;
        }
        SzArEx_GetFileNameUtf16(&db, i, utf16Name);

        char relName[1024];
        if (utf16_to_utf8(utf16Name, len, relName, sizeof(relName)) != 0 || !is_safe_relative_path(relName)) {
            set_err(err_buf, err_buf_len, "Unsafe entry path inside 7z archive");
            rc = -6;
            break;
        }
        for (char *p = relName; *p; p++) {
            if (*p == '\\') *p = '/';
        }

        size_t offset = 0;
        size_t outSizeProcessed = 0;
        res = SzArEx_Extract(&db, &lookStream.vt, i,
                             &blockIndex, &outBuffer, &outBufferSize,
                             &offset, &outSizeProcessed,
                             &allocImp, &allocTempImp);
        if (res != SZ_OK) {
            set_err(err_buf, err_buf_len, "Failed to decompress 7z entry");
            rc = -7;
            break;
        }

        char fullPath[2048];
        int written = snprintf(fullPath, sizeof(fullPath), "%s/%s", dest_dir, relName);
        if (written <= 0 || (size_t)written >= sizeof(fullPath)) {
            set_err(err_buf, err_buf_len, "Extracted path too long");
            rc = -8;
            break;
        }

        char *lastSlash = strrchr(fullPath, '/');
        if (lastSlash) {
            *lastSlash = '\0';
            if (mkdir_p(fullPath) != 0) {
                set_err(err_buf, err_buf_len, "Failed to create subdirectory for 7z entry");
                rc = -9;
                break;
            }
            *lastSlash = '/';
        }

        FILE *outFile = fopen(fullPath, "wb");
        if (!outFile) {
            set_err(err_buf, err_buf_len, "Failed to open output file for 7z entry");
            rc = -10;
            break;
        }
        if (outSizeProcessed > 0 && fwrite(outBuffer + offset, 1, outSizeProcessed, outFile) != outSizeProcessed) {
            fclose(outFile);
            set_err(err_buf, err_buf_len, "Short write extracting 7z entry");
            rc = -11;
            break;
        }
        fclose(outFile);
        extractedCount++;
    }

    if (rc == 0 && extractedCount == 0) {
        set_err(err_buf, err_buf_len, "7z archive contained no files");
        rc = -12;
    }

    free(utf16Name);
    ISzAlloc_Free(&allocImp, outBuffer);
    SzArEx_Free(&db, &allocImp);
    ISzAlloc_Free(&allocImp, lookStream.buf);
    File_Close(&archiveStream.file);
    return rc;
}
