// Apps/IDE/Debug/Testing/UCCatch2Adapter.cpp
// Catch2 Adapter Implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-29
// Author: UltraCanvas Framework / ULTRA IDE

#include "UCCatch2Adapter.h"
#include <sstream>
#include <fstream>
#include <algorithm>
#include "../../Build/UCPathUtf8.h"

namespace UltraCanvas {
namespace CoderBox {

UCCatch2Adapter::UCCatch2Adapter() {
    // Initialize regex patterns for Catch2 output
    // Catch2 v3 patterns
    testCaseStartPattern_ = std::regex(R"(^([^\n]+)\n-{50,})");
    testCaseEndPattern_ = std::regex(R"(^-{50,}\n)");
    sectionStartPattern_ = std::regex(R"(^\s+Section: (.+))");
    passedPattern_ = std::regex(R"(All tests passed \((\d+) assertions? in (\d+) test cases?\))");
    failedPattern_ = std::regex(R"(test cases?: (\d+) \| (\d+) passed \| (\d+) failed)");
    assertionPattern_ = std::regex(R"((.+):(\d+): FAILED:)");
    tagPattern_ = std::regex(R"(\[([^\]]+)\])");
    listTestPattern_ = std::regex(R"(^\s*(.+?)(?:\s+(\[[^\]]+\](?:\s*\[[^\]]+\])*))?$)");
}

bool UCCatch2Adapter::CanHandle(const std::string& executable) const {
    // Run executable with --list-tests to check if it's a Catch2 executable
    const std::string output = RunTestProgram(executable, {"--list-tests"});
    
    return IsCatch2Output(output);
}

bool UCCatch2Adapter::IsCatch2Output(const std::string& output) {
    // Check for Catch2 markers
    if (output.find("Catch v") != std::string::npos) return true;
    if (output.find("CATCH_VERSION") != std::string::npos) return true;
    if (output.find("All available test cases:") != std::string::npos) return true;
    if (output.find("test cases:") != std::string::npos && 
        output.find("assertions:") != std::string::npos) return true;
    
    // Check for Catch2 style test listing (indented with tags)
    std::regex catch2ListPattern(R"(\s+\w+.*\[[\w\-]+\])");
    return std::regex_search(output, catch2ListPattern);
}

int UCCatch2Adapter::GetCatch2Version(const std::string& executable) {
    const std::string output = RunTestProgram(executable, {"--version"});
    
    // Parse version from "Catch v2.x.x" or "Catch2 v3.x.x"
    std::regex versionPattern(R"(Catch2?\s+v(\d+))");
    std::smatch match;
    if (std::regex_search(output, match, versionPattern)) {
        return std::stoi(match[1].str());
    }
    
    return 3;
}

std::vector<TestCase> UCCatch2Adapter::DiscoverTests(const std::string& executable) {
    std::vector<TestCase> tests;
    
    catch2Version_ = GetCatch2Version(executable);
    
    // Use appropriate list command based on version
    std::string listArg = (catch2Version_ >= 3) ? "--list-tests" : "-l";
    const std::string output = RunTestProgram(executable, {listArg});
    
    tests = ParseTestList(output);
    suiteOfTest_.clear();
    for (const auto& test : tests) suiteOfTest_[test.fullName] = test.suiteName;
    return tests;
}

std::vector<TestCase> UCCatch2Adapter::ParseTestList(const std::string& output) {
    std::vector<TestCase> tests;
    std::istringstream stream(output);
    std::string line;
    
    // The suite and the state a test's tags give it
    auto applyTags = [](TestCase& test) {
        test.suiteName.clear();
        for (const auto& tag : test.tags) {
            if (tag != "." && tag.find("!") != 0) {
                test.suiteName = tag;
                break;
            }
        }
        if (test.suiteName.empty()) {
            test.suiteName = "Default";
        }
        for (const auto& tag : test.tags) {
            if (tag == "." || tag == "!hide" || tag == "!skip") {
                test.state = TestState::Skipped;   // hidden: listed, not run
                break;
            }
            // "!mayfail": still run, a failure not counted
        }
    };
    // The count at the end: "2 test cases", "1 test case", "3 matching test cases"
    static const std::regex countLine(R"(^\s*\d+ (matching )?test cases?\s*$)");
    
    // Skip header lines
    bool headerDone = false;
    
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Skip empty lines and header
        if (line.empty()) continue;
        if (line.find("All available") != std::string::npos ||
            line.find("Matching test cases") != std::string::npos) {
            headerDone = true;
            continue;
        }
        if (!headerDone && line.find("test case") == std::string::npos) continue;
        headerDone = true;
        
        if (std::regex_match(line, countLine)) continue;
        
        // Parse test line
        // Format: "  Test Name [tag1][tag2]" or "Test Name"
        
        // Trim leading whitespace
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos) continue;
        
        std::string testLine = line.substr(start);
        
        // Extract tags
        std::vector<std::string> tags = ExtractTags(testLine);
        
        // A line of tags alone: the tags of the test above it, where Catch2
        // (v2 and v3) lists them
        if (testLine[0] == '[' && !tags.empty()) {
            if (!tests.empty()) {
                TestCase& previous = tests.back();
                previous.tags.insert(previous.tags.end(), tags.begin(), tags.end());
                applyTags(previous);
            }
            continue;
        }
        
        // Remove tags from name
        std::string testName = testLine;
        size_t tagStart = testLine.find('[');
        if (tagStart != std::string::npos) {
            testName = testLine.substr(0, tagStart);
            // Trim trailing whitespace
            while (!testName.empty() && std::isspace(static_cast<unsigned char>(testName.back()))) {
                testName.pop_back();
            }
        }
        
        if (!testName.empty()) {
            TestCase test;
            test.name = testName;
            test.fullName = testName;
            test.tags = tags;
            test.state = TestState::NotRun;
            applyTags(test);
            tests.push_back(test);
        }
    }
    
    return tests;
}

std::vector<std::string> UCCatch2Adapter::ExtractTags(const std::string& testLine) {
    std::vector<std::string> tags;
    
    std::sregex_iterator it(testLine.begin(), testLine.end(), tagPattern_);
    std::sregex_iterator end;
    
    while (it != end) {
        tags.push_back((*it)[1].str());
        ++it;
    }
    
    return tags;
}

std::vector<std::string> UCCatch2Adapter::ParseTagList(const std::string& output) {
    std::vector<std::string> tags;
    std::istringstream stream(output);
    std::string line;
    
    while (std::getline(stream, line)) {
        // Format: "[tag] - count tests"
        std::smatch match;
        if (std::regex_search(line, match, tagPattern_)) {
            tags.push_back(match[1].str());
        }
    }
    
    return tags;
}

std::vector<std::string> UCCatch2Adapter::BuildCommandLine(const TestDebugConfig& config) {
    std::vector<std::string> args;
    
    // Test filter
    std::string filter = config.filter.ToCatch2Filter();
    if (!filter.empty()) {
        args.push_back(filter);
    }
    
    // Reporter: the console's, read as the run goes (ParseOutput); Catch2 3
    // takes a second, the results as XML in the working directory. (Catch2 2
    // takes one: XML alone would leave nothing to read until the end.)
    if (catch2Version_ >= 3 && !config.workingDirectory.empty()) {
        args.push_back("--reporter");
        args.push_back("xml::out=" + PathToUtf8(PathFromUtf8(config.workingDirectory) / "test_results.xml"));
        args.push_back("--reporter");
        args.push_back("console::out=-");
    }
    
    // Verbosity
    args.push_back("-s");  // Show successful tests too
    
    // Duration
    args.push_back("-d");
    args.push_back("yes");
    
    // Abort on failure
    if (config.stopOnFirstFailure) {
        args.push_back("-a");
    }
    
    // Break into debugger on failure
    if (config.breakOnFailure) {
        args.push_back("-b");
    }
    
    // Seed for randomization
    if (config.shuffleTests) {
        args.push_back("--order");
        args.push_back("rand");
        if (config.randomSeed > 0) {
            args.push_back("--rng-seed");
            args.push_back(std::to_string(config.randomSeed));
        }
    }
    
    // Add any custom arguments
    for (const auto& arg : config.arguments) {
        args.push_back(arg);
    }
    
    return args;
}

void UCCatch2Adapter::ParseOutput(const std::string& output, TestRunResult& result) {
    ParseConsoleOutput(output, result);
}

// The console reporter with -s, test by test:
//   -----------------------------------------   (opens the header)
//   Subtracts                                    (the test)
//     a section                                  (its sections, if any)
//   -----------------------------------------   (closes it)
//   c2.cpp:3                                     (where the test is)
//   .........................................
//   c2.cpp:3: PASSED:  / c2.cpp:3: FAILED:       (each assertion; the
//     CHECK( 3 - 1 == 1 )                         expression and expansion
//   with expansion:                               follow, to a blank line)
//     2 == 1
//   0.000 s: Subtracts                           (with -d yes)
// A test with sections repeats its header for each, and ends when another
// begins or the run does (a line of "="). Visual C++ builds print a place
// as "file(3)" rather than "file:3".
void UCCatch2Adapter::BeginRun() {
    runTest_.clear();
    runTestFailed_ = false;
    runTestSkipped_ = false;
    header_ = Header::Nothing;
    collectingFailure_ = false;
}

TestCase* UCCatch2Adapter::RunTest(TestRunResult& result) {
    if (runTest_.empty()) return nullptr;
    for (auto& suite : result.suites) {
        for (auto& test : suite.tests) {
            if (test.fullName == runTest_) return &test;
        }
    }
    // Not in the run yet: in the suite discovery gave it (its first tag)
    auto known = suiteOfTest_.find(runTest_);
    const std::string suiteName = known != suiteOfTest_.end() ? known->second : "Default";
    TestCase test;
    test.name = runTest_;
    test.fullName = runTest_;
    test.suiteName = suiteName;
    for (auto& suite : result.suites) {
        if (suite.name == suiteName) {
            suite.tests.push_back(test);
            return &suite.tests.back();
        }
    }
    result.suites.push_back(TestSuite(suiteName));
    result.suites.back().tests.push_back(test);
    return &result.suites.back().tests.back();
}

void UCCatch2Adapter::FinishRunTest(TestRunResult& result) {
    if (TestCase* test = RunTest(result)) {
        test->state = runTestFailed_ ? TestState::Failed : runTestSkipped_ ? TestState::Skipped : TestState::Passed;
    }
    runTest_.clear();
    runTestFailed_ = false;
    runTestSkipped_ = false;
    collectingFailure_ = false;
}

void UCCatch2Adapter::ParseConsoleOutput(const std::string& output, TestRunResult& result) {
    static const std::regex place(R"(^(.+?)(?::(\d+)|\((\d+)\))$)");
    static const std::regex assertion(R"(^(.+?)(?::(\d+)|\((\d+)\)): (PASSED|FAILED|SKIPPED)(.*)$)");
    static const std::regex duration(R"(^(\d+(?:\.\d+)?) s: (.+)$)");
    auto ruleOf = [](const std::string& line, char c) {
        return line.size() > 50 && line.find_first_not_of(c) == std::string::npos;
    };
    
    std::istringstream stream(output);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch match;
        
        if (ruleOf(line, '-')) {
            header_ = header_ == Header::Nothing ? Header::Name : Header::Place;
            continue;
        }
        if (header_ == Header::Name) {
            std::string name = line;
            name.erase(0, name.find_first_not_of(" \t"));
            name.erase(name.find_last_not_of(" \t") + 1);
            if (name != runTest_) {   // the same name: its next section
                FinishRunTest(result);
                runTest_ = name;
                if (TestCase* test = RunTest(result)) test->state = TestState::Running;
            }
            header_ = Header::Sections;
            continue;
        }
        if (header_ == Header::Sections) continue;   // a section's name
        if (header_ == Header::Place) {
            header_ = Header::Nothing;
            TestCase* test = RunTest(result);
            if (test && test->sourceFile.empty() && std::regex_match(line, match, place)) {
                test->sourceFile = match[1].str();
                test->sourceLine = std::stoi(match[2].matched ? match[2].str() : match[3].str());
            }
            continue;
        }
        if (ruleOf(line, '=')) {   // the run's end, its totals below
            FinishRunTest(result);
            continue;
        }
        if (std::regex_match(line, match, assertion)) {
            collectingFailure_ = false;
            TestCase* test = RunTest(result);
            if (!test) continue;
            const std::string kind = match[4].str();
            if (kind == "SKIPPED") {
                runTestSkipped_ = true;
            } else if (kind == "FAILED" && match[5].str() == ":") {   // not "FAILED - but was ok:"
                if (!runTestFailed_) test->errorMessage.clear();
                runTestFailed_ = true;
                if (!test->errorMessage.empty()) test->errorMessage += "\n";
                test->errorMessage += line;
                test->stackTrace += match[1].str() + ":" + (match[2].matched ? match[2].str() : match[3].str()) + "\n";
                collectingFailure_ = true;
            }
            continue;
        }
        if (collectingFailure_) {
            if (line.empty()) {
                collectingFailure_ = false;
            } else if (TestCase* test = RunTest(result)) {
                test->errorMessage += "\n" + line;
            }
            continue;
        }
        if (std::regex_match(line, match, duration) && match[2].str() == runTest_) {
            if (TestCase* test = RunTest(result)) {
                test->duration = std::chrono::milliseconds(
                    static_cast<long long>(std::stod(match[1].str()) * 1000.0 + 0.5));
            }
        }
    }
}

void UCCatch2Adapter::ParseSection(const std::string& sectionOutput, TestCase& test) {
    // Sections in Catch2 are nested test scopes
    // Parse section-specific failures
}

TestState UCCatch2Adapter::ParseTestResult(const std::string& testOutput) {
    if (testOutput.find("PASSED") != std::string::npos) {
        return TestState::Passed;
    }
    if (testOutput.find("FAILED") != std::string::npos) {
        return TestState::Failed;
    }
    if (testOutput.find("SKIPPED") != std::string::npos) {
        return TestState::Skipped;
    }
    return TestState::NotRun;
}

TestRunResult UCCatch2Adapter::ParseXMLOutput(const std::string& xmlContent) {
    TestRunResult result;
    
    // Parse Catch2 XML format
    // <Catch2TestRun> or <Catch> root element
    // <TestCase name="..."> elements
    
    // Simple regex-based parsing (use proper XML parser in production)
    std::regex testCasePattern(R"re(<TestCase name="([^"]+)"[^>]*>)re");
    std::regex resultPattern(R"re(<OverallResult success="([^"]+)")re");
    std::regex durationPattern(R"re(durationInSeconds="([^"]+)")re");
    std::regex failurePattern(R"(<Failure[^>]*>([\s\S]*?)</Failure>)");
    
    std::sregex_iterator it(xmlContent.begin(), xmlContent.end(), testCasePattern);
    std::sregex_iterator end;
    
    TestSuite defaultSuite("Default");
    
    while (it != end) {
        TestCase test;
        test.name = (*it)[1].str();
        test.fullName = test.name;
        
        // Find closing tag and extract details
        // ... simplified for brevity
        
        defaultSuite.tests.push_back(test);
        ++it;
    }
    
    if (!defaultSuite.tests.empty()) {
        result.suites.push_back(defaultSuite);
    }
    
    result.CalculateTotals();
    return result;
}

TestRunResult UCCatch2Adapter::ParseJUnitOutput(const std::string& xmlPath) {
    TestRunResult result;
    
    std::ifstream file(PathFromUtf8(xmlPath));   // UTF-8, as every path
    if (!file.is_open()) return result;
    
    std::string content((std::istreambuf_iterator<char>(file)),
                         std::istreambuf_iterator<char>());
    
    // JUnit format parsing similar to Google Test
    std::regex testsuitePattern(R"re(<testsuite[^>]+name="([^"]+)"[^>]+tests="(\d+)"[^>]+failures="(\d+)")re");
    std::regex testcasePattern(R"re(<testcase[^>]+name="([^"]+)"[^>]+classname="([^"]+)"[^>]+time="([^"]+)")re");
    
    std::smatch match;
    std::string::const_iterator searchStart = content.cbegin();
    
    while (std::regex_search(searchStart, content.cend(), match, testsuitePattern)) {
        TestSuite suite;
        suite.name = match[1].str();
        
        result.suites.push_back(suite);
        searchStart = match.suffix().first;
    }
    
    result.CalculateTotals();
    return result;
}

bool UCCatch2Adapter::ExtractTestLocation(const std::string& sourceFile,
                                           const std::string& testName,
                                           std::string& file, int& line) {
    std::ifstream source(PathFromUtf8(sourceFile));
    if (!source.is_open()) return false;
    
    std::string content((std::istreambuf_iterator<char>(source)),
                         std::istreambuf_iterator<char>());
    
    // Look for TEST_CASE, SCENARIO, SECTION macros
    std::vector<std::string> patterns = {
        R"(TEST_CASE\s*\(\s*")" + testName + R"("\s*[,)])",
        R"(SCENARIO\s*\(\s*")" + testName + R"("\s*[,)])",
        R"(SECTION\s*\(\s*")" + testName + R"("\s*\))"
    };
    
    for (const auto& pattern : patterns) {
        std::regex re(pattern);
        std::smatch match;
        if (std::regex_search(content, match, re)) {
            size_t pos = match.position();
            int lineNum = 1;
            for (size_t i = 0; i < pos; i++) {
                if (content[i] == '\n') lineNum++;
            }
            
            file = sourceFile;
            line = lineNum;
            return true;
        }
    }
    
    return false;
}

} // namespace CoderBox
} // namespace UltraCanvas
