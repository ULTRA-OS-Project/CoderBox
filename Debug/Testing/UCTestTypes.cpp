// Debug/Testing/UCTestTypes.cpp
// The test types' own functions (UCTestDebugger.h) - TestSuite, TestRunResult,
// TestFilter, the names of frameworks and states - and RunTestProgram: what
// the test adapters use, apart from the test debugger and its debug manager
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox

#include "UCTestDebugger.h"
#include "../../Build/UCProcess.h"
#include <sstream>
#include <algorithm>
#include <regex>

namespace UltraCanvas {
namespace CoderBox {

// ============================================================================
// TestSuite
// ============================================================================

void TestSuite::UpdateCounts() {
    passedCount = 0;
    failedCount = 0;
    skippedCount = 0;
    duration = std::chrono::milliseconds(0);
    
    for (const auto& test : tests) {
        switch (test.state) {
            case TestState::Passed:
                passedCount++;
                break;
            case TestState::Failed:
            case TestState::Error:
                failedCount++;
                break;
            case TestState::Skipped:
            case TestState::Disabled:
                skippedCount++;
                break;
            default:
                break;
        }
        duration += test.duration;
    }
}

// ============================================================================
// TestRunResult
// ============================================================================

void TestRunResult::CalculateTotals() {
    totalTests = 0;
    passedTests = 0;
    failedTests = 0;
    skippedTests = 0;
    errorTests = 0;
    totalDuration = std::chrono::milliseconds(0);
    
    for (auto& suite : suites) {
        suite.UpdateCounts();
        totalTests += static_cast<int>(suite.tests.size());
        passedTests += suite.passedCount;
        failedTests += suite.failedCount;
        skippedTests += suite.skippedCount;
        totalDuration += suite.duration;
    }
    
    success = (failedTests == 0 && errorTests == 0);
}

// ============================================================================
// TestFilter
// ============================================================================

bool TestFilter::Matches(const TestCase& test) const {
    // Check pattern
    if (!pattern.empty()) {
        std::regex re(pattern, std::regex::icase);
        if (!std::regex_search(test.fullName, re)) {
            return false;
        }
    }
    
    // Check suites
    if (!suites.empty()) {
        bool found = false;
        for (const auto& suite : suites) {
            if (test.suiteName == suite) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    
    // Check specific tests
    if (!tests.empty()) {
        bool found = false;
        for (const auto& t : tests) {
            if (test.fullName == t || test.name == t) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    
    // Check tags (for Catch2)
    if (!tags.empty()) {
        bool hasTag = false;
        for (const auto& tag : tags) {
            if (std::find(test.tags.begin(), test.tags.end(), tag) != test.tags.end()) {
                hasTag = true;
                break;
            }
        }
        if (!hasTag) return false;
    }
    
    // Check exclude tags
    for (const auto& tag : excludeTags) {
        if (std::find(test.tags.begin(), test.tags.end(), tag) != test.tags.end()) {
            return false;
        }
    }
    
    // Check disabled
    if (!includeDisabled && test.state == TestState::Disabled) {
        return false;
    }
    
    return true;
}

std::string TestFilter::ToGoogleTestFilter() const {
    if (pattern.empty() && tests.empty() && suites.empty()) {
        return "*";
    }
    
    std::ostringstream filter;
    
    if (!tests.empty()) {
        for (size_t i = 0; i < tests.size(); i++) {
            if (i > 0) filter << ":";
            filter << tests[i];
        }
    } else if (!suites.empty()) {
        for (size_t i = 0; i < suites.size(); i++) {
            if (i > 0) filter << ":";
            filter << suites[i] << ".*";
        }
    } else if (!pattern.empty()) {
        filter << pattern;
    } else {
        filter << "*";
    }
    
    return filter.str();
}

std::string TestFilter::ToCatch2Filter() const {
    std::ostringstream filter;
    
    if (!tests.empty()) {
        for (const auto& test : tests) {
            filter << "\"" << test << "\",";
        }
    }
    
    if (!tags.empty()) {
        for (const auto& tag : tags) {
            filter << "[" << tag << "]";
        }
    }
    
    if (!excludeTags.empty()) {
        for (const auto& tag : excludeTags) {
            filter << "~[" << tag << "]";
        }
    }
    
    return filter.str();
}

// ============================================================================
// Helper Functions
// ============================================================================

std::string TestFrameworkToString(TestFramework framework) {
    switch (framework) {
        case TestFramework::GoogleTest: return "googletest";
        case TestFramework::Catch2: return "catch2";
        case TestFramework::Boost: return "boost";
        case TestFramework::CppUnit: return "cppunit";
        case TestFramework::DocTest: return "doctest";
        case TestFramework::Custom: return "custom";
        default: return "unknown";
    }
}

TestFramework StringToTestFramework(const std::string& str) {
    if (str == "googletest" || str == "gtest") return TestFramework::GoogleTest;
    if (str == "catch2" || str == "catch") return TestFramework::Catch2;
    if (str == "boost") return TestFramework::Boost;
    if (str == "cppunit") return TestFramework::CppUnit;
    if (str == "doctest") return TestFramework::DocTest;
    if (str == "custom") return TestFramework::Custom;
    return TestFramework::Unknown;
}

std::string TestStateToString(TestState state) {
    switch (state) {
        case TestState::NotRun: return "not_run";
        case TestState::Running: return "running";
        case TestState::Passed: return "passed";
        case TestState::Failed: return "failed";
        case TestState::Skipped: return "skipped";
        case TestState::Disabled: return "disabled";
        case TestState::Error: return "error";
        case TestState::Timeout: return "timeout";
    }
    return "unknown";
}

TestState StringToTestState(const std::string& str) {
    if (str == "running") return TestState::Running;
    if (str == "passed") return TestState::Passed;
    if (str == "failed") return TestState::Failed;
    if (str == "skipped") return TestState::Skipped;
    if (str == "disabled") return TestState::Disabled;
    if (str == "error") return TestState::Error;
    if (str == "timeout") return TestState::Timeout;
    return TestState::NotRun;
}

std::string RunTestProgram(const std::string& executable, const std::vector<std::string>& args) {
    std::vector<std::string> commandLine = {executable};
    commandLine.insert(commandLine.end(), args.begin(), args.end());
    RunOptions options;
    options.timeLimit = std::chrono::seconds(10);
    const ProgramRun run = RunProgram(commandLine, options);
    return run.output + run.error;
}

} // namespace CoderBox
} // namespace UltraCanvas
