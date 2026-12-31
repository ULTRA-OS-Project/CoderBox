// Apps/IDE/Debug/GDB/UCGDBProcess.cpp
// GDB Process Management Implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-28
// Author: UltraCanvas Framework / ULTRA IDE

#include "UCGDBProcess.h"
#include "../../Build/UCProcess.h"
#include "../../Build/UCPathUtf8.h"
#include <filesystem>
#include <iostream>
#include <sstream>
#include <cstring>
#include <array>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace UltraCanvas {
namespace CoderBox {

UCGDBProcess::UCGDBProcess() = default;

UCGDBProcess::~UCGDBProcess() {
    Stop();
}

bool UCGDBProcess::Start(const std::string& gdbPath, const std::vector<std::string>& args) {
    if (running_) {
        return false;
    }
    process_.ClosePipes();   // a session before this one's
    
    // Started as every program CoderBox talks to (PipedProcess): the command
    // line as UTF-8 - CreateProcessW on Windows, so a gdb under
    // "C:\Users\José" starts - and on Windows with no console window, which
    // gdb opened for as long as it ran
    std::vector<std::string> commandLine = {gdbPath, "--interpreter=mi"};
    commandLine.insert(commandLine.end(), args.begin(), args.end());
    RunOptions options;
#ifndef _WIN32
    // The shell gdb starts a program through (startup-with-shell) is $SHELL,
    // and gdb counts on it to start the program itself: with SHELL a script
    // that starts another shell, gdb took that shell for the program and no
    // breakpoint could be inserted (gdb 15); with no such shell, the run
    // ended with 127. The program gets its own SHELL back (UCGDBPlugin::Launch).
    options.environment = {{"SHELL", "/bin/sh"}};
#endif
    if (!process_.Start(commandLine, options)) {
        return false;
    }
    pid_ = process_.ProcessId();
    exitCode_ = -1;
    
    running_ = true;
    stopThreads_ = false;
    
    // Start output reading threads
    readThread_ = std::thread(&UCGDBProcess::ReadThreadFunc, this);
    errorThread_ = std::thread(&UCGDBProcess::ErrorThreadFunc, this);
    
    return true;
}

void UCGDBProcess::Stop() {
    if (!running_) {
        return;
    }
    
    stopThreads_ = true;
    
    // SIGTERM, then SIGKILL; TerminateProcess on Windows. The reading threads
    // see stopThreads_ within 100 ms; the pipes close after they have gone.
    exitCode_ = process_.Stop(100);
    pid_ = -1;
    
    // Wait for threads
    if (readThread_.joinable()) {
        outputCv_.notify_all();
        readThread_.join();
    }
    if (errorThread_.joinable()) {
        errorThread_.join();
    }
    process_.ClosePipes();
    
    running_ = false;
    
    if (onExit) {
        onExit(exitCode_);
    }
}

bool UCGDBProcess::IsRunning() const {
    return running_ && process_.IsRunning();
}

int UCGDBProcess::GetExitCode() const {
    return exitCode_;
}

bool UCGDBProcess::SendCommand(const std::string& command) {
    return SendLine(command);
}

bool UCGDBProcess::SendLine(const std::string& line) {
    if (!running_) return false;
    return process_.Write(line + "\n");   // false once gdb has gone (no SIGPIPE)
}

std::string UCGDBProcess::ReadLine(int timeoutMs) {
    std::unique_lock<std::mutex> lock(outputMutex_);
    
    if (outputQueue_.empty()) {
        if (timeoutMs < 0) {
            outputCv_.wait(lock, [this] { 
                return !outputQueue_.empty() || stopThreads_; 
            });
        } else if (timeoutMs > 0) {
            outputCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] {
                return !outputQueue_.empty() || stopThreads_;
            });
        }
    }
    
    if (outputQueue_.empty()) {
        return "";
    }
    
    std::string line = outputQueue_.front();
    outputQueue_.pop();
    return line;
}

std::string UCGDBProcess::ReadAll() {
    std::lock_guard<std::mutex> lock(outputMutex_);
    
    std::string result;
    while (!outputQueue_.empty()) {
        result += outputQueue_.front() + "\n";
        outputQueue_.pop();
    }
    return result;
}

bool UCGDBProcess::HasOutput() const {
    std::lock_guard<std::mutex> lock(outputMutex_);
    return !outputQueue_.empty();
}

void UCGDBProcess::ReadThreadFunc() {
    std::string lineBuffer;
    std::array<char, 4096> buffer;
    
    while (!stopThreads_) {
        // A tenth of a second at most, so a Stop is seen
        const int bytesRead = process_.ReadOutput(buffer.data(), static_cast<int>(buffer.size()), 100);
        if (bytesRead == 0) continue;
        if (bytesRead < 0) break;   // closed: gdb has gone
        
        lineBuffer.append(buffer.data(), static_cast<size_t>(bytesRead));
        
        // Split into lines
        size_t pos;
        while ((pos = lineBuffer.find('\n')) != std::string::npos) {
            std::string line = lineBuffer.substr(0, pos);
            lineBuffer.erase(0, pos + 1);
            
            // Remove trailing CR
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            
            {
                std::lock_guard<std::mutex> lock(outputMutex_);
                outputQueue_.push(line);
            }
            outputCv_.notify_one();
            
            if (onStdout) {
                onStdout(line);
            }
        }
    }
}

void UCGDBProcess::ErrorThreadFunc() {
    std::array<char, 1024> buffer;
    
    while (!stopThreads_) {
        const int bytesRead = process_.ReadError(buffer.data(), static_cast<int>(buffer.size()), 100);
        if (bytesRead == 0) continue;
        if (bytesRead < 0) break;
        
        if (onStderr) {
            onStderr(std::string(buffer.data(), static_cast<size_t>(bytesRead)));
        }
    }
}

// ============================================================================
// HELPER FUNCTIONS
// ============================================================================

std::string FindGDBExecutable() {
    std::vector<std::string> searchPaths;
    
#ifdef _WIN32
    searchPaths = {
        "gdb.exe",
        "C:\\MinGW\\bin\\gdb.exe",
        "C:\\msys64\\mingw64\\bin\\gdb.exe",
        "C:\\Program Files\\GDB\\bin\\gdb.exe",
        "C:\\msys64\\usr\\bin\\gdb.exe",
        "/usr/bin/gdb"
    };
#else
    searchPaths = {
        "/usr/bin/gdb",
        "/usr/local/bin/gdb",
        "/opt/local/bin/gdb",
        "gdb"
    };
#endif
    
    for (const auto& path : searchPaths) {
#ifdef _WIN32
        std::error_code ec;
        if (std::filesystem::is_regular_file(PathFromUtf8(path), ec)) {   // UTF-8, as every path
            return path;
        }
#else
        if (access(path.c_str(), X_OK) == 0) {
            return path;
        }
#endif
    }
    
    // On the PATH (Windows did not look there: only the current folder)
    return FindCommand("gdb");
}

std::string GetGDBVersion(const std::string& gdbPath) {
    if (gdbPath.empty()) return "";
    
    // Started as the build tools are (RunProgram): not through the shell,
    // whose _popen read the path in the ANSI code page
    RunOptions options;
    options.timeLimit = std::chrono::seconds(10);
    const ProgramRun run = RunProgram({gdbPath, "--version"}, options);
    return run.output.substr(0, run.output.find('\n'));   // "GNU gdb (GDB) 14.2"
}

bool CheckGDBMISupport(const std::string& gdbPath) {
    std::string version = GetGDBVersion(gdbPath);
    // GDB has supported MI since version 5.0 (released 2000)
    // If we can get a version string, assume MI is supported
    return !version.empty();
}

} // namespace CoderBox
} // namespace UltraCanvas
