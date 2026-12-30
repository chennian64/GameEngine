#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace wce {

class BinaryWriter {
public:
    template <typename T>
    requires std::is_trivially_copyable_v<T>
    void write(const T& val) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(&val);
        buf_.insert(buf_.end(), bytes, bytes + sizeof(T));
    }

    void writeBytes(std::span<const uint8_t> data) {
        buf_.insert(buf_.end(), data.begin(), data.end());
    }

    void writeString(std::string_view sv) {
        write<uint32_t>(static_cast<uint32_t>(sv.size()));
        const auto* bytes = reinterpret_cast<const uint8_t*>(sv.data());
        buf_.insert(buf_.end(), bytes, bytes + sv.size());
    }

    const std::vector<uint8_t>& buffer() const noexcept { return buf_; }
    std::vector<uint8_t> takeBuffer() noexcept { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
};

class BinaryReader {
public:
    explicit BinaryReader(std::span<const uint8_t> data) noexcept : data_(data) {}

    template <typename T>
    requires std::is_trivially_copyable_v<T>
    bool read(T& out) noexcept {
        // Subtract instead of adding: pos_ + sizeof(T) can wrap for huge lengths.
        if (pos_ > data_.size() || sizeof(T) > data_.size() - pos_) return false;
        std::memcpy(&out, data_.data() + pos_, sizeof(T));
        pos_ += sizeof(T);
        return true;
    }

    bool readBytes(uint8_t* dst, std::size_t len) noexcept {
        if (pos_ > data_.size() || len > data_.size() - pos_) return false;
        if (len > 0) std::memcpy(dst, data_.data() + pos_, len);
        pos_ += len;
        return true;
    }

    bool readString(std::string& out) {
        uint32_t len = 0;
        if (!read(len)) return false;
        if (len > data_.size() - pos_) return false;
        out.assign(reinterpret_cast<const char*>(data_.data() + pos_), len);
        pos_ += len;
        return true;
    }

    std::size_t remaining() const noexcept { return data_.size() - pos_; }
    std::size_t offset() const noexcept { return pos_; }
    bool ok() const noexcept { return pos_ <= data_.size(); }

private:
    std::span<const uint8_t> data_;
    std::size_t pos_ = 0;
};

} // namespace wce
