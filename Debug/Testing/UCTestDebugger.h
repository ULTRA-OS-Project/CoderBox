// Apps/IDE/Debug/Testing/UCTestDebugger.h
// Test Debugger for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-29
// Author: UltraCanvas Framework / ULTRA IDE
#pragma once

#include "../Core/UCDebugManager.h"
#include "../../Build/UCProcess.h"
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <functional>
#include <chrono>
#include <atomic>
#include <mutex>
#include <set>
#include <thread>

namespace UltraCanvas {
namespace CoderBox {

/**
 * @brief Test framework type
 */
enum class TestFramework {
    Unknown,
    GoogleTest,
    Catch2,
    Boost,
    CppUnit,
    DocTest,
    Custom
};

/**
 * @brief Test execution state
 */
enum class TestState {
    NotRun,
    Running,
    Passed,
    Failed,
    Skipped,
    Disabled,
    Error,
    Timeout
};

/**
 * @brief Single test case
 */
struct TestCase {
    std::string id;                     // Unique identifier
    std::string name;                   // Test name
    std::string suiteName;              // Suite/fixture name
    std::string fullName;               // Full qualified name
    std::string sourceFile;             // Source file path
    int sourceLine = 0;                 // Line number
    TestState state = TestState::NotRun;
    std::string errorMessage;           // Failure message
    std::string stackTrace;             // Stack trace on failure
    std::chrono::milliseconds duration{0};
    std::vector<std::string> tags;      // Test tags (Catch2)
    bool isParameterized = false;       // Parameterized test
    std::string parameterInfo;          // Parameter description
    
    TestCase() = default;
    TestCase(const std::string& n, const std::string& suite = "")
        : name(n), suiteName(suite), fullName(suite.empty() ? n : suite + "." + n) {}
};

/**
 * @brief Test suite (group of tests)
 */
struct TestSuite {
    std::string name;
    std::string sourceFile;
    int sourceLine = 0;
    std::vector<TestCase> tests;
    int passedCount = 0;
    int failedCount = 0;
    int skippedCount = 0;
    std::chrono::milliseconds duration{0};
    
    TestSuite() = default;
    TestSuite(const std::string& n) : name(n) {}
    
    void UpdateCounts();
};

/**
 * @brief Test run result
 */
struct TestRunResult {
    std::string runId;
    std::chrono::system_clock::time_point startTime;
    std::chrono::system_clock::time_point endTime;
    std::chrono::milliseconds totalDuration{0};
    int totalTests = 0;
    int passedTests = 0;
    int failedTests = 0;
    int skippedTests = 0;
    int errorTests = 0;
    std::vector<TestSuite> suites;
    std::string outputLog;
    bool success = false;
    
    void CalculateTotals();
};

/**
 * @brief Test filter for selective execution
 */
struct TestFilter {
    std::string pattern;                // Name pattern (supports wildcards)
    std::vector<std::string> tags;      // Include tags
    std::vector<std::string> excludeTags; // Exclude tags
    std::vector<std::string> suites;    // Specific suites
    std::vector<std::string> tests;     // Specific tests
    bool includeDisabled = false;
    
    bool Matches(const TestCase& test) const;
    std::string ToGoogleTestFilter() const;
    std::string ToCatch2Filter() const;
};

/**
 * @brief Test debug configuration
 */
struct TestDebugConfig {
    TestFramework framework = TestFramework::Unknown;
    std::string executablePath;
    std::string workingDirectory;
    std::vector<std::string> arguments;
    std::map<std::string, std::string> environment;
    TestFilter filter;
    bool breakOnFailure = true;         // Break when test fails
    bool breakOnException = true;       // Break on test exception
    bool stopOnFirstFailure = false;    // Stop run on first failure
    int timeout = 60000;                // Test timeout in ms
    bool captureOutput = true;
    bool shuffleTests = false;
    int repeatCount = 1;
    int randomSeed = 0;
};

/**
 * @brief Test adapter interface
 */
class ITestAdapter {
public:
    virtual ~ITestAdapter() = default;
    
    virtual TestFramework GetFramework() const = 0;
    virtual std::string GetName() const = 0;
    
    virtual bool CanHandle(const std::string& executable) const = 0;
    virtual std::vector<TestCase> DiscoverTests(const std::string& executable) = 0;
    virtual std::vector<std::string> BuildCommandLine(const TestDebugConfig& config) = 0;
    // A run's output, a few whole lines at a time as the program prints them:
    // the run's tests added to @p result as they start and end. BeginRun
    // comes first, once per run - what one run's lines left unfinished is
    // not the next run's.
    virtual void BeginRun() {}
    virtual void ParseOutput(const std::string& output, TestRunResult& result) = 0;
    virtual TestState ParseTestResult(const std::string& testOutput) = 0;
};

/**
 * @brief Test debugger
 * 
 * Integrates unit test frameworks with the debugger, allowing
 * test discovery, selective execution, and debugging of failing tests.
 *
 * A run (RunTests and the like) starts the test program itself, as every
 * program CoderBox runs (PipedProcess); a debug run (DebugAllTests,
 * DebugTest) starts it through the debug manager. Either way the program's
 * output is read as it comes, and the run ends when the program does. The
 * callbacks come from the thread that reads it - a UI marshals them.
 */
class UCTestDebugger {
public:
    UCTestDebugger();
    ~UCTestDebugger();
    
    // =========================================================================
    // INITIALIZATION
    // =========================================================================
    
    // Its program output and the end of its sessions are passed on to the
    // handlers it had (set the app's own first), then read for a debug run.
    void SetDebugManager(UCDebugManager* manager);
    void RegisterAdapter(std::shared_ptr<ITestAdapter> adapter);
    void UnregisterAdapter(TestFramework framework);
    
    // =========================================================================
    // TEST DISCOVERY
    // =========================================================================
    
    /**
     * @brief Discover tests in executable
     */
    std::vector<TestCase> DiscoverTests(const std::string& executable);
    
    /**
     * @brief Detect test framework
     */
    TestFramework DetectFramework(const std::string& executable);
    
    /**
     * @brief Get discovered tests
     */
    const std::vector<TestSuite>& GetTestSuites() const { return suites_; }
    
    /**
     * @brief Find test by name
     */
    const TestCase* FindTest(const std::string& fullName) const;
    
    /**
     * @brief Clear discovered tests
     */
    void ClearTests();
    
    // =========================================================================
    // TEST EXECUTION
    // =========================================================================
    
    /**
     * @brief Run all tests
     */
    bool RunAllTests(const TestDebugConfig& config);
    
    /**
     * @brief Run specific tests: the test program itself, no debugger (and
     * no break-on-failure, which only a debugger takes)
     */
    bool RunTests(const TestDebugConfig& config, const std::vector<std::string>& testNames);
    
    /**
     * @brief Run single test
     */
    bool RunTest(const TestDebugConfig& config, const std::string& testName);
    
    /**
     * @brief Run failed tests from last run
     */
    bool RunFailedTests(const TestDebugConfig& config);
    
    /**
     * @brief Debug all tests
     */
    bool DebugAllTests(const TestDebugConfig& config);
    
    /**
     * @brief Debug specific test
     */
    bool DebugTest(const TestDebugConfig& config, const std::string& testName);
    
    /**
     * @brief Stop current test run
     */
    void StopTestRun();
    
    /**
     * @brief Check if tests are running
     */
    bool IsRunning() const { return isRunning_; }

    /**
     * @brief Until the run in progress has ended (its callbacks called), or
     * for timeoutMs at most: whether it has
     */
    bool WaitForRun(int timeoutMs);
    
    // =========================================================================
    // RESULTS
    // =========================================================================
    
    /**
     * @brief Get last test run result (a copy: a run in progress changes it)
     */
    TestRunResult GetLastResult() const;
    
    /**
     * @brief Get test run history
     */
    std::vector<TestRunResult> GetRunHistory() const;
    
    /**
     * @brief Clear run history
     */
    void ClearHistory();
    
    /**
     * @brief Export results to file
     */
    bool ExportResults(const std::string& filePath, const std::string& format = "xml");
    
    // =========================================================================
    // BREAKPOINTS
    // =========================================================================
    
    /**
     * @brief Set breakpoint on test entry
     */
    void SetTestBreakpoint(const std::string& testName);
    
    /**
     * @brief Remove test breakpoint
     */
    void RemoveTestBreakpoint(const std::string& testName);
    
    /**
     * @brief Set breakpoint on test failure assertion
     */
    void SetFailureBreakpoint(bool enable = true);
    
    // =========================================================================
    // CALLBACKS
    // =========================================================================
    
    std::function<void(const TestCase&)> onTestStarted;
    std::function<void(const TestCase&)> onTestFinished;
    std::function<void(const TestSuite&)> onSuiteStarted;
    std::function<void(const TestSuite&)> onSuiteFinished;
    std::function<void(const TestRunResult&)> onRunStarted;
    std::function<void(const TestRunResult&)> onRunFinished;
    std::function<void(const std::string&)> onOutput;
    std::function<void(const std::string&)> onError;
    
private:
    ITestAdapter* GetAdapter(TestFramework framework);
    ITestAdapter* GetAdapterForExecutable(const std::string& executable);
    ITestAdapter* AdapterFor(const TestDebugConfig& config);
    void BeginRun(const TestDebugConfig& config, ITestAdapter* adapter, bool debugging);
    void FinishRun();
    void ProcessTestOutput(const std::string& output);
    void UpdateTestState(const std::string& testName, TestState state, 
                         const std::string& message = "");
    void ReleaseDebugManager();
    void JoinRunThread();
    std::string GenerateRunId();
    
    UCDebugManager* debugManager_ = nullptr;
    std::function<void(const std::string&)> previousProgramOutput_;
    std::function<void(DebugSessionState, DebugSessionState)> previousStateChange_;
    std::map<TestFramework, std::shared_ptr<ITestAdapter>> adapters_;
    
    std::vector<TestSuite> suites_;
    std::map<std::string, TestCase*> testMap_;  // Quick lookup
    
    // The run's result, written by the thread that reads the program
    mutable std::mutex resultMutex_;
    TestRunResult lastResult_;
    std::vector<TestRunResult> runHistory_;
    size_t maxHistorySize_ = 50;
    std::string partialLine_;   // the program's output after its last line end
    ITestAdapter* runAdapter_ = nullptr;
    
    std::atomic<bool> isRunning_{false};
    std::atomic<bool> debugging_{false};   // the run is a debug session's
    TestDebugConfig currentConfig_;
    
    // A run without the debugger: the program, and the thread reading it
    PipedProcess runProcess_;
    std::thread runThread_;
    
    // Breakpoints a debug run added, removed before the next one adds its own
    std::vector<int> runBreakpointIds_;
    
    // Test breakpoints
    std::set<std::string> testBreakpoints_;
    bool breakOnFailure_ = true;
};

// ============================================================================
// HELPER FUNCTIONS
// ============================================================================

std::string TestFrameworkToString(TestFramework framework);
TestFramework StringToTestFramework(const std::string& str);

std::string TestStateToString(TestState state);
TestState StringToTestState(const std::string& str);

// What a test program prints when started with @p args - its output, then
// its error output (what "2>&1" gave, not interleaved) - started as every
// program CoderBox runs (RunProgram): no shell, which split a path with a
// space and, on Windows, read it in the ANSI code page. Ten seconds at most:
// an adapter's CanHandle may be asked about a program that is no test
// program and would not end by itself. (UCTestTypes.cpp)
std::string RunTestProgram(const std::string& executable, const std::vector<std::string>& args);

} // namespace CoderBox
} // namespace UltraCanvas
