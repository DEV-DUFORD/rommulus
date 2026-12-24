#!/usr/bin/env bash
set -euo pipefail

# Idempotent Nintendo 3DS toolchain bootstrapper for Linux x86_64 CI runners and dev hosts.
# Extracts /opt/devkitpro directly from the official devkitpro/devkitarm OCI image over HTTPS
# (no Docker daemon or Cloudflare-blocked pacman endpoints required), compiles mbedTLS 2.28.8
# with DTLS-SRTP + X509 cert write support for New 3DS WebRTC streaming, and installs
# makerom v0.19.0 + bannertool v1.2.3.

DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TOOLS_DIR="${TOOLS_DIR:-/usr/local/bin}"
MBEDTLS_VERSION="2.28.8"
LIBWEBP_VERSION="1.4.0"

mkdir -p "${DEVKITPRO}" "${TOOLS_DIR}"

if [ ! -f "${DEVKITPRO}/.rommulus-dkp-ready" ] || [ ! -x "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-gcc" ] || [ ! -f "${DEVKITPRO}/portlibs/3ds/lib/libcurl.a" ]; then
    echo "==> Extracting devkitpro/devkitarm:latest into ${DEVKITPRO}"
    python3 - "${DEVKITPRO}" <<'PY'
import io
import json
import os
import sys
import tarfile
import urllib.request

dest_root = os.path.abspath(sys.argv[1])
os.makedirs(dest_root, exist_ok=True)

def fetch_json(url, headers=None):
    req = urllib.request.Request(url, headers=headers or {})
    with urllib.request.urlopen(req, timeout=60) as resp:
        return json.load(resp)

tok = fetch_json(
    "https://auth.docker.io/token?service=registry.docker.io&scope=repository:devkitpro/devkitarm:pull"
)["token"]
auth_hdr = {"Authorization": f"Bearer {tok}"}

index = fetch_json(
    "https://registry-1.docker.io/v2/devkitpro/devkitarm/manifests/latest",
    headers={
        **auth_hdr,
        "Accept": "application/vnd.oci.image.index.v1+json, application/vnd.docker.distribution.manifest.list.v2+json, application/vnd.docker.distribution.manifest.v2+json",
    },
)

if "manifests" in index:
    amd64 = [
        m for m in index["manifests"]
        if m.get("platform", {}).get("architecture") == "amd64"
        and m.get("platform", {}).get("os") == "linux"
        and m.get("annotations", {}).get("vnd.docker.reference.type") != "attestation-manifest"
    ]
    if not amd64:
        raise RuntimeError("No linux/amd64 manifest found for devkitpro/devkitarm:latest")
    manifest = fetch_json(
        f"https://registry-1.docker.io/v2/devkitpro/devkitarm/manifests/{amd64[0]['digest']}",
        headers={
            **auth_hdr,
            "Accept": "application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json",
        },
    )
else:
    manifest = index

layers = manifest.get("layers", [])
print(f"    Inspecting {len(layers)} OCI layers for opt/devkitpro/...")

for idx, layer in enumerate(layers, 1):
    digest = layer["digest"]
    size_mb = layer.get("size", 0) / (1024 * 1024)
    print(f"    [{idx}/{len(layers)}] {digest[:19]} ({size_mb:.1f} MB)", flush=True)
    req = urllib.request.Request(
        f"https://registry-1.docker.io/v2/devkitpro/devkitarm/blobs/{digest}",
        headers=auth_hdr,
    )
    with urllib.request.urlopen(req, timeout=300) as resp:
        with tarfile.open(fileobj=resp, mode="r|*") as tf:
            for member in tf:
                name = member.name.lstrip("./")
                if not name.startswith("opt/devkitpro/"):
                    continue
                rel = name[len("opt/devkitpro/"):]
                if not rel:
                    continue
                target = os.path.normpath(os.path.join(dest_root, rel))
                if not (target == dest_root or target.startswith(dest_root + os.sep)):
                    continue
                base = os.path.basename(rel)
                if base.startswith(".wh."):
                    wh = os.path.join(os.path.dirname(target), base[4:])
                    if os.path.lexists(wh):
                        if os.path.isdir(wh) and not os.path.islink(wh):
                            import shutil
                            shutil.rmtree(wh, ignore_errors=True)
                        else:
                            os.unlink(wh)
                    continue
                if member.isdir():
                    os.makedirs(target, exist_ok=True)
                elif member.issym():
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    if os.path.lexists(target):
                        os.unlink(target)
                    os.symlink(member.linkname, target)
                elif member.islnk():
                    link_rel = member.linkname.lstrip("./")
                    if link_rel.startswith("opt/devkitpro/"):
                        link_target = os.path.normpath(
                            os.path.join(dest_root, link_rel[len("opt/devkitpro/"):])
                        )
                        os.makedirs(os.path.dirname(target), exist_ok=True)
                        if os.path.lexists(target):
                            os.unlink(target)
                        os.link(link_target, target)
                elif member.isfile():
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    if os.path.lexists(target):
                        os.unlink(target)
                    src = tf.extractfile(member)
                    if src is not None:
                        with open(target, "wb") as out_f:
                            while True:
                                chunk = src.read(262144)
                                if not chunk:
                                    break
                                out_f.write(chunk)
                        os.chmod(target, member.mode & 0o777)
print("    devkitPro extraction complete.")
PY
    touch "${DEVKITPRO}/.rommulus-dkp-ready"
else
    echo "==> Reusing existing devkitPro toolchain in ${DEVKITPRO}"
fi

# Verify & build mbedTLS 2.28.8 with DTLS-SRTP + X509 cert generation for WebRTC streaming
NM_BIN="${DEVKITPRO}/devkitARM/bin/arm-none-eabi-nm"
if ! grep -q "mbedtls_ssl_conf_dtls_srtp_protection_profiles" < <("${NM_BIN}" "${DEVKITPRO}/portlibs/3ds/lib/libmbedtls.a" 2>/dev/null || true); then
    echo "==> Building 3ds-mbedtls ${MBEDTLS_VERSION} with DTLS-SRTP and X509 cert write"
    TMP_MBED="$(mktemp -d)"
    trap 'rm -rf "${TMP_MBED}"' EXIT
    curl -fsSL "https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v${MBEDTLS_VERSION}.tar.gz" \
        -o "${TMP_MBED}/mbedtls.tar.gz"
    # Pinned to exact devkitPro/pacman-packages commit so upstream master bumps never 404!
    curl -fsSL "https://raw.githubusercontent.com/devkitPro/pacman-packages/eb53bd49cb75a713e25f0bd6154209255e15d37c/3ds/mbedtls/mbedtls-${MBEDTLS_VERSION}.patch" \
        -o "${TMP_MBED}/mbedtls.patch"
    tar -xzf "${TMP_MBED}/mbedtls.tar.gz" -C "${TMP_MBED}"
    MBED_SRC="${TMP_MBED}/mbedtls-${MBEDTLS_VERSION}"
    patch -Np1 -d "${MBED_SRC}" -i "${TMP_MBED}/mbedtls.patch"
    for sym in \
        MBEDTLS_ENTROPY_HARDWARE_ALT \
        MBEDTLS_NO_PLATFORM_ENTROPY \
        MBEDTLS_CMAC_C \
        MBEDTLS_SSL_DTLS_SRTP \
        MBEDTLS_X509_CRT_WRITE_C \
        MBEDTLS_X509_CREATE_C \
        MBEDTLS_PK_WRITE_C \
        MBEDTLS_ASN1_WRITE_C; do
        python3 "${MBED_SRC}/scripts/config.py" -f "${MBED_SRC}/include/mbedtls/config.h" set "${sym}"
    done
    for sym in MBEDTLS_SELF_TEST MBEDTLS_TIMING_C; do
        python3 "${MBED_SRC}/scripts/config.py" -f "${MBED_SRC}/include/mbedtls/config.h" unset "${sym}"
    done
    # Prevent stock portlibs/3ds/include/mbedtls/config.h (pulled in via ZLIB_INCLUDE_DIRS)
    # from shadowing our patched ${MBED_SRC}/include/mbedtls/config.h during cold builds!
    rm -rf "${DEVKITPRO}/portlibs/3ds/include/mbedtls" "${DEVKITPRO}/portlibs/3ds/include/psa"
    DEVKITPRO="${DEVKITPRO}" cmake -G Ninja \
        -S "${MBED_SRC}" \
        -B "${TMP_MBED}/build" \
        -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/3DS.cmake" \
        -DCMAKE_INSTALL_PREFIX="${DEVKITPRO}/portlibs/3ds" \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_C_FLAGS="-I${MBED_SRC}/include -O3 -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -D__3DS__ -Wno-error" \
        -DZLIB_ROOT="${DEVKITPRO}/portlibs/3ds" \
        -DENABLE_ZLIB_SUPPORT=ON \
        -DENABLE_PROGRAMS=OFF \
        -DENABLE_TESTING=OFF
    cmake --build "${TMP_MBED}/build" -j"$(nproc)"
    cmake --install "${TMP_MBED}/build"
    grep -q "mbedtls_ssl_conf_dtls_srtp_protection_profiles" < <("${NM_BIN}" "${DEVKITPRO}/portlibs/3ds/lib/libmbedtls.a") || {
        echo "ERROR: libmbedtls.a missing DTLS-SRTP symbols!" >&2; exit 1;
    }
    grep -q "mbedtls_hardware_poll" < <("${NM_BIN}" "${DEVKITPRO}/portlibs/3ds/lib/libmbedcrypto.a") || {
        echo "ERROR: libmbedcrypto.a missing mbedtls_hardware_poll!" >&2; exit 1;
    }
    rm -rf "${TMP_MBED}"
    trap - EXIT
else
    echo "==> Reusing DTLS-SRTP enabled 3ds-mbedtls in ${DEVKITPRO}/portlibs/3ds"
fi

# Build decoder-only libwebpdecoder (v1.4.0) for compact WebP cover art decoding on 3DS
if [ ! -f "${DEVKITPRO}/portlibs/3ds/lib/libwebpdecoder.a" ] || [ ! -f "${DEVKITPRO}/portlibs/3ds/include/webp/decode.h" ]; then
    echo "==> Building 3ds-libwebpdecoder ${LIBWEBP_VERSION}"
    TMP_WEBP="$(mktemp -d)"
    trap 'rm -rf "${TMP_WEBP}"' EXIT
    curl -fsSL "https://github.com/webmproject/libwebp/archive/refs/tags/v${LIBWEBP_VERSION}.tar.gz" \
        -o "${TMP_WEBP}/libwebp.tar.gz"
    tar -xzf "${TMP_WEBP}/libwebp.tar.gz" -C "${TMP_WEBP}"
    WEBP_SRC="${TMP_WEBP}/libwebp-${LIBWEBP_VERSION}"
    DEVKITPRO="${DEVKITPRO}" cmake -G Ninja \
        -S "${WEBP_SRC}" \
        -B "${TMP_WEBP}/build" \
        -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/3DS.cmake" \
        -DCMAKE_INSTALL_PREFIX="${DEVKITPRO}/portlibs/3ds" \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS="-O2 -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -D__3DS__ -DWEBP_DISABLE_STATS" \
        -DBUILD_SHARED_LIBS=OFF \
        -DWEBP_USE_THREAD=OFF \
        -DWEBP_ENABLE_SIMD=OFF \
        -DWEBP_BUILD_ANIM_UTILS=OFF \
        -DWEBP_BUILD_CWEBP=OFF \
        -DWEBP_BUILD_DWEBP=OFF \
        -DWEBP_BUILD_GIF2WEBP=OFF \
        -DWEBP_BUILD_IMG2WEBP=OFF \
        -DWEBP_BUILD_VWEBP=OFF \
        -DWEBP_BUILD_WEBPINFO=OFF \
        -DWEBP_BUILD_LIBWEBPMUX=OFF \
        -DWEBP_BUILD_WEBPMUX=OFF \
        -DWEBP_BUILD_EXTRAS=OFF
    cmake --build "${TMP_WEBP}/build" --target webpdecoder -j"$(nproc)"
    install -d "${DEVKITPRO}/portlibs/3ds/lib" "${DEVKITPRO}/portlibs/3ds/include/webp"
    install -m 0644 "${TMP_WEBP}/build/libwebpdecoder.a" "${DEVKITPRO}/portlibs/3ds/lib/libwebpdecoder.a"
    install -m 0644 "${WEBP_SRC}/src/webp/decode.h" "${WEBP_SRC}/src/webp/types.h" "${DEVKITPRO}/portlibs/3ds/include/webp/"
    "${NM_BIN}" "${DEVKITPRO}/portlibs/3ds/lib/libwebpdecoder.a" | grep -c "WebPDecode" >/dev/null
    rm -rf "${TMP_WEBP}"
    trap - EXIT
else
    echo "==> Reusing 3ds-libwebpdecoder in ${DEVKITPRO}/portlibs/3ds"
fi

if [ ! -x "${TOOLS_DIR}/makerom" ]; then
    echo "==> Installing makerom v0.19.0 into ${TOOLS_DIR}"
    TMP_MR="$(mktemp -d)"
    curl -fsSL "https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-ubuntu_x86_64.zip" \
        -o "${TMP_MR}/makerom.zip"
    unzip -o "${TMP_MR}/makerom.zip" -d "${TMP_MR}"
    install -m 0755 "${TMP_MR}/makerom" "${TOOLS_DIR}/makerom"
    rm -rf "${TMP_MR}"
fi

if [ ! -x "${TOOLS_DIR}/bannertool" ]; then
    echo "==> Installing bannertool v1.2.3 into ${TOOLS_DIR}"
    TMP_BT="$(mktemp -d)"
    curl -fsSL "https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3-linux.tar.gz" \
        -o "${TMP_BT}/bannertool.tar.gz"
    tar -xzf "${TMP_BT}/bannertool.tar.gz" -C "${TMP_BT}"
    install -m 0755 "${TMP_BT}/bannertool-1.2.3-linux/bannertool" "${TOOLS_DIR}/bannertool"
    rm -rf "${TMP_BT}"
fi

echo "==> 3DS toolchain ready:"
"${DEVKITPRO}/devkitARM/bin/arm-none-eabi-gcc" --version | head -n 1
"${TOOLS_DIR}/makerom" --help 2>&1 | head -n 1 || true
ls -lh "${TOOLS_DIR}/makerom" "${TOOLS_DIR}/bannertool"
