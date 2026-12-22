#pragma once

#include <cstdio>

inline int& TestFailures() {
    static int failures = 0;
    return failures;
}

inline void Check(bool condition, const char* name) {
    if (condition) {
        std::printf("[PASS] %s\n", name);
    } else {
        ++TestFailures();
        std::printf("[FAIL] %s\n", name);
    }
}

inline int FinishTests(const char* suite) {
    if (TestFailures() == 0) {
        std::printf("%s: all checks passed\n", suite);
        return 0;
    }
    std::printf("%s: %d check(s) failed\n", suite, TestFailures());
    return 1;
}
