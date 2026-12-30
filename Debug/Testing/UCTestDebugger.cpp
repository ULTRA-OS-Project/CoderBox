// Apps/IDE/Debug/Testing/UCTestDebugger.cpp
// Test Debugger Implementation for ULTRA IDE
// Version: 1.1.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / ULTRA IDE
// (The test types' own functions - TestFilter, TestSuite, TestRunResult -
// and the names of frameworks and states: UCTestTypes.cpp)

#include "UCTestDebugger.h"
#include "../../Build/UCPathUtf8.h"
#include <sstream>
#include <algorithm>
#include <ctime>
#include <fstream>

namespace UltraCanvas {
namespace CoderBox {

namespace {
// Text for an XML attribute or element
std::string XmlEscaped(const std::string& text) {
    std::string escaped;
    for (char c : text) {
        switch (c) {
            case '&': escaped += "&amp;"; break;
            case '<': escaped += "&lt;"; break;
            case '>': escaped += "&gt;"; break;
            case '"': escaped += "&quot;"; break;
            default: escaped += c;
        }
    }
    return escaped;
}

std::string JsonEscaped(const std::string& text) {
    std::string escaped;
    for (char c : text) {
        if (c == '"' || c == '\\') escaped += '\\';
        if (c == '\n') { escaped += "\\n"; continue; }
        escaped += c;
    }
    return escaped;
}

bool Finished(TestState state) {
    return state == TestState::Passed || state == TestState::Failed || state == TestState::Skipped ||
           state == TestState::Error || state == TestState::Timeout;
}
} // namespace

// ============================================================================
// UCTestDebugger
// ============================================================================

UCTestDebugger::UCTestDebugger() = default;

UCTestDebugger::~UCTestDebugger() {
    StopTestRun();
    JoinRunThread();
    ReleaseDebugManager();
}

void UCTestDebugger::SetDebugManager(UCDebugManager* manager) {
    ReleaseDebugManager();
    debugManager_ = manager;
    if (!debugManager_) return;

    // The test results are in the program's output (not the debugger's own),
    // and a debug run ends with its session. The handlers it had - the app's -
    // are called first: replaced, the app's debug output would stop.
    previousProgramOutput_ = debugManager_->onProgramOutput;
    debugManager_->onProgramOutput = [this](const std::string& output) {
        if (previousProgramOutput_) previousProgramOutput_(output);
        if (debugging_) ProcessTestOutput(output);
    };
    previousStateChange_ = debugManager_->onStateChange;
    debugManager_->onStateChange = [this](DebugSessionState oldState, DebugSessionState newState) {
        if (previousStateChange_) previousStateChange_(oldState, newState);
        if (debugging_ && (newState == DebugSessionState::Terminated || newState == DebugSessionState::Inactive ||
                           newState == DebugSessionState::ErrorState)) {
            FinishRun();
        }
    };
}

void UCTestDebugger::ReleaseDebugManager() {
    if (!debugManager_) return;
    debugManager_->onProgramOutput = previousProgramOutput_;
    debugManager_->onStateChange = previousStateChange_;
    previousProgramOutput_ = nullptr;
    previousStateChange_ = nullptr;
    debugManager_ = nullptr;
}

void UCTestDebugger::RegisterAdapter(std::shared_ptr<ITestAdapter> adapter) {
    if (adapter) {
        adapters_[adapter->GetFramework()] = adapter;
    }
}

void UCTestDebugger::UnregisterAdapter(TestFramework framework) {
    adapters_.erase(framework);
}

ITestAdapter* UCTestDebugger::GetAdapter(TestFramework framework) {
    auto it = adapters_.find(framework);
    return (it != adapters_.end()) ? it->second.get() : nullptr;
}

ITestAdapter* UCTestDebugger::GetAdapterForExecutable(const std::string& executable) {
    for (auto& pair : adapters_) {
        if (pair.second->CanHandle(executable)) {
            return pair.second.get();
        }
    }
    return nullptr;
}

ITestAdapter* UCTestDebugger::AdapterFor(const TestDebugConfig& config) {
    ITestAdapter* adapter = GetAdapter(config.framework);
    return adapter ? adapter : GetAdapterForExecutable(config.executablePath);
}

std::vector<TestCase> UCTestDebugger::DiscoverTests(const std::string& executable) {
    std::vector<TestCase> allTests;

    ITestAdapter* adapter = GetAdapterForExecutable(executable);
    if (!adapter) {
        // Try to detect framework
        TestFramework framework = DetectFramework(executable);
        adapter = GetAdapter(framework);
    }

    if (adapter) {
        allTests = adapter->DiscoverTests(executable);
    }

    // Organize into suites: every suite and test in place first, then the
    // lookup - a pointer taken while the vectors still grow would dangle
    suites_.clear();
    testMap_.clear();
    std::map<std::string, size_t> suiteIndex;
    for (const auto& test : allTests) {
        const std::string suiteName = test.suiteName.empty() ? "Default" : test.suiteName;
        auto found = suiteIndex.find(suiteName);
        if (found == suiteIndex.end()) {
            found = suiteIndex.emplace(suiteName, suites_.size()).first;
            suites_.push_back(TestSuite(suiteName));
        }
        suites_[found->second].tests.push_back(test);
    }
    for (auto& suite : suites_) {
        for (auto& test : suite.tests) {
            testMap_[test.fullName] = &test;
        }
    }

    return allTests;
}

TestFramework UCTestDebugger::DetectFramework(const std::string& executable) {
    // Try each adapter
    for (auto& pair : adapters_) {
        if (pair.second->CanHandle(executable)) {
            return pair.first;
        }
    }

    return TestFramework::Unknown;
}

const TestCase* UCTestDebugger::FindTest(const std::string& fullName) const {
    auto it = testMap_.find(fullName);
    return (it != testMap_.end()) ? it->second : nullptr;
}

void UCTestDebugger::ClearTests() {
    suites_.clear();
    testMap_.clear();
}

// ============================================================================
// RUNS
// ============================================================================

void UCTestDebugger::BeginRun(const TestDebugConfig& config, ITestAdapter* adapter, bool debugging) {
    TestRunResult started;
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        currentConfig_ = config;
        runAdapter_ = adapter;
        partialLine_.clear();
        lastResult_ = TestRunResult();
        lastResult_.runId = GenerateRunId();
        lastResult_.startTime = std::chrono::system_clock::now();
        started = lastResult_;
    }
    if (adapter) adapter->BeginRun();
    debugging_ = debugging;
    isRunning_ = true;
    if (onRunStarted) onRunStarted(started);
}

void UCTestDebugger::FinishRun() {
    // Once: a stopped debug run ends both by StopTestRun and by its session
    bool wasRunning = true;
    if (!isRunning_.compare_exchange_strong(wasRunning, false)) return;

    TestRunResult finished;
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        lastResult_.endTime = std::chrono::system_clock::now();
        lastResult_.CalculateTotals();
        if (lastResult_.totalDuration.count() == 0) {
            lastResult_.totalDuration = std::chrono::duration_cast<std::chrono::milliseconds>(
                lastResult_.endTime - lastResult_.startTime);
        }
        runHistory_.push_back(lastResult_);
        while (runHistory_.size() > maxHistorySize_) {
            runHistory_.erase(runHistory_.begin());
        }
        finished = lastResult_;
    }
    debugging_ = false;
    if (onRunFinished) onRunFinished(finished);
}

void UCTestDebugger::JoinRunThread() {
    if (runThread_.joinable() && runThread_.get_id() != std::this_thread::get_id()) {
        runThread_.join();
    }
}

bool UCTestDebugger::WaitForRun(int timeoutMs) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (isRunning_) {
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

bool UCTestDebugger::RunAllTests(const TestDebugConfig& config) {
    if (isRunning_) return false;

    TestDebugConfig cfg = config;
    cfg.filter = TestFilter();  // No filter - run all

    return RunTests(cfg, {});
}

bool UCTestDebugger::RunTests(const TestDebugConfig& config,
                               const std::vector<std::string>& testNames) {
    if (isRunning_) return false;
    JoinRunThread();   // the run before, ended: its thread is done

    ITestAdapter* adapter = AdapterFor(config);
    if (!adapter) {
        if (onError) onError("No suitable test adapter found");
        return false;
    }

    TestDebugConfig runConfig = config;
    if (!testNames.empty()) {
        runConfig.filter.tests = testNames;
    }
    // No debugger to take the break: a failing test would end the run there
    runConfig.breakOnFailure = false;

    std::vector<std::string> command = {config.executablePath};
    for (auto& arg : adapter->BuildCommandLine(runConfig)) command.push_back(arg);

    RunOptions options;
    options.workDir = config.workingDirectory;
    for (const auto& variable : config.environment) options.environment.push_back(variable);

    BeginRun(runConfig, adapter, false);
    runProcess_.ClosePipes();
    if (!runProcess_.Start(command, options, PipedProcess::ErrorOutput::WithOutput)) {
        if (onError) onError("Failed to start the test program " + config.executablePath);
        FinishRun();
        return false;
    }

    // The program's output as it comes, then its end
    runThread_ = std::thread([this] {
        char buffer[4096];
        int n;
        while ((n = runProcess_.ReadOutput(buffer, static_cast<int>(sizeof(buffer)), 100)) >= 0) {
            if (n > 0) ProcessTestOutput(std::string(buffer, static_cast<size_t>(n)));
        }
        runProcess_.Wait();
        ProcessTestOutput("\n");   // a last line without its line end
        runProcess_.ClosePipes();
        FinishRun();
    });
    return true;
}

bool UCTestDebugger::RunTest(const TestDebugConfig& config, const std::string& testName) {
    return RunTests(config, {testName});
}

bool UCTestDebugger::RunFailedTests(const TestDebugConfig& config) {
    std::vector<std::string> failedTests;
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        for (const auto& suite : lastResult_.suites) {
            for (const auto& test : suite.tests) {
                if (test.state == TestState::Failed || test.state == TestState::Error) {
                    failedTests.push_back(test.fullName);
                }
            }
        }
    }

    if (failedTests.empty()) {
        return true;  // Nothing to run
    }

    return RunTests(config, failedTests);
}

bool UCTestDebugger::DebugAllTests(const TestDebugConfig& config) {
    if (isRunning_ || !debugManager_) return false;
    JoinRunThread();

    ITestAdapter* adapter = AdapterFor(config);
    if (!adapter) {
        if (onError) onError("No suitable test adapter found");
        return false;
    }

    // The breakpoints the last debug run added go; this one adds its own
    for (int id : runBreakpointIds_) debugManager_->RemoveBreakpoint(id);
    runBreakpointIds_.clear();

    DebugLaunchConfig launchConfig;
    launchConfig.executablePath = config.executablePath;
    // Stopped at a failure, once: Google Test at a breakpoint where it reports
    // the failure, a frame above the test - not also at the trap
    // --gtest_break_on_failure sets off after it, a second stop for the same
    // failure; Catch2 by its own -b, at failures only
    TestDebugConfig commandConfig = config;
    if (config.breakOnFailure && adapter->GetFramework() == TestFramework::GoogleTest) {
        commandConfig.breakOnFailure = false;
        SetFailureBreakpoint(true);
    }
    launchConfig.arguments = adapter->BuildCommandLine(commandConfig);
    launchConfig.workingDirectory = config.workingDirectory;
    launchConfig.environment = config.environment;
    launchConfig.stopOnEntry = false;

    // Set breakpoints on specific tests
    for (const auto& testBp : testBreakpoints_) {
        const TestCase* test = FindTest(testBp);
        if (test && !test->sourceFile.empty() && test->sourceLine > 0) {
            const int id = debugManager_->AddBreakpoint(test->sourceFile, test->sourceLine);
            if (id >= 0) runBreakpointIds_.push_back(id);
        }
    }

    BeginRun(config, adapter, true);
    if (!debugManager_->StartDebugging(launchConfig)) {
        if (onError) onError("Failed to launch test executable for debugging");
        FinishRun();
        return false;
    }

    return true;
}

bool UCTestDebugger::DebugTest(const TestDebugConfig& config, const std::string& testName) {
    TestDebugConfig cfg = config;
    cfg.filter.tests = {testName};

    // Set breakpoint on this specific test
    SetTestBreakpoint(testName);

    return DebugAllTests(cfg);
}

void UCTestDebugger::StopTestRun() {
    if (isRunning_) {
        if (debugging_) {
            if (debugManager_) debugManager_->StopDebugging();
            FinishRun();
        } else {
            runProcess_.Stop(500);   // its thread then finishes the run
        }
    }
    JoinRunThread();
}

TestRunResult UCTestDebugger::GetLastResult() const {
    std::lock_guard<std::mutex> lock(resultMutex_);
    return lastResult_;
}

std::vector<TestRunResult> UCTestDebugger::GetRunHistory() const {
    std::lock_guard<std::mutex> lock(resultMutex_);
    return runHistory_;
}

void UCTestDebugger::ClearHistory() {
    std::lock_guard<std::mutex> lock(resultMutex_);
    runHistory_.clear();
}

bool UCTestDebugger::ExportResults(const std::string& filePath, const std::string& format) {
    const TestRunResult result = GetLastResult();
    std::ofstream file(PathFromUtf8(filePath), std::ios::binary);   // UTF-8, as every path
    if (!file.is_open()) return false;

    if (format == "xml" || format == "junit") {
        // JUnit XML format
        file << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        file << "<testsuites tests=\"" << result.totalTests
             << "\" failures=\"" << result.failedTests
             << "\" errors=\"" << result.errorTests
             << "\" time=\"" << result.totalDuration.count() / 1000.0 << "\">\n";

        for (const auto& suite : result.suites) {
            file << "  <testsuite name=\"" << XmlEscaped(suite.name)
                 << "\" tests=\"" << suite.tests.size()
                 << "\" failures=\"" << suite.failedCount
                 << "\" time=\"" << suite.duration.count() / 1000.0 << "\">\n";

            for (const auto& test : suite.tests) {
                file << "    <testcase name=\"" << XmlEscaped(test.name)
                     << "\" classname=\"" << XmlEscaped(test.suiteName)
                     << "\" time=\"" << test.duration.count() / 1000.0 << "\"";

                if (test.state == TestState::Failed) {
                    file << ">\n      <failure message=\"" << XmlEscaped(test.errorMessage) << "\">"
                         << XmlEscaped(test.stackTrace) << "</failure>\n    </testcase>\n";
                } else if (test.state == TestState::Skipped) {
                    file << ">\n      <skipped/>\n    </testcase>\n";
                } else {
                    file << "/>\n";
                }
            }

            file << "  </testsuite>\n";
        }

        file << "</testsuites>\n";
    } else if (format == "json") {
        // JSON format
        file << "{\n";
        file << "  \"totalTests\": " << result.totalTests << ",\n";
        file << "  \"passed\": " << result.passedTests << ",\n";
        file << "  \"failed\": " << result.failedTests << ",\n";
        file << "  \"duration\": " << result.totalDuration.count() << ",\n";
        file << "  \"suites\": [\n";

        for (size_t i = 0; i < result.suites.size(); i++) {
            const auto& suite = result.suites[i];
            if (i > 0) file << ",\n";
            file << "    {\"name\": \"" << JsonEscaped(suite.name) << "\", \"tests\": " << suite.tests.size() << "}";
        }

        file << "\n  ]\n}\n";
    }

    return true;
}

void UCTestDebugger::SetTestBreakpoint(const std::string& testName) {
    testBreakpoints_.insert(testName);

    // If debugging, set actual breakpoint
    if (debugManager_ && debugManager_->IsDebugging()) {
        const TestCase* test = FindTest(testName);
        if (test && !test->sourceFile.empty() && test->sourceLine > 0) {
            const int id = debugManager_->AddBreakpoint(test->sourceFile, test->sourceLine);
            if (id >= 0) runBreakpointIds_.push_back(id);
        }
    }
}

void UCTestDebugger::RemoveTestBreakpoint(const std::string& testName) {
    testBreakpoints_.erase(testName);
}

void UCTestDebugger::SetFailureBreakpoint(bool enable) {
    breakOnFailure_ = enable;

    if (debugManager_ && enable) {
        // Where Google Test reports a failure; removed before the next
        // debug run sets them again. Not Catch2's handleExpr, which every
        // assertion goes through, passed or not: Catch2 stops by its own -b
        for (const char* function : {"testing::internal::AssertHelper::operator=",
                                     "testing::internal::GTestLog"}) {
            const int id = debugManager_->AddFunctionBreakpoint(function);
            if (id >= 0) runBreakpointIds_.push_back(id);
        }
    }
}

// The program's output, line by line: the adapter reads each line (a test
// starting, passing, failing), and each test that starts or ends is told
void UCTestDebugger::ProcessTestOutput(const std::string& output) {
    if (!isRunning_) return;

    std::vector<std::pair<TestCase, bool>> changes;   // a test, and whether it started (or ended)
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        lastResult_.outputLog += output;
        partialLine_ += output;
        const size_t end = partialLine_.rfind('\n');
        if (end == std::string::npos || !runAdapter_) return;
        std::string lines = partialLine_.substr(0, end + 1);
        partialLine_.erase(0, end + 1);
        lines.erase(std::remove(lines.begin(), lines.end(), '\r'), lines.end());

        // A line at a time: a test that starts and ends in the same output
        // is still seen starting
        std::istringstream stream(lines);
        std::string line;
        while (std::getline(stream, line)) {
            std::map<std::string, TestState> before;
            for (const auto& suite : lastResult_.suites) {
                for (const auto& test : suite.tests) before[test.fullName] = test.state;
            }
            runAdapter_->ParseOutput(line + "\n", lastResult_);
            for (const auto& suite : lastResult_.suites) {
                for (const auto& test : suite.tests) {
                    auto was = before.find(test.fullName);
                    const TestState old = was == before.end() ? TestState::NotRun : was->second;
                    if (test.state == old) continue;
                    if (test.state == TestState::Running) {
                        changes.push_back({test, true});
                    } else if (Finished(test.state)) {
                        if (old != TestState::Running) {   // its start not printed
                            TestCase start = test;
                            start.state = TestState::Running;
                            changes.push_back({start, true});
                        }
                        changes.push_back({test, false});
                    }
                }
            }
        }
    }
    // Told outside the lock: a callback may ask for the result
    for (const auto& [test, isStart] : changes) {
        UpdateTestState(test.fullName, test.state, test.errorMessage);
        const auto& callback = isStart ? onTestStarted : onTestFinished;
        if (callback) callback(test);
    }
    if (onOutput) onOutput(output);
}

// The discovered test's state (FindTest, the test list) as the run found it
void UCTestDebugger::UpdateTestState(const std::string& testName, TestState state,
                                      const std::string& message) {
    auto it = testMap_.find(testName);
    if (it != testMap_.end()) {
        it->second->state = state;
        if (!message.empty()) {
            it->second->errorMessage = message;
        }
    }
}

std::string UCTestDebugger::GenerateRunId() {
    auto now = std::chrono::system_clock::now();
    auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();

    std::ostringstream ss;
    ss << "run_" << timestamp;
    return ss.str();
}

} // namespace CoderBox
} // namespace UltraCanvas
