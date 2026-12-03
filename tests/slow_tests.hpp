// A test that declares its own cost (G34).
//
// Some tests replay a real recorded battle for 8 000 to 25 000 ticks (`tests/data/g30`). They are
// the strongest behaviour check the suite has, and they are slow in every configuration that is
// slower than the plain Debug build. The suite is ONE binary (sharded into ctest tests, G41, but a
// shard is every Nth test, not a class), so no ctest label can tell these apart from the rest; the
// test itself says what it costs, and no stage of `tools/ci.sh` has to know a test's name.
//
//   PROTEKT_SLOW_TESTS unset, or anything but "0"   the slow tests RUN (the default: a developer
//                                                   running the binary by hand loses nothing)
//   PROTEKT_SLOW_TESTS=0                            they are SKIPPED, each with its reason
//
// `tools/ci.sh` sets it to 0 where a stage buys little from them (the fast tier, tsan, release) and
// COUNTS the skips out of gtest's XML report, so a green gate states how much it did not run.
#pragma once

#include <gtest/gtest.h>

#include <cstdlib>
#include <string_view>

namespace protekt::testing_support {

/// True unless the environment says `PROTEKT_SLOW_TESTS=0`.
[[nodiscard]] inline bool slow_tests_enabled() {
    // NOLINTNEXTLINE(concurrency-mt-unsafe) -- read once per test, single-threaded runner.
    const char* const value = std::getenv("PROTEKT_SLOW_TESTS");
    return value == nullptr || std::string_view{value} != "0";
}

} // namespace protekt::testing_support

/// First line of a slow test. The message is what `tools/ci.sh` prints as the reason.
#define PROTEKT_SLOW_TEST()                                                                        \
    if (::protekt::testing_support::slow_tests_enabled()) {                                        \
    } else                                                                                         \
        GTEST_SKIP() << "PROTEKT_SLOW_TESTS=0: long replay of a recorded battle"
