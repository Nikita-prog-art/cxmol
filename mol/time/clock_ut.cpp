#include <mol/time/clock.h>

#include <std/tst/ut.h>

using namespace stl;

STD_TEST_SUITE(MemTime) {

    STD_TEST(ClockIsMonotonic) {
        const u64 first = cx::nowUs();
        const u64 second = cx::nowUs();
        STD_INSIST(first > 0);
        STD_INSIST(second >= first);
    }

    STD_TEST(DeadlineSentinelsDiffer) {
        STD_INSIST(cx::noWaitUs == 0);
        STD_INSIST(cx::foreverUs > cx::nowUs());
        STD_INSIST(cx::foreverUs != cx::noWaitUs);
    }
}
