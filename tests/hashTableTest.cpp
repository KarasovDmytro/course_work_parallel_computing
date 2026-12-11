#include <gtest/gtest.h>
#include <string>
#include <vector>
#include "index/hashTable.h"
#include "index/termHash.h"

using namespace std;

// Хеш передається в таблицю параметром, тому в тестах його можна задавати
// вручну: так легко створити колізію або поставити ключ у потрібну клітинку.

TEST(HashTable, NewTableIsEmpty) {
    HashTable<int> table;

    EXPECT_EQ(table.size(), 0);
    EXPECT_EQ(table.capacity(), 16);
    EXPECT_EQ(table.find("whale", 7), nullptr);
}

TEST(HashTable, CapacityIsRoundedUpToPowerOfTwo) {
    HashTable<int> small(1);
    HashTable<int> exact(64);
    HashTable<int> between(100);

    EXPECT_EQ(small.capacity(), 16);
    EXPECT_EQ(exact.capacity(), 64);
    EXPECT_EQ(between.capacity(), 128);
}

TEST(HashTable, GetOrCreateAddsKeyWithDefaultValue) {
    HashTable<int> table;

    int& value = table.getOrCreate("whale", 7);

    EXPECT_EQ(value, 0);
    EXPECT_EQ(table.size(), 1);
}

TEST(HashTable, GetOrCreateReturnsExistingValue) {
    HashTable<int> table;

    table.getOrCreate("whale", 7) = 5;
    int& again = table.getOrCreate("whale", 7);

    EXPECT_EQ(again, 5);
    EXPECT_EQ(table.size(), 1);
}

TEST(HashTable, FindReturnsStoredValue) {
    HashTable<int> table;
    table.getOrCreate("whale", 7) = 42;

    const int* found = table.find("whale", 7);

    ASSERT_NE(found, nullptr);
    EXPECT_EQ(*found, 42);
}

TEST(HashTable, FindReturnsNullForMissingKey) {
    HashTable<int> table;
    table.getOrCreate("whale", 7) = 42;

    EXPECT_EQ(table.find("ship", 9), nullptr);
}

// Однаковий хеш, але різні рядки: таблиця має порівнювати ще й ключ.
TEST(HashTable, FindDoesNotMatchKeyWithSameHash) {
    HashTable<int> table;
    table.getOrCreate("whale", 7) = 42;

    EXPECT_EQ(table.find("ship", 7), nullptr);
}

// Колізія: обидва ключі хочуть клітинку 3, другий іде в наступну вільну (4).
TEST(HashTable, CollidingKeysAreStoredSeparately) {
    HashTable<int> table;

    table.getOrCreate("whale", 3) = 1;
    table.getOrCreate("ship", 3) = 2;

    EXPECT_EQ(table.size(), 2);
    EXPECT_EQ(*table.find("whale", 3), 1);
    EXPECT_EQ(*table.find("ship", 3), 2);
    EXPECT_EQ(table.slot(3).key, "whale");
    EXPECT_EQ(table.slot(4).key, "ship");
}

// Остання клітинка 15 зайнята, тому зондування переходить на початок, у клітинку 0.
TEST(HashTable, ProbingWrapsAroundToStart) {
    HashTable<int> table;

    table.getOrCreate("whale", 15) = 1;
    table.getOrCreate("ship", 15) = 2;

    EXPECT_EQ(table.slot(15).key, "whale");
    EXPECT_EQ(table.slot(0).key, "ship");
    EXPECT_EQ(*table.find("ship", 15), 2);
}

// Ланцюжок 15 -> 0 зайнятий, пошук іде далі й зупиняється на порожній клітинці 1.
TEST(HashTable, FindStopsAtEmptySlotAfterCollisionChain) {
    HashTable<int> table;
    table.getOrCreate("whale", 15) = 1;
    table.getOrCreate("ship", 15) = 2;

    EXPECT_EQ(table.find("sea", 15), nullptr);
}

// Межа заповненості 0,7: 11 ключів з 16 ще можна (11/16 < 0,7),
// 12-й дав би 12/16 = 0,75, тому перед ним таблиця росте вдвічі.
TEST(HashTable, GrowsWhenLoadFactorWouldExceedLimit) {
    HashTable<int> table;

    for (int i = 0; i < 11; i++) {
        table.getOrCreate("word" + to_string(i), i);
    }
    EXPECT_EQ(table.capacity(), 16);

    table.getOrCreate("word11", 11);
    EXPECT_EQ(table.capacity(), 32);
    EXPECT_EQ(table.size(), 12);
}

// Після росту маска стає ширшою, і ключ переїжджає за збереженим хешем:
// хеш 21 у таблиці на 16 потрапляє в клітинку 5 (21 & 15), а на 32 у клітинку 21.
TEST(HashTable, GrowMovesKeysByStoredHash) {
    HashTable<int> table;
    table.getOrCreate("whale", 5) = 1;
    table.getOrCreate("ship", 21) = 2;
    EXPECT_EQ(table.slot(6).key, "ship");

    for (int i = 0; i < 10; i++) {
        table.getOrCreate("word" + to_string(i), 200 + i);
    }

    ASSERT_EQ(table.capacity(), 32);
    EXPECT_EQ(table.slot(5).key, "whale");
    EXPECT_EQ(table.slot(21).key, "ship");
}

TEST(HashTable, AllKeysSurviveManyGrows) {
    HashTable<int> table;
    int count = 10000;

    for (int i = 0; i < count; i++) {
        string key = "word" + to_string(i);
        table.getOrCreate(key, termHash(key)) = i;
    }

    EXPECT_EQ(table.size(), count);
    EXPECT_LE(table.size() * 10, table.capacity() * 7);
    for (int i = 0; i < count; i++) {
        string key = "word" + to_string(i);
        const int* found = table.find(key, termHash(key));
        ASSERT_NE(found, nullptr) << key;
        EXPECT_EQ(*found, i) << key;
    }
}

// Як у індексі: значення є списком, і в нього дописують через посилання.
TEST(HashTable, VectorValuesKeepTheirContentAfterGrow) {
    HashTable<vector<int>> table;

    for (int i = 0; i < 100; i++) {
        string key = "word" + to_string(i % 10);
        table.getOrCreate(key, termHash(key)).push_back(i);
    }
    for (int i = 0; i < 1000; i++) {
        string key = "other" + to_string(i);
        table.getOrCreate(key, termHash(key));
    }

    const vector<int>* list = table.find("word3", termHash("word3"));
    ASSERT_NE(list, nullptr);
    ASSERT_EQ((int)list->size(), 10);
    EXPECT_EQ((*list)[0], 3);
    EXPECT_EQ((*list)[9], 93);
}
