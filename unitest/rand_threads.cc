#include "co/unitest.h"
#include "co/rand.h"
#include <thread>

namespace test {

DEF_test(rand_threads) {
    DEF_case(first_use) {
        uint32 values[4] = {};
        std::thread workers[4];
        for (int i = 0; i < 4; ++i) {
            workers[i] = std::thread([&, i] { values[i] = co::rand(); });
        }
        for (auto& worker : workers) worker.join();
        for (auto value : values) {
            EXPECT_GT(value, 0u);
            EXPECT_LT(value, 0x7fffffffu);
        }
    }

    DEF_case(charset) {
        auto check = [](const char* range, char expected, bool& ok) {
            const co::string sample(17, expected);
            ok = co::randstr(range, 17) == sample && co::randstr(range, 17) == sample;
        };
        bool a = false, b = false;
        std::thread first([&] { check("a-a", 'a', a); });
        std::thread second([&] { check("0-0", '0', b); });
        first.join();
        second.join();
        EXPECT(a);
        EXPECT(b);
    }
}

} // test
