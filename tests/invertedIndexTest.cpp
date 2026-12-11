#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>
#include "index/invertedIndex.h"
#include "index/postingList.h"
#include "index/shard.h"
#include "index/termHash.h"

using namespace std;

static void addTerm(InvertedIndex& index, const string& term, int docId, int tf) {
    index.addPosting(term, termHash(term), docId, tf);
}

static const PostingList* findTerm(const InvertedIndex& index, const string& term) {
    return index.find(term, termHash(term));
}

// Чекає, поки умова стане істинною, але не довше за тайм-аут,
// щоб зламаний код давав червоний тест, а не зависання.
template <typename Condition>
static bool waitFor(Condition condition) {
    chrono::steady_clock::time_point deadline = chrono::steady_clock::now() + chrono::seconds(2);
    while (!condition()) {
        if (chrono::steady_clock::now() > deadline) {
            return false;
        }
        this_thread::sleep_for(chrono::milliseconds(1));
    }
    return true;
}

TEST(PostingList, StoresPostingsInOrderOfAdding) {
    PostingList list;

    list.add(3, 5);
    list.add(1, 2);

    ASSERT_EQ(list.size(), 2);
    EXPECT_EQ(list.get(0).docId, 3);
    EXPECT_EQ(list.get(0).tf, 5);
    EXPECT_EQ(list.get(1).docId, 1);
    EXPECT_EQ(list.get(1).tf, 2);
}

TEST(Shard, CollectsPostingsOfSameTermInOneList) {
    Shard shard;
    unsigned int hash = termHash("whale");

    shard.addPosting("whale", hash, 0, 3);
    shard.addPosting("whale", hash, 1, 7);

    const PostingList* list = shard.find("whale", hash);
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->size(), 2);
    EXPECT_EQ(shard.termCount(), 1);
    EXPECT_EQ(shard.lockCount(), 2);
}

TEST(Shard, ClearRemovesEverything) {
    Shard shard;
    shard.addPosting("whale", termHash("whale"), 0, 3);

    shard.clear();

    EXPECT_EQ(shard.find("whale", termHash("whale")), nullptr);
    EXPECT_EQ(shard.termCount(), 0);
    EXPECT_EQ(shard.lockCount(), 0);
}

TEST(InvertedIndex, NewIndexIsEmptyAndNotReadable) {
    InvertedIndex index;

    EXPECT_EQ(index.getState(), IndexState::Empty);
    EXPECT_EQ(index.documentCount(), 0);
    EXPECT_EQ(index.termCount(), 0);
    EXPECT_FALSE(index.tryLockForReading().owns_lock());
}

TEST(InvertedIndex, ShardCountIsRoundedUpToPowerOfTwo) {
    InvertedIndex byDefault;
    InvertedIndex one(1);
    InvertedIndex three(3);
    InvertedIndex fifty(50);

    EXPECT_EQ(byDefault.shardCount(), 64);
    EXPECT_EQ(one.shardCount(), 1);
    EXPECT_EQ(three.shardCount(), 4);
    EXPECT_EQ(fifty.shardCount(), 64);
}

TEST(InvertedIndex, BeginBuildStoresDocumentPaths) {
    InvertedIndex index;

    ASSERT_TRUE(index.beginBuild({"/data/a.txt", "/data/b.txt"}));

    EXPECT_EQ(index.getState(), IndexState::Building);
    EXPECT_EQ(index.documentCount(), 2);
    EXPECT_EQ(index.documentPath(1), "/data/b.txt");
    index.finishBuild(true);
}

// CAS не дає запустити другу побудову, поки йде перша.
TEST(InvertedIndex, SecondBuildIsRejectedWhileBuilding) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));

    EXPECT_FALSE(index.beginBuild({"/data/b.txt"}));
    EXPECT_EQ(index.getState(), IndexState::Building);
    EXPECT_EQ(index.documentPath(0), "/data/a.txt");
    index.finishBuild(true);
}

TEST(InvertedIndex, CannotBeReadWhileBuilding) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));
    addTerm(index, "whale", 0, 3);

    EXPECT_FALSE(index.tryLockForReading().owns_lock());
    index.finishBuild(true);
}

TEST(InvertedIndex, FindsPostingsAfterSuccessfulBuild) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt", "/data/b.txt"}));
    addTerm(index, "whale", 0, 3);
    addTerm(index, "whale", 1, 1);
    addTerm(index, "ship", 1, 2);
    index.finishBuild(true);

    shared_lock<shared_mutex> lock = index.tryLockForReading();
    ASSERT_TRUE(lock.owns_lock());
    EXPECT_EQ(index.getState(), IndexState::Ready);
    EXPECT_EQ(index.termCount(), 2);

    const PostingList* whale = findTerm(index, "whale");
    ASSERT_NE(whale, nullptr);
    EXPECT_EQ(whale->size(), 2);

    const PostingList* ship = findTerm(index, "ship");
    ASSERT_NE(ship, nullptr);
    ASSERT_EQ(ship->size(), 1);
    EXPECT_EQ(ship->get(0).docId, 1);
    EXPECT_EQ(ship->get(0).tf, 2);

    EXPECT_EQ(findTerm(index, "sea"), nullptr);
}

TEST(InvertedIndex, FailedBuildLeavesIndexEmpty) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));
    addTerm(index, "whale", 0, 3);

    index.finishBuild(false);

    EXPECT_EQ(index.getState(), IndexState::Empty);
    EXPECT_EQ(index.documentCount(), 0);
    EXPECT_EQ(index.termCount(), 0);
    EXPECT_EQ(findTerm(index, "whale"), nullptr);
    EXPECT_FALSE(index.tryLockForReading().owns_lock());
}

TEST(InvertedIndex, RebuildReplacesOldData) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));
    addTerm(index, "whale", 0, 3);
    index.finishBuild(true);

    ASSERT_TRUE(index.beginBuild({"/data/b.txt", "/data/c.txt"}));
    addTerm(index, "ship", 1, 2);
    index.finishBuild(true);

    EXPECT_EQ(index.documentCount(), 2);
    EXPECT_EQ(findTerm(index, "whale"), nullptr);
    EXPECT_NE(findTerm(index, "ship"), nullptr);
}

// Кілька пошуків можуть читати індекс одночасно: замок спільний.
TEST(InvertedIndex, ReadersShareTheLock) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));
    index.finishBuild(true);

    atomic<int> holding{0};
    atomic<int> met{0};
    vector<thread> readers;
    for (int i = 0; i < 2; i++) {
        readers.emplace_back([&index, &holding, &met] {
            shared_lock<shared_mutex> lock = index.tryLockForReading();
            if (!lock.owns_lock()) {
                return;
            }
            holding++;
            if (waitFor([&holding] { return holding == 2; })) {
                met++;
            }
        });
    }
    for (int i = 0; i < (int)readers.size(); i++) {
        readers[i].join();
    }

    EXPECT_EQ(met, 2);
}

// Перебудова чекає, поки поточний пошук відпустить замок, а нові пошуки
// в цей час одразу отримують відмову (стан уже Building), а не стають у чергу.
TEST(InvertedIndex, RebuildWaitsForActiveReaderAndBlocksNewOnes) {
    InvertedIndex index;
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));
    addTerm(index, "whale", 0, 3);
    index.finishBuild(true);

    atomic<bool> readerHolds{false};
    atomic<bool> readerReleased{false};
    atomic<bool> newReaderRejected{false};

    thread reader([&index, &readerHolds, &readerReleased] {
        shared_lock<shared_mutex> lock = index.tryLockForReading();
        readerHolds = true;
        this_thread::sleep_for(chrono::milliseconds(100));
        readerReleased = true;
        lock.unlock();
    });
    ASSERT_TRUE(waitFor([&readerHolds] { return readerHolds.load(); }));

    thread newReader([&index, &newReaderRejected] {
        if (waitFor([&index] { return index.getState() == IndexState::Building; })) {
            newReaderRejected = !index.tryLockForReading().owns_lock();
        }
    });

    bool started = index.beginBuild({"/data/b.txt"});
    bool releasedBeforeBuild = readerReleased;
    index.finishBuild(true);
    reader.join();
    newReader.join();

    EXPECT_TRUE(started);
    EXPECT_TRUE(releasedBeforeBuild);
    EXPECT_TRUE(newReaderRejected);
}

// Робітники пулу пишуть у різні й однакові шарди одночасно.
// М'ютекс шарда має зберегти кожен постинг.
TEST(InvertedIndex, ParallelAddPostingKeepsEveryPosting) {
    InvertedIndex index;
    int threadCount = 8;
    int termCount = 2000;
    vector<string> paths(threadCount, "/data/doc.txt");
    ASSERT_TRUE(index.beginBuild(paths));

    vector<thread> workers;
    for (int t = 0; t < threadCount; t++) {
        workers.emplace_back([&index, t, termCount] {
            for (int i = 0; i < termCount; i++) {
                addTerm(index, "term" + to_string(i), t, 1);
            }
        });
    }
    for (int t = 0; t < threadCount; t++) {
        workers[t].join();
    }
    index.finishBuild(true);

    EXPECT_EQ(index.termCount(), termCount);
    EXPECT_EQ(index.lockCount(), (long long)threadCount * termCount);
    for (int i = 0; i < termCount; i++) {
        const PostingList* list = findTerm(index, "term" + to_string(i));
        ASSERT_NE(list, nullptr);
        EXPECT_EQ(list->size(), threadCount);
    }
}

// З одним шардом зсув дорівнював би 32 бітам, тому для нього окрема гілка.
TEST(InvertedIndex, SingleShardIndexWorks) {
    InvertedIndex index(1);
    ASSERT_TRUE(index.beginBuild({"/data/a.txt"}));
    for (int i = 0; i < 1000; i++) {
        addTerm(index, "term" + to_string(i), 0, i + 1);
    }
    index.finishBuild(true);

    EXPECT_EQ(index.termCount(), 1000);
    for (int i = 0; i < 1000; i++) {
        const PostingList* list = findTerm(index, "term" + to_string(i));
        ASSERT_NE(list, nullptr);
        EXPECT_EQ(list->get(0).tf, i + 1);
    }
}
