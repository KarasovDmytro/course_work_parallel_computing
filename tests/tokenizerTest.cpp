#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <vector>
#include "text/stemmer.h"
#include "text/tokenizer.h"

using namespace std;

struct StemCase {
    string word;
    string stem;
};

static void expectStems(const vector<StemCase>& cases) {
    Stemmer stemmer;
    for (int i = 0; i < (int)cases.size(); i++) {
        EXPECT_EQ(stemmer.stem(cases[i].word), cases[i].stem) << "word: " << cases[i].word;
    }
}

// Приклади з опису алгоритму Портера (M. F. Porter, 1980), згруповані за кроками.

TEST(Stemmer, Step1aRemovesPlurals) {
    expectStems({
        {"caresses", "caress"},
        {"ponies", "poni"},
        {"ties", "ti"},
        {"caress", "caress"},
        {"cats", "cat"},
    });
}

TEST(Stemmer, Step1bRemovesEdAndIng) {
    expectStems({
        {"feed", "feed"},
        {"agreed", "agre"},
        {"plastered", "plaster"},
        {"bled", "bled"},
        {"motoring", "motor"},
        {"sing", "sing"},
    });
}

// Після зняття -ed/-ing основу підправляють: додають e, прибирають подвоєну літеру.
TEST(Stemmer, Step1bFixesStemAfterRemoval) {
    expectStems({
        {"conflated", "conflat"},
        {"troubled", "troubl"},
        {"sized", "size"},
        {"hopping", "hop"},
        {"tanned", "tan"},
        {"falling", "fall"},
        {"hissing", "hiss"},
        {"fizzed", "fizz"},
        {"failing", "fail"},
        {"filing", "file"},
    });
}

TEST(Stemmer, Step1cTurnsYIntoI) {
    expectStems({
        {"happy", "happi"},
        {"sky", "sky"},
    });
}

TEST(Stemmer, Steps2And3ShortenLongSuffixes) {
    expectStems({
        {"relational", "relat"},
        {"conditional", "condit"},
        {"rational", "ration"},
        {"digitizer", "digit"},
        {"operator", "oper"},
        {"feudalism", "feudal"},
        {"decisiveness", "decis"},
        {"hopefulness", "hope"},
        {"callousness", "callous"},
        {"triplicate", "triplic"},
        {"formative", "form"},
        {"formalize", "formal"},
        {"electrical", "electr"},
        {"hopeful", "hope"},
        {"goodness", "good"},
    });
}

TEST(Stemmer, Step4RemovesSuffixesFromLongStems) {
    expectStems({
        {"revival", "reviv"},
        {"allowance", "allow"},
        {"inference", "infer"},
        {"airliner", "airlin"},
        {"adjustable", "adjust"},
        {"defensible", "defens"},
        {"irritant", "irrit"},
        {"replacement", "replac"},
        {"adjustment", "adjust"},
        {"dependent", "depend"},
        {"adoption", "adopt"},
        {"communism", "commun"},
        {"activate", "activ"},
        {"effective", "effect"},
        {"bowdlerize", "bowdler"},
    });
}

// y після приголосної вважається голосною: у "cry" є голосна, тому -ing знімається.
TEST(Stemmer, YAfterConsonantCountsAsVowel) {
    expectStems({
        {"crying", "cry"},
        {"flying", "fly"},
        {"trying", "try"},
    });
}

// Суфікс -ion знімається лише після s або t (adoption -> adopt), а не після n.
TEST(Stemmer, IonIsRemovedOnlyAfterSOrT) {
    expectStems({
        {"adoption", "adopt"},
        {"opinion", "opinion"},
        {"companion", "companion"},
    });
}

TEST(Stemmer, Step5RemovesFinalEAndDoubleL) {
    expectStems({
        {"probate", "probat"},
        {"rate", "rate"},
        {"cease", "ceas"},
        {"controll", "control"},
        {"roll", "roll"},
    });
}

// Головне для пошуку: різні форми слова дають одну основу.
TEST(Stemmer, WordFormsShareOneStem) {
    expectStems({
        {"connect", "connect"},
        {"connected", "connect"},
        {"connecting", "connect"},
        {"connection", "connect"},
        {"connections", "connect"},
    });
}

TEST(Stemmer, ShortWordsAreNotChanged) {
    expectStems({
        {"is", "is"},
        {"as", "as"},
        {"a", "a"},
    });
}

TEST(Tokenizer, SplitsOnPunctuationAndLowercases) {
    Tokenizer tokenizer(false);

    vector<string> terms = tokenizer.tokenize("Hello, World! Moby-Dick");

    vector<string> expected = {"hello", "world", "moby", "dick"};
    EXPECT_EQ(terms, expected);
}

TEST(Tokenizer, KeepsDigits) {
    Tokenizer tokenizer(false);

    vector<string> terms = tokenizer.tokenize("Room 101, year 1851");

    vector<string> expected = {"room", "101", "year", "1851"};
    EXPECT_EQ(terms, expected);
}

TEST(Tokenizer, ApostropheSplitsWord) {
    Tokenizer tokenizer(false);

    vector<string> terms = tokenizer.tokenize("don't");

    vector<string> expected = {"don", "t"};
    EXPECT_EQ(terms, expected);
}

// До токенів входять лише латинські літери й цифри, байти UTF-8 є роздільниками.
TEST(Tokenizer, NonLatinCharactersAreSeparators) {
    Tokenizer tokenizer(false);

    vector<string> terms = tokenizer.tokenize("кит whale café");

    vector<string> expected = {"whale", "caf"};
    EXPECT_EQ(terms, expected);
}

TEST(Tokenizer, TextWithoutWordsGivesNoTokens) {
    Tokenizer tokenizer;

    EXPECT_TRUE(tokenizer.tokenize("").empty());
    EXPECT_TRUE(tokenizer.tokenize("  ... !!! ---  ").empty());
}

// Позиції токена потрібні для сніпета: start включно, end не включно.
TEST(Tokenizer, NextTokenReportsPositions) {
    Tokenizer tokenizer(false);
    string text = "  Whale-ship!";
    int position = 0;
    Token token;

    ASSERT_TRUE(tokenizer.nextToken(text, position, token));
    EXPECT_EQ(token.term, "whale");
    EXPECT_EQ(token.start, 2);
    EXPECT_EQ(token.end, 7);

    ASSERT_TRUE(tokenizer.nextToken(text, position, token));
    EXPECT_EQ(token.term, "ship");
    EXPECT_EQ(token.start, 8);
    EXPECT_EQ(token.end, 12);

    EXPECT_FALSE(tokenizer.nextToken(text, position, token));
}

TEST(Tokenizer, AppliesStemmingByDefault) {
    Tokenizer tokenizer;

    vector<string> terms = tokenizer.tokenize("Running SHIPS connected");

    vector<string> expected = {"run", "ship", "connect"};
    EXPECT_EQ(terms, expected);
}

// Запит і текст книги мають давати однакові терміни, інакше пошук не знайде слово.
TEST(Tokenizer, QueryAndTextFormsMatch) {
    Tokenizer tokenizer;

    EXPECT_EQ(tokenizer.tokenize("Ships"), tokenizer.tokenize("ship"));
    EXPECT_EQ(tokenizer.tokenize("CONNECTIONS"), tokenizer.tokenize("connecting"));
}

// Один токенізатор використовують усі робітники пулу одночасно:
// методи const і без спільного стану, тож результат має бути однаковим.
TEST(Tokenizer, CanBeUsedFromManyThreads) {
    Tokenizer tokenizer;
    string text;
    for (int i = 0; i < 200; i++) {
        text += "The whaling ships were sailing connected to the harbour. ";
    }
    vector<string> expected = tokenizer.tokenize(text);

    vector<vector<string>> results(8);
    vector<thread> workers;
    for (int t = 0; t < 8; t++) {
        workers.emplace_back([&tokenizer, &text, &results, t] {
            results[t] = tokenizer.tokenize(text);
        });
    }
    for (int t = 0; t < 8; t++) {
        workers[t].join();
    }

    for (int t = 0; t < 8; t++) {
        EXPECT_EQ(results[t], expected);
    }
}
