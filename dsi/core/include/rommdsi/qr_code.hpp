#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rommdsi {

struct QrMatrix {
    int size = 0;
    std::vector<uint8_t> modules; // 1 = dark, 0 = light

    bool at(int x, int y) const {
        if (x < 0 || y < 0 || x >= size || y >= size) return false;
        return modules[static_cast<size_t>(y * size + x)] != 0;
    }
};

QrMatrix generateQrCode(const std::string& text);

} // namespace rommdsi
