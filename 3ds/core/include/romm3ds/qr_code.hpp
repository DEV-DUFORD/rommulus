#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace romm3ds {

// Minimal self-contained QR Code generator (Byte mode, ECC Level L, Versions 1..10)
// Used on the 3DS top screen for RomM 5.1+ Phone-Assisted QR / OIDC Sign-In.
struct QrMatrix {
    int size = 0; // width == height (21 + 4*(version-1))
    std::vector<uint8_t> modules; // 1 = dark, 0 = light

    bool at(int x, int y) const {
        if (x < 0 || y < 0 || x >= size || y >= size) return false;
        return modules[static_cast<size_t>(y * size + x)] != 0;
    }
};

// Encodes UTF-8 text (up to ~271 bytes) into a scannable QR code matrix.
bool encodeQrCode(const std::string& text, QrMatrix& outMatrix);

} // namespace romm3ds
