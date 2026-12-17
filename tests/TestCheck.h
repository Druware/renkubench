/**
 * @file TestCheck.h
 * @brief The tests' CHECK macro (no test framework, SPEC §10).
 */
#ifndef RENKUBENCH_TEST_CHECK_H
#define RENKUBENCH_TEST_CHECK_H

#include <string>

extern int gChecks;
extern int gFailures;

/** @brief Records one check; prints the failing expression and location. */
void Check(bool ok, const char* expression, const char* file, int line);

#define CHECK(expression) Check((expression), #expression, __FILE__, __LINE__)

/** @brief Stage 2 tests (test_stage2.cpp); @p fixtures is the fixture directory. */
void RunStage2Tests(const std::string& fixtures);

/** @brief Stage 3 tests (test_stage3.cpp); @p fixtures is the fixture directory. */
void RunStage3Tests(const std::string& fixtures);

/** @brief Stage 4 unit tests (test_stage4.cpp). */
void RunStage4Tests();

/** @brief Stage 5 unit tests (test_stage5.cpp). */
void RunStage5Tests(const std::string& fixtures);

/** @brief Stage 6 unit tests (test_stage6.cpp); rb_httpd tests need RB_HTTPD. */
void RunStage6Tests(const std::string& fixtures);

#endif	// RENKUBENCH_TEST_CHECK_H
