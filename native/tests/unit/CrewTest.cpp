#include "core/Crew.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using xgu::Crew;

TEST(CrewTest, EveryPartIsDoneOnceHoweverManyThereAre) {
    Crew crew(3);
    for (int round = 0; round < 2000; ++round) {
        const int parts = round % 9;
        std::vector<std::atomic<int>> done(static_cast<size_t>(parts));
        crew.run(parts, [&done](int part) { ++done[static_cast<size_t>(part)]; });
        for (int part = 0; part < parts; ++part) {
            ASSERT_EQ(done[static_cast<size_t>(part)], 1) << "part " << part << " of " << parts << ", round " << round;
        }
    }
}

TEST(CrewTest, TheHelpersHelp) {
    Crew crew(1);
    std::atomic<int> atWork{0};
    // Each part waits for the other, which one thread alone would do for ever.
    crew.run(2, [&atWork](int) {
        ++atWork;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (atWork < 2 && std::chrono::steady_clock::now() < end) {
            std::this_thread::yield();
        }
    });
    EXPECT_EQ(atWork, 2);
}

TEST(CrewTest, WithoutHelpersTheCallerDoesItAll) {
    Crew crew(0);
    EXPECT_EQ(crew.size(), 1);
    std::set<std::thread::id> threads;
    crew.run(4, [&threads](int) { threads.insert(std::this_thread::get_id()); });
    EXPECT_EQ(threads, std::set<std::thread::id>{std::this_thread::get_id()});
}

TEST(CrewTest, AnExceptionComesOutWhereTheWorkWasGivenAndTheRestIsDone) {
    Crew crew(3);
    for (int round = 0; round < 200; ++round) {
        std::atomic<int> done{0};
        std::string message;
        try {
            crew.run(8, [&done](int part) {
                if (part == 3) {
                    throw std::runtime_error("part 3");
                }
                ++done;
            });
        } catch (const std::runtime_error& error) {
            message = error.what();
        }
        ASSERT_EQ(message, "part 3");
        ASSERT_EQ(done, 7);
        crew.run(1, [&done](int) { ++done; }); // which has nothing to do with it any more
        ASSERT_EQ(done, 8);
    }
}
