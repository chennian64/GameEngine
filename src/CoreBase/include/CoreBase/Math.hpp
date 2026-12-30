#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstdint>

namespace wce {

// Deterministic Q16.16 fixed-point type available for strict cross-platform lockstep math
struct Fixed32_16 {
    int32_t raw = 0;
    static constexpr int kShift = 16;
    static constexpr int32_t kOne = 1 << kShift;

    constexpr Fixed32_16() noexcept = default;
    constexpr explicit Fixed32_16(int32_t r, bool) noexcept : raw(r) {}
    constexpr Fixed32_16(int32_t v) noexcept : raw(Saturate(static_cast<int64_t>(v) * kOne)) {}
    constexpr Fixed32_16(float f) noexcept : raw(FromReal(static_cast<double>(f))) {}
    constexpr Fixed32_16(double d) noexcept : raw(FromReal(d)) {}

    constexpr float toFloat() const noexcept { return static_cast<float>(raw) / static_cast<float>(kOne); }
    constexpr double toDouble() const noexcept { return static_cast<double>(raw) / static_cast<double>(kOne); }

    constexpr Fixed32_16 operator+(Fixed32_16 o) const noexcept {
        return Fixed32_16(Saturate(static_cast<int64_t>(raw) + o.raw), true);
    }
    constexpr Fixed32_16 operator-(Fixed32_16 o) const noexcept {
        return Fixed32_16(Saturate(static_cast<int64_t>(raw) - o.raw), true);
    }
    constexpr Fixed32_16 operator-() const noexcept {
        return Fixed32_16(raw == INT32_MIN ? INT32_MAX : -raw, true);
    }
    constexpr Fixed32_16 operator*(Fixed32_16 o) const noexcept {
        // Round to nearest before the shift and saturate: the raw product overflows int32 easily.
        const int64_t product = static_cast<int64_t>(raw) * o.raw;
        return Fixed32_16(Saturate((product + (int64_t{1} << (kShift - 1))) >> kShift), true);
    }
    constexpr Fixed32_16 operator/(Fixed32_16 o) const noexcept {
        if (o.raw == 0) return Fixed32_16(0, true);
        return Fixed32_16(Saturate((static_cast<int64_t>(raw) << kShift) / o.raw), true);
    }
    constexpr auto operator<=>(const Fixed32_16&) const noexcept = default;

private:
    static constexpr int32_t Saturate(int64_t v) noexcept {
        if (v > INT32_MAX) return INT32_MAX;
        if (v < INT32_MIN) return INT32_MIN;
        return static_cast<int32_t>(v);
    }
    static constexpr int32_t FromReal(double d) noexcept {
        if (!(d == d)) return 0; // NaN
        const double scaled = d * static_cast<double>(kOne);
        if (scaled >= static_cast<double>(INT32_MAX)) return INT32_MAX;
        if (scaled <= static_cast<double>(INT32_MIN)) return INT32_MIN;
        return static_cast<int32_t>(scaled < 0.0 ? scaled - 0.5 : scaled + 0.5);
    }
};

using SimReal = float;
constexpr SimReal kPi = 3.14159265358979323846f;
constexpr int kFixedTickHz = 30;
constexpr SimReal kFixedDt = 1.0f / static_cast<SimReal>(kFixedTickHz);

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    constexpr Vec2 operator+(Vec2 o) const noexcept { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const noexcept { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator-() const noexcept { return {-x, -y}; }
    constexpr Vec2 operator*(float s) const noexcept { return {x * s, y * s}; }
    constexpr Vec2 operator/(float s) const noexcept { return s != 0.0f ? Vec2{x / s, y / s} : Vec2{}; }
    constexpr Vec2& operator+=(Vec2 o) noexcept { x += o.x; y += o.y; return *this; }
    constexpr Vec2& operator-=(Vec2 o) noexcept { x -= o.x; y -= o.y; return *this; }
    constexpr bool operator==(Vec2 o) const noexcept { return x == o.x && y == o.y; }
    constexpr bool operator!=(Vec2 o) const noexcept { return !(*this == o); }
    constexpr float lengthSq() const noexcept { return x * x + y * y; }
    float length() const noexcept { return std::sqrt(lengthSq()); }
    Vec2 normalized() const noexcept {
        float l = length();
        return l > 1e-6f ? Vec2{x / l, y / l} : Vec2{0.0f, 0.0f};
    }
    static constexpr float dot(Vec2 a, Vec2 b) noexcept { return a.x * b.x + a.y * b.y; }
    static float distance(Vec2 a, Vec2 b) noexcept { return (a - b).length(); }
    static constexpr float distanceSq(Vec2 a, Vec2 b) noexcept { return (a - b).lengthSq(); }
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    constexpr Vec3 operator+(Vec3 o) const noexcept { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(Vec3 o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator*(float s) const noexcept { return {x * s, y * s, z * s}; }
    constexpr float lengthSq() const noexcept { return x * x + y * y + z * z; }
    float length() const noexcept { return std::sqrt(lengthSq()); }
    Vec3 normalized() const noexcept {
        float l = length();
        return l > 1e-6f ? Vec3{x / l, y / l, z / l} : Vec3{};
    }
    static constexpr float dot(Vec3 a, Vec3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static constexpr Vec3 cross(Vec3 a, Vec3 b) noexcept {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
};

struct Color4 {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

struct Rect {
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;

    constexpr bool contains(Vec2 p) const noexcept {
        return p.x >= minX && p.x <= maxX && p.y >= minY && p.y <= maxY;
    }
    constexpr Vec2 center() const noexcept {
        return {(minX + maxX) * 0.5f, (minY + maxY) * 0.5f};
    }
};

// Column-major 4x4 matrix for OpenGL rendering
struct Mat4 {
    std::array<float, 16> m{};

    static Mat4 identity() noexcept {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }

    static Mat4 perspective(float fovRad, float aspect, float zNear, float zFar) noexcept {
        Mat4 r{};
        float f = 1.0f / std::tan(fovRad * 0.5f);
        r.m[0] = f / std::max(aspect, 0.001f);
        r.m[5] = f;
        r.m[10] = (zFar + zNear) / (zNear - zFar);
        r.m[11] = -1.0f;
        r.m[14] = (2.0f * zFar * zNear) / (zNear - zFar);
        return r;
    }

    static Mat4 ortho(float left, float right, float bottom, float top, float zNear, float zFar) noexcept {
        Mat4 r = identity();
        r.m[0] = 2.0f / (right - left);
        r.m[5] = 2.0f / (top - bottom);
        r.m[10] = -2.0f / (zFar - zNear);
        r.m[12] = -(right + left) / (right - left);
        r.m[13] = -(top + bottom) / (top - bottom);
        r.m[14] = -(zFar + zNear) / (zFar - zNear);
        return r;
    }

    static Mat4 lookAt(Vec3 eye, Vec3 center, Vec3 up) noexcept {
        Vec3 f = (center - eye).normalized();
        Vec3 s = Vec3::cross(f, up).normalized();
        Vec3 u = Vec3::cross(s, f);
        Mat4 r = identity();
        r.m[0] = s.x;  r.m[4] = s.y;  r.m[8]  = s.z;  r.m[12] = -Vec3::dot(s, eye);
        r.m[1] = u.x;  r.m[5] = u.y;  r.m[9]  = u.z;  r.m[13] = -Vec3::dot(u, eye);
        r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z; r.m[14] = Vec3::dot(f, eye);
        return r;
    }

    static Mat4 translate(Vec3 t) noexcept {
        Mat4 r = identity();
        r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
        return r;
    }

    static Mat4 scale(Vec3 s) noexcept {
        Mat4 r = identity();
        r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z;
        return r;
    }

    static Mat4 rotateX(float rad) noexcept {
        Mat4 r = identity();
        float c = std::cos(rad);
        float s = std::sin(rad);
        r.m[5] = c;  r.m[9]  = -s;
        r.m[6] = s;  r.m[10] = c;
        return r;
    }

    static Mat4 rotateY(float rad) noexcept {
        Mat4 r = identity();
        float c = std::cos(rad);
        float s = std::sin(rad);
        r.m[0] = c;  r.m[8] = s;
        r.m[2] = -s; r.m[10] = c;
        return r;
    }

    static Mat4 rotateZ(float rad) noexcept {
        Mat4 r = identity();
        float c = std::cos(rad);
        float s = std::sin(rad);
        r.m[0] = c; r.m[4] = -s;
        r.m[1] = s; r.m[5] = c;
        return r;
    }

    Mat4 operator*(const Mat4& b) const noexcept {
        Mat4 r{};
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    sum += m[k * 4 + row] * b.m[col * 4 + k];
                }
                r.m[col * 4 + row] = sum;
            }
        }
        return r;
    }
};

// Deterministic Xoshiro256** PRNG seeded via SplitMix64 (zero platform variance)
class DeterministicRng {
public:
    explicit DeterministicRng(uint64_t seed = 0x57434532303236ULL) noexcept { reseed(seed); }

    void reseed(uint64_t seed) noexcept {
        uint64_t z = seed;
        for (auto& s : state_) {
            z += 0x9E3779B97F4A7C15ULL;
            uint64_t x = z;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
            s = x ^ (x >> 31);
        }
    }

    uint64_t nextU64() noexcept {
        const uint64_t result = rotl(state_[1] * 5, 7) * 9;
        const uint64_t t = state_[1] << 17;
        state_[2] ^= state_[0];
        state_[3] ^= state_[1];
        state_[1] ^= state_[2];
        state_[0] ^= state_[3];
        state_[2] ^= t;
        state_[3] = rotl(state_[3], 45);
        return result;
    }

    float nextFloat01() noexcept {
        return static_cast<float>(nextU64() >> 40) * (1.0f / 16777216.0f);
    }

    float nextRange(float lo, float hi) noexcept {
        return lo + (hi - lo) * nextFloat01();
    }

    int32_t nextInt(int32_t lo, int32_t hi) noexcept {
        if (hi <= lo) return lo;
        // Widen first: hi - lo overflows int32 for wide ranges. Rejection sampling avoids the
        // modulo bias plain `% span` produces whenever span is not a power of two.
        const uint64_t span = static_cast<uint64_t>(static_cast<int64_t>(hi) - static_cast<int64_t>(lo)) + 1ULL;
        const uint64_t threshold = (0ULL - span) % span;
        uint64_t v = nextU64();
        while (v < threshold) v = nextU64();
        return static_cast<int32_t>(static_cast<int64_t>(lo) + static_cast<int64_t>(v % span));
    }

    uint64_t stateHash() const noexcept {
        uint64_t h = 14695981039346656037ULL;
        for (uint64_t s : state_) {
            h ^= s;
            h *= 1099511628211ULL;
        }
        return h;
    }

private:
    static constexpr uint64_t rotl(uint64_t x, int k) noexcept {
        return (x << k) | (x >> (64 - k));
    }
    std::array<uint64_t, 4> state_{};
};

inline float LerpAngle(float a, float b, float t) noexcept {
    // Shortest signed delta in [-pi, pi): plain fmod keeps its sign, so fold once into range.
    float diff = std::fmod(b - a, 2.0f * kPi);
    if (diff > kPi) diff -= 2.0f * kPi;
    else if (diff < -kPi) diff += 2.0f * kPi;
    return a + diff * t;
}

// Rate-limited turn: rotate `current` toward `desired` by at most maxDeltaRad (shortest arc).
// Gives units a real turn speed instead of snapping to the target facing in one tick.
inline float TurnTowardAngle(float current, float desired, float maxDeltaRad) noexcept {
    const float target = LerpAngle(current, desired, 1.0f);
    const float diff = target - current;
    if (std::fabs(diff) <= maxDeltaRad) return target;
    return current + std::copysign(maxDeltaRad, diff);
}

} // namespace wce
