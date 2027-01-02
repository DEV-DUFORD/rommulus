#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace rommpsp {

class Md5Hasher {
public:
    Md5Hasher();
    void update(const uint8_t* data, size_t len);
    void update(const std::string& str);
    std::array<uint8_t, 16> finalize();
    std::string finalizeHex();

    static std::string hashHex(const uint8_t* data, size_t len);
    static std::string hashHex(const std::string& str);
    static std::string hashFileHex(const std::string& filePath);

private:
    void transform(const uint8_t block[64]);
    uint32_t state_[4];
    uint64_t bitCount_;
    uint8_t buffer_[64];
};

class Sha256Hasher {
public:
    Sha256Hasher();
    void update(const uint8_t* data, size_t len);
    std::array<uint8_t, 32> finalize();
    std::string finalizeHex();

    static std::array<uint8_t, 32> hash(const uint8_t* data, size_t len);
    static std::string hashHex(const uint8_t* data, size_t len);

private:
    void transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bitCount_;
    uint8_t buffer_[64];
};

std::string base64Encode(const uint8_t* data, size_t len);
std::string base64Encode(const std::string& input);
std::string bytesToHex(const uint8_t* data, size_t len);

} // namespace rommpsp
