#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>
#include "index/invertedIndex.h"
#include "index/termHash.h"
#include "indexing/indexBuilder.h"
#include "search/searchService.h"

using namespace std;

// Кожен тест отримує власну тимчасову папку з маленькими книгами
// і видаляє її після себе.
class SearchIntegration : public ::testing::Test {
protected:
    string dataDir;

    void SetUp() override {
        string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
        dataDir = (filesystem::temp_directory_path() / ("searchTest_" + name + "_" + to_string(getpid()))).string();
        filesystem::remove_all(dataDir);
        filesystem::create_directories(dataDir);
    }

    void TearDown() override {
        filesystem::remove_all(dataDir);
    }

    void writeFile(const string& name, const string& text) {
        filesystem::path path = filesystem::path(dataDir) / name;
        filesystem::create_directories(path.parent_path());
        ofstream file(path, ios::binary);
        file << text;
    }

    // Шість документів, у порядку назв: a, b, c, d, e, sub/f.
    void writeSmallCorpus() {
        writeFile("a.txt", "The whale swam. The whale dived. Whale, whale!");
        writeFile("b.txt", "A ship sailed with one whale aboard.");
        writeFile("c.txt", "Ships and sailors. The ship captain.");
        writeFile("d.txt", "The ocean is deep and the ocean is blue.");
        writeFile("e.txt", "Nothing related here at all.");
        writeFile("sub/f.txt", "whale");
        writeFile("notes.md", "whale whale whale");
    }
};

static vector<string> resultIds(const SearchOutcome& outcome) {
    vector<string> ids;
    for (int i = 0; i < (int)outcome.results.size(); i++) {
        ids.push_back(outcome.results[i].docId);
    }
    return ids;
}

// Внесок терміна за формулою TF-IDF з SearchService.
static double contribution(double weight, int tf, int documentCount, int documentFrequency) {
    return weight * (1 + log10((double)tf)) * log10((double)documentCount / documentFrequency);
}

TEST_F(SearchIntegration, IndexesAllTxtFilesRecursively) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);

    BuildResult result = builder.build(4);

    EXPECT_TRUE(result.started);
    EXPECT_EQ(result.documents, 6);
    EXPECT_EQ(index.documentCount(), 6);
    EXPECT_EQ(index.getState(), IndexState::Ready);
    EXPECT_EQ(builder.stats().documents, 6);
    EXPECT_EQ(builder.stats().threadsUsed, 4);
}

// Номер документа - це його місце у відсортованому списку шляхів.
TEST_F(SearchIntegration, DocumentIdsFollowSortedPaths) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);

    ASSERT_EQ(index.documentCount(), 6);
    EXPECT_EQ(filesystem::path(index.documentPath(0)).filename(), "a.txt");
    EXPECT_EQ(filesystem::path(index.documentPath(3)).filename(), "d.txt");
    EXPECT_EQ(filesystem::path(index.documentPath(5)).filename(), "f.txt");
}

TEST_F(SearchIntegration, CountsTermFrequencyPerDocument) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(2);

    const PostingList* whale = index.find("whale", termHash("whale"));
    ASSERT_NE(whale, nullptr);
    EXPECT_EQ(whale->size(), 3);

    int tfInA = 0;
    for (int i = 0; i < whale->size(); i++) {
        if (whale->get(i).docId == 0) {
            tfInA = whale->get(i).tf;
        }
    }
    EXPECT_EQ(tfInA, 4);
}

TEST_F(SearchIntegration, SearchBeforeBuildIsNotReady) {
    InvertedIndex index;
    SearchService service(index);

    SearchOutcome outcome = service.search("whale", {}, 10);

    EXPECT_FALSE(outcome.ready);
    EXPECT_FALSE(service.isReady());
    EXPECT_TRUE(outcome.results.empty());
}

// "whale" є в a (4 рази), b і f (по разу). При рівних балах першим іде менший docId.
TEST_F(SearchIntegration, RanksByTfIdfAndBreaksTiesByDocId) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("whale", {}, 10);

    ASSERT_TRUE(outcome.ready);
    vector<string> expected = {"a", "b", "f"};
    EXPECT_EQ(resultIds(outcome), expected);
    EXPECT_NEAR(outcome.results[0].score, contribution(1.0, 4, 6, 3), 1e-9);
    EXPECT_NEAR(outcome.results[1].score, contribution(1.0, 1, 6, 3), 1e-9);
}

// "ocean" трапляється лише в одній книзі, тому важить більше, ніж часте "whale".
TEST_F(SearchIntegration, RareTermOutweighsFrequentOne) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("whale ocean", {}, 10);

    ASSERT_FALSE(outcome.results.empty());
    EXPECT_EQ(outcome.results[0].docId, "d");
    EXPECT_NEAR(outcome.results[0].score, contribution(1.0, 2, 6, 1), 1e-9);
}

TEST_F(SearchIntegration, QueryIsStemmedLikeTheBooks) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("SHIPS", {}, 10);

    vector<string> expected = {"c", "b"};
    EXPECT_EQ(resultIds(outcome), expected);
}

// Слово від LLM рахується з вагою 0,5.
TEST_F(SearchIntegration, ExpandedTermsHaveHalfWeight) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("nothing", {"ocean"}, 10);

    ASSERT_EQ((int)outcome.results.size(), 2);
    EXPECT_EQ(outcome.results[0].docId, "e");
    EXPECT_EQ(outcome.results[1].docId, "d");
    EXPECT_NEAR(outcome.results[1].score, contribution(0.5, 2, 6, 1), 1e-9);
}

// Якщо LLM повернула те саме слово, воно не рахується двічі й лишається з вагою 1.
TEST_F(SearchIntegration, ExpandedDuplicateOfQueryWordIsNotCountedTwice) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome plain = service.search("whale", {}, 10);
    SearchOutcome expanded = service.search("whale", {"whales", "whale"}, 10);

    ASSERT_EQ(plain.results.size(), expanded.results.size());
    for (int i = 0; i < (int)plain.results.size(); i++) {
        EXPECT_EQ(expanded.results[i].docId, plain.results[i].docId);
        EXPECT_NEAR(expanded.results[i].score, plain.results[i].score, 1e-9);
    }
}

TEST_F(SearchIntegration, LimitCutsResults) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("whale", {}, 1);

    ASSERT_EQ((int)outcome.results.size(), 1);
    EXPECT_EQ(outcome.results[0].docId, "a");
}

TEST_F(SearchIntegration, UnknownWordGivesNoResults) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("submarine", {}, 10);

    EXPECT_TRUE(outcome.ready);
    EXPECT_TRUE(outcome.results.empty());
}

// Сніпет береться з тексту книги навколо знайденого слова.
TEST_F(SearchIntegration, SnippetShowsFoundWord) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    builder.build(4);
    SearchService service(index);

    SearchOutcome outcome = service.search("captain", {}, 10);

    ASSERT_EQ((int)outcome.results.size(), 1);
    EXPECT_EQ(outcome.results[0].docId, "c");
    EXPECT_NE(outcome.results[0].snippet.find("captain"), string::npos);
}

TEST_F(SearchIntegration, EmptyDataDirectoryGivesEmptyReadyIndex) {
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);

    BuildResult result = builder.build(4);
    SearchService service(index);

    EXPECT_TRUE(result.started);
    EXPECT_EQ(result.documents, 0);
    EXPECT_TRUE(service.search("whale", {}, 10).ready);
}

// Файл, який не вдалося прочитати, не зупиняє побудову, а просто не рахується.
TEST_F(SearchIntegration, UnreadableFileIsSkipped) {
    writeSmallCorpus();
    filesystem::path locked = filesystem::path(dataDir) / "locked.txt";
    writeFile("locked.txt", "whale");
    filesystem::permissions(locked, filesystem::perms::none);
    if (ifstream(locked).good()) {
        filesystem::permissions(locked, filesystem::perms::owner_all);
        GTEST_SKIP() << "file permissions are ignored (running as root)";
    }

    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    BuildResult result = builder.build(4);
    filesystem::permissions(locked, filesystem::perms::owner_all);

    EXPECT_TRUE(result.started);
    EXPECT_EQ(result.documents, 6);
}

TEST_F(SearchIntegration, RebuildPicksUpNewFiles) {
    writeSmallCorpus();
    InvertedIndex index;
    IndexBuilder builder(index, dataDir);
    SearchService service(index);
    builder.build(4);
    EXPECT_TRUE(service.search("kraken", {}, 10).results.empty());

    writeFile("g.txt", "The kraken rose from the deep.");
    BuildResult second = builder.build(4);

    EXPECT_TRUE(second.started);
    EXPECT_EQ(second.documents, 7);
    vector<string> expected = {"g"};
    EXPECT_EQ(resultIds(service.search("kraken", {}, 10)), expected);
}

// Головна перевірка паралельної побудови: індекс на 8 потоках має бути таким самим,
// як на одному, хоч порядок постингів у списках і залежить від того, хто раніше дописав.
TEST_F(SearchIntegration, ParallelBuildGivesSameIndexAsSingleThread) {
    vector<string> words = {"whale", "ship", "sea", "captain", "harpoon", "storm", "island", "sail",
                            "anchor", "wave", "crew", "deck", "mast", "ocean", "port", "rope"};
    for (int doc = 0; doc < 60; doc++) {
        string text;
        for (int i = 0; i < 300 + doc * 20; i++) {
            text += words[(doc * 7 + i * i) % words.size()] + " ";
        }
        writeFile("book" + to_string(100 + doc) + ".txt", text);
    }

    InvertedIndex single;
    IndexBuilder singleBuilder(single, dataDir);
    singleBuilder.build(1);

    InvertedIndex parallel;
    IndexBuilder parallelBuilder(parallel, dataDir);
    parallelBuilder.build(8);

    ASSERT_EQ(parallel.termCount(), single.termCount());
    for (int w = 0; w < (int)words.size(); w++) {
        string term = Tokenizer().tokenize(words[w])[0];
        const PostingList* a = single.find(term, termHash(term));
        const PostingList* b = parallel.find(term, termHash(term));
        ASSERT_NE(a, nullptr);
        ASSERT_NE(b, nullptr);

        vector<pair<int, int>> fromSingle;
        vector<pair<int, int>> fromParallel;
        for (int i = 0; i < a->size(); i++) {
            fromSingle.push_back({a->get(i).docId, a->get(i).tf});
        }
        for (int i = 0; i < b->size(); i++) {
            fromParallel.push_back({b->get(i).docId, b->get(i).tf});
        }
        sort(fromSingle.begin(), fromSingle.end());
        sort(fromParallel.begin(), fromParallel.end());
        EXPECT_EQ(fromParallel, fromSingle) << term;
    }

    SearchService singleService(single);
    SearchService parallelService(parallel);
    vector<string> queries = {"whale ship", "storm harpoon", "captain", "rope mast deck"};
    for (int q = 0; q < (int)queries.size(); q++) {
        SearchOutcome a = singleService.search(queries[q], {"ocean"}, 10);
        SearchOutcome b = parallelService.search(queries[q], {"ocean"}, 10);
        EXPECT_EQ(resultIds(b), resultIds(a)) << queries[q];
    }
}
