#include <gtest/gtest.h>
#include <set>
#include <string>
#include "index/termHash.h"

using namespace std;

// Еталонні значення FNV-1a (32 біти) з опису алгоритму.
TEST(TermHash, EmptyStringGivesOffsetBasis) {
    EXPECT_EQ(termHash(""), 2166136261u);
}

TEST(TermHash, MatchesReferenceValues) {
    EXPECT_EQ(termHash("a"), 0xe40c292cu);
    EXPECT_EQ(termHash("foobar"), 0xbf9cf968u);
}

TEST(TermHash, SameWordGivesSameHash) {
    EXPECT_EQ(termHash("whale"), termHash("whale"));
    EXPECT_EQ(termHash("whale"), 1728053750u);
}

TEST(TermHash, OrderOfLettersMatters) {
    EXPECT_NE(termHash("cat"), termHash("act"));
    EXPECT_NE(termHash("ab"), termHash("ba"));
}

// Байти UTF-8 більші за 127. Без приведення до unsigned char вони стали б
// від'ємними й зіпсували б старші біти хешу.
TEST(TermHash, BytesAbove127AreTreatedAsUnsigned) {
    string word = "\xC3\xA9";
    EXPECT_EQ(termHash(word), 0x1e9de8c1u);
}

// Серед тисяч різних коротких слів не має бути жодної колізії:
// для 32-бітного хешу це майже неможливо, якщо алгоритм реалізовано правильно.
TEST(TermHash, NoCollisionsAmongShortWords) {
    set<unsigned int> hashes;
    int count = 0;
    for (char a = 'a'; a <= 'z'; a++) {
        for (char b = 'a'; b <= 'z'; b++) {
            for (char c = 'a'; c <= 'z'; c++) {
                string word = {a, b, c};
                hashes.insert(termHash(word));
                count++;
            }
        }
    }
    EXPECT_EQ((int)hashes.size(), count);
}
