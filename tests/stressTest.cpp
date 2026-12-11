#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
#include "concurrency/threadPool.h"
#include "index/invertedIndex.h"
#include "indexing/indexBuilder.h"
#include "search/searchService.h"

using namespace std;

// Стрес-тести запускають багато потоків одночасно, щоб перевірити синхронізацію
// під навантаженням. Найкорисніші вони у збірці з ThreadSanitizer (ENABLE_TSAN=ON):
// там гонка даних видно навіть тоді, коли результат випадково вийшов правильним.
// Цикли обмежені часом, а не кількістю повторів, бо під TSan код у рази повільніший.

class StressTest : public ::testing::Test {
protected:
    string dataDir;

    void SetUp() override {
        string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
        dataDir = (filesystem::temp_directory_path() / ("stressTest_" + name + "_" + to_string(getpid()))).string();
        filesystem::remove_all(dataDir);
        filesystem::create_directories(dataDir);

        vector<string> words = {"whale", "ship", "sea", "captain", "harpoon", "storm", "island", "sail"};
        for (int doc = 0; doc < 40; doc++) {
            string text;
            for (int i = 0; i < 400; i++) {
                text += words[(doc * 5 + i * i) % words.size()] + " ";
            }
            ofstream file(filesystem::path(dataDir) / ("book" + to_string(100 + doc) + ".txt"));
            file << text;
        }
    }

    void TearDown() override {
        filesystem::remove_all(dataDir);
    }
};

static vector<string> resultIds(const SearchOutcome& outcome) {
    vector<string> ids;
    for (int i = 0; i < (int)outcome.results.size(); i++) {
        ids.push_back(outcome.results[i].docId);
    }
    return ids;
}

static bool timeIsUp(chrono::steady_clock::time_point deadline) {
    return chrono::steady_clock::now() >= deadline;
}

// Багато пошуків одночасно читають готовий індекс і мають отримувати однакові відповіді.
TEST_F(StressTest, ManyConcurrentSearchesGiveSameResults) {
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);
    vector<string> expected = resultIds(service.search("whale harpoon", {"storm"}, 10));
    ASSERT_FALSE(expected.empty());

    atomic<int> searches{0};
    atomic<int> wrong{0};
    chrono::steady_clock::time_point deadline = chrono::steady_clock::now() + chrono::milliseconds(300);
    vector<thread> clients;
    for (int t = 0; t < 16; t++) {
        clients.emplace_back([&] {
            while (!timeIsUp(deadline)) {
                SearchOutcome outcome = service.search("whale harpoon", {"storm"}, 10);
                if (!outcome.ready || resultIds(outcome) != expected) {
                    wrong++;
                }
                searches++;
            }
        });
    }
    for (int t = 0; t < (int)clients.size(); t++) {
        clients[t].join();
    }

    EXPECT_GT(searches, 16);
    EXPECT_EQ(wrong, 0);
}

// Пошуки йдуть під час постійних перебудов. Кожен пошук має отримати
// або "індекс не готовий", або повний правильний результат, і ніколи
// не читати індекс, який саме очищається або заповнюється.
TEST_F(StressTest, SearchesDuringRepeatedRebuildsSeeOnlyCompleteIndex) {
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);
    vector<string> expected = resultIds(service.search("captain sail", {}, 10));
    ASSERT_FALSE(expected.empty());

    atomic<bool> stop{false};
    atomic<int> readySearches{0};
    atomic<int> rejectedSearches{0};
    atomic<int> wrong{0};
    vector<thread> clients;
    for (int t = 0; t < 6; t++) {
        clients.emplace_back([&] {
            while (!stop) {
                SearchOutcome outcome = service.search("captain sail", {}, 10);
                if (!outcome.ready) {
                    rejectedSearches++;
                } else if (resultIds(outcome) != expected) {
                    wrong++;
                } else {
                    readySearches++;
                }
            }
        });
    }

    int rebuilds = 0;
    for (int i = 0; i < 5; i++) {
        if (builder.build(4).started) {
            rebuilds++;
        }
    }
    stop = true;
    for (int t = 0; t < (int)clients.size(); t++) {
        clients[t].join();
    }

    EXPECT_EQ(rebuilds, 5);
    EXPECT_EQ(wrong, 0);
    EXPECT_GT(readySearches, 0);
    EXPECT_EQ(index.getState(), IndexState::Ready);
}

// Побудова має завершитись, навіть коли пошуки йдуть без перерви
// (захист від голодування письменника в tryLockForReading).
TEST_F(StressTest, BuildFinishesUnderContinuousSearchLoad) {
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    atomic<bool> stop{false};
    vector<thread> clients;
    for (int t = 0; t < 8; t++) {
        clients.emplace_back([&] {
            while (!stop) {
                service.search("whale", {}, 10);
            }
        });
    }

    chrono::steady_clock::time_point start = chrono::steady_clock::now();
    BuildResult result = builder.build(4);
    int seconds = (int)chrono::duration_cast<chrono::seconds>(chrono::steady_clock::now() - start).count();
    stop = true;
    for (int t = 0; t < (int)clients.size(); t++) {
        clients[t].join();
    }

    EXPECT_TRUE(result.started);
    EXPECT_LT(seconds, 10);
}

// Кілька потоків одночасно намагаються запустити побудову (як кілька POST /api/index).
// CAS пропускає лише одну побудову за раз, решта відразу отримують відмову (409).
TEST_F(StressTest, ConcurrentBuildRequestsDoNotOverlap) {
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);

    atomic<bool> go{false};
    atomic<int> started{0};
    atomic<int> rejected{0};
    vector<thread> requests;
    for (int t = 0; t < 8; t++) {
        requests.emplace_back([&] {
            while (!go) {
                this_thread::yield();
            }
            if (builder.build(2).started) {
                started++;
            } else {
                rejected++;
            }
        });
    }
    go = true;
    for (int t = 0; t < (int)requests.size(); t++) {
        requests[t].join();
    }

    EXPECT_GE(started, 1);
    EXPECT_GE(rejected, 1);
    EXPECT_EQ(started + rejected, 8);
    EXPECT_EQ(index.getState(), IndexState::Ready);
    EXPECT_EQ(index.documentCount(), 40);
    EXPECT_EQ(builder.stats().documents, 40);
}

// Кілька потоків кладуть задачі й чекають waitIdle одночасно.
TEST(ThreadPoolStress, ManyProducersWaitingTogether) {
    ThreadPool pool(4);
    atomic<int> counter{0};
    vector<thread> producers;

    for (int p = 0; p < 4; p++) {
        producers.emplace_back([&pool, &counter] {
            for (int round = 0; round < 20; round++) {
                for (int i = 0; i < 50; i++) {
                    pool.submit([&counter] { counter++; });
                }
                pool.waitIdle();
            }
        });
    }
    for (int p = 0; p < (int)producers.size(); p++) {
        producers[p].join();
    }
    pool.waitIdle();

    EXPECT_EQ(counter, 4 * 20 * 50);
    EXPECT_EQ(pool.completedCount(), 4 * 20 * 50);
}
