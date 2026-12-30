#pragma once

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

namespace wce::test {

inline int gFailures = 0;

#define WCE_EXPECT_TRUE(cond) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " expected TRUE: " #cond "\n"; \
            ++wce::test::gFailures; \
        } \
    } while (0)

#define WCE_EXPECT_EQ(a, b) \
    do { \
        auto _a = (a); auto _b = (b); \
        if (!(_a == _b)) { \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " expected " #a " == " #b \
                      << " (" << _a << " vs " << _b << ")\n"; \
            ++wce::test::gFailures; \
        } \
    } while (0)

#define WCE_EXPECT_NEAR(a, b, eps) \
    do { \
        double _a = static_cast<double>(a); double _b = static_cast<double>(b); \
        if (std::abs(_a - _b) > (eps)) { \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " expected " #a " ~= " #b \
                      << " (" << _a << " vs " << _b << ")\n"; \
            ++wce::test::gFailures; \
        } \
    } while (0)

} // namespace wce::test
