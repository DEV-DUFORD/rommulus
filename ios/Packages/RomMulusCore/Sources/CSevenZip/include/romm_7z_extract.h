#ifndef ROMM_7Z_EXTRACT_H
#define ROMM_7Z_EXTRACT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Extracts all regular files from the `.7z` archive at `archive_path` into `dest_dir`.
/// Guards against path traversal (`..`, absolute paths).
/// Returns 0 on success, non-zero on error (writing a message to `err_buf` if non-NULL).
int romm_extract_7z(const char *archive_path, const char *dest_dir, char *err_buf, size_t err_buf_len);

#ifdef __cplusplus
}
#endif

#endif
