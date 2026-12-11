cmake_minimum_required(VERSION 3.16)
project(search_server)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
find_package(nlohmann_json REQUIRED)

include_directories(src)

add_executable(search_server
    src/app/main.cpp
    src/common/config.cpp
    src/common/jsonResponse.cpp
    src/common/fileReader.cpp
    src/concurrency/threadPool.cpp
    src/text/stemmer.cpp
    src/text/tokenizer.cpp
    src/index/postingList.cpp
    src/index/termHash.cpp
    src/index/shard.cpp
    src/index/invertedIndex.cpp
    src/indexing/indexBuilder.cpp
    src/indexing/indexingController.cpp
    src/search/searchService.cpp
    src/search/searchController.cpp
    src/search/searchJson.cpp
    src/search/wsSearchController.cpp
    src/web/webController.cpp
    src/llm/ollamaClient.cpp
    src/llm/queryExpander.cpp
    src/health/healthController.cpp
)
target_link_libraries(search_server Threads::Threads CURL::libcurl nlohmann_json::nlohmann_json)

add_executable(search
    clients/cli/main.cpp
    clients/cli/httpClient.cpp
)
target_link_libraries(search CURL::libcurl nlohmann_json::nlohmann_json)

add_executable(index_bench
    bench/indexBench.cpp
    src/common/fileReader.cpp
    src/concurrency/threadPool.cpp
    src/text/stemmer.cpp
    src/text/tokenizer.cpp
    src/index/postingList.cpp
    src/index/termHash.cpp
    src/index/shard.cpp
    src/index/invertedIndex.cpp
    src/indexing/indexBuilder.cpp
)
target_link_libraries(index_bench Threads::Threads)

option(BUILD_TESTS "Build unit tests (downloads GoogleTest)" OFF)
option(ENABLE_TSAN "Build unit tests with ThreadSanitizer" OFF)

if(BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(googletest)

    enable_testing()

    add_executable(unit_tests
        tests/termHashTest.cpp
        tests/hashTableTest.cpp
        tests/threadPoolTest.cpp
        tests/invertedIndexTest.cpp
        tests/tokenizerTest.cpp
        tests/searchIntegrationTest.cpp
        tests/stressTest.cpp
        src/common/fileReader.cpp
        src/index/termHash.cpp
        src/index/postingList.cpp
        src/index/shard.cpp
        src/index/invertedIndex.cpp
        src/concurrency/threadPool.cpp
        src/text/stemmer.cpp
        src/text/tokenizer.cpp
        src/indexing/indexBuilder.cpp
        src/search/searchService.cpp
    )
    target_link_libraries(unit_tests GTest::gtest_main Threads::Threads)

    if(ENABLE_TSAN)
        target_compile_options(unit_tests PRIVATE -fsanitize=thread -g -O1)
        target_link_options(unit_tests PRIVATE -fsanitize=thread)
        # TSan у GCC 13 падає на нових ядрах з великою рандомізацією адрес,
        # тому ctest запускає тести через setarch -R (без ASLR для цього процесу).
        set_property(TARGET unit_tests PROPERTY CROSSCOMPILING_EMULATOR setarch -R)
    endif()

    include(GoogleTest)
    gtest_discover_tests(unit_tests PROPERTIES TIMEOUT 60)
endif()
