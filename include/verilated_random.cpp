// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
//
// Code available from: https://verilator.org
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2001-2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//=========================================================================
///
/// \file
/// \brief Verilated randomization implementation code
///
/// This file must be compiled and linked against all Verilated objects
/// that use randomization features.
///
/// See the internals documentation docs/internals.rst for details.
///
//=========================================================================

#include "verilated_random.h"

#include <cassert>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <streambuf>
#include <tuple>

// Diversity (scalar rand vars): tie each free bit to a random target via a
//   boolean assumption literal, then force the bits with (check-sat-assuming).
//   If UNSAT, (get-unsat-assumptions) names the literals clashing with the
//   feasible hard+soft base; drop one per round and recheck until SAT, which
//   keeps the maximal set of bits compatible with the constraints. Only these
//   private literals are assumed (never user constraints), and assumptions are
//   ephemeral, so hard/soft/randc semantics are untouched and rounds need no
//   push/pop or re-asserting. The surviving assumptions steer each free bit
//   from the random target, spreading a wide range uniformly (fixing the
//   boundary bias under `value < (1<<N)`, issue #7563) while keeping run-to-run
//   diversity on tightly coupled bits. Array/queue rand vars skip pinning
//   (per-element ranges aren't power-of-2 boundaries) and use the XOR rounds.
#define _VL_SOLVER_HASH_LEN 1
#define _VL_SOLVER_HASH_LEN_TOTAL 4

// clang-format off
#if defined(__unix__) || defined(__unix) || (defined(__APPLE__) && defined(__MACH__))
# define _VL_SOLVER_PIPE_UNIX  // Allow pipe SMT solving.  Needs fork()
#elif defined(_WIN32) || defined(__MINGW32__)
# define _VL_SOLVER_PIPE_WIN  // Allow pipe SMT solving.  Uses CreateProcess
#endif

#ifdef _VL_SOLVER_PIPE_UNIX
# include <sys/wait.h>
# include <csignal>
# include <fcntl.h>
#endif

#ifdef _VL_SOLVER_PIPE_WIN
// <windows.h> comes from verilatedos.h, with WIN32_LEAN_AND_MEAN and NOMINMAX
# include <fcntl.h>  // _O_BINARY, _O_WRONLY, _O_RDONLY
# include <io.h>  // _open_osfhandle, read, write, close
# include <cstdlib>
# include <cstring>
#endif
// clang-format on

#ifdef _VL_SOLVER_PIPE_WIN
// Quote one argument of a command line, following the MSVCRT parsing rules:
// a backslash is special only before a quote, so double every run of
// backslashes preceding a quote; quote the whole argument if it is empty or
// contains whitespace
static std::string winQuoteArg(const char* const arg) {
    if (VL_UNLIKELY(!*arg)) return "\"\""s;
    if (!strpbrk(arg, " \t\"")) return std::string{arg};
    std::string quoted = "\"";
    unsigned backslashes = 0;
    for (const char* p = arg; *p; ++p) {
        if (*p == '\\') {
            ++backslashes;
        } else if (*p == '"') {
            quoted.append(2 * backslashes + 1, '\\');
            quoted += '"';
            backslashes = 0;
        } else {
            quoted.append(backslashes, '\\');
            quoted += *p;
            backslashes = 0;
        }
    }
    quoted.append(2 * backslashes, '\\');  // Before our closing quote
    quoted += '"';
    return quoted;
}
#endif

class VlRProcess final : private std::streambuf, public std::iostream {
    static constexpr int BUFFER_SIZE = 4096;
    const char* const* m_cmd = nullptr;  // fork() process argv
#ifdef _VL_SOLVER_PIPE_UNIX
    pid_t m_pid = 0;  // fork() process id
#elif defined(_VL_SOLVER_PIPE_WIN)
    HANDLE m_pid = nullptr;  // Child process handle
#else
    int m_pid = 0;  // fork() process id - always zero as disabled
#endif
    bool m_pidExited = true;  // If subprocess has exited and can be opened
    int m_pidStatus = 0;  // fork() process exit status, valid if m_pidExited
    int m_writeFd = -1;  // File descriptor TO subprocess
    int m_readFd = -1;  // File descriptor FROM subprocess
    char m_readBuf[BUFFER_SIZE];
    char m_writeBuf[BUFFER_SIZE];

    bool m_logTried = false;  // Log file name looked up, at the first start
    std::unique_ptr<std::ofstream> m_logfp;  // Log file stream
    uint64_t m_logLastTime = ~0ULL;  // Last timestamp for logfile

public:
    typedef std::streambuf::traits_type traits_type;

protected:
    int overflow(int c = traits_type::eof()) override {
        const char c2 = static_cast<char>(c);
        if (pbase() == pptr()) return 0;
        const size_t size = pptr() - pbase();
        log("  ", std::string(pbase(), size));
        const ssize_t n = ::write(m_writeFd, pbase(), size);
        if (VL_UNLIKELY(n == -1)) perror("write");
        if (n <= 0) {
            wait_report();
            return traits_type::eof();
        }
        if (n == size)
            setp(m_writeBuf, m_writeBuf + sizeof(m_writeBuf));
        else
            setp(m_writeBuf + n, m_writeBuf + sizeof(m_writeBuf));
        if (c != traits_type::eof()) sputc(c2);
        return 0;
    }
    int underflow() override {
        sync();
        const ssize_t n = ::read(m_readFd, m_readBuf, sizeof(m_readBuf));
        if (VL_UNLIKELY(n == -1)) perror("read");
        if (n <= 0) {
            wait_report();
            return traits_type::eof();
        }
        log("< ", std::string(m_readBuf, n));
        setg(m_readBuf, m_readBuf, m_readBuf + n);
        return traits_type::to_int_type(m_readBuf[0]);
    }
    int sync() override {
        overflow();
        return 0;
    }

public:
    explicit VlRProcess(const char* const* const cmd = nullptr)
        : std::streambuf{}
        , std::iostream{this}
        , m_cmd{cmd} {
        open(cmd);
    }

    // Kill and reap a solver that is still running, so no child is left behind
    void terminate() {
        if (!m_pidExited && m_pid) {
#ifdef _VL_SOLVER_PIPE_UNIX
            ::kill(m_pid, SIGKILL);
            waitpid(m_pid, &m_pidStatus, 0);
#elif defined(_VL_SOLVER_PIPE_WIN)
            TerminateProcess(m_pid, EXIT_FAILURE);
            WaitForSingleObject(m_pid, INFINITE);
            CloseHandle(m_pid);
#endif
        }
        m_pidExited = true;
        m_pid = 0;  // Reaped pid, or null HANDLE
        closeFds();
    }

    // Report the subprocess' nonzero exit status or signal, if any
    void reportFailure(const std::string& reason) const {
        std::stringstream msg;
        msg << "Subprocess command `" << m_cmd[0];
        for (const char* const* arg = m_cmd + 1; *arg; ++arg) msg << ' ' << *arg;
        msg << "' failed: " << reason;
        const std::string str = msg.str();
        VL_WARN_MT("", 0, "VlRProcess", str.c_str());
    }

    void wait_report() {
        if (m_pidExited) return;
        bool reaped = true;
#ifdef _VL_SOLVER_PIPE_UNIX
        const pid_t rc = waitpid(m_pid, &m_pidStatus, WNOHANG);
        if (rc != m_pid) m_pidStatus = 0;
        reaped = rc != 0;  // Zero means still running, so terminate() reaps it
        if (m_pidStatus) {
            std::string reason;
            if (WIFSIGNALED(m_pidStatus)) {
                reason = strsignal(WTERMSIG(m_pidStatus));
                if (WCOREDUMP(m_pidStatus)) reason += " (core dumped)";
            } else if (WIFEXITED(m_pidStatus)) {
                reason = "exit status "s + std::to_string(WEXITSTATUS(m_pidStatus));
            }
            reportFailure(reason);
        }
#elif defined(_VL_SOLVER_PIPE_WIN)
        if (m_pid) {
            if (WaitForSingleObject(m_pid, 0) == WAIT_OBJECT_0) {
                DWORD exitCode = 0;
                GetExitCodeProcess(m_pid, &exitCode);
                m_pidStatus = static_cast<int>(exitCode);
                if (m_pidStatus) reportFailure("exit status "s + std::to_string(m_pidStatus));
                CloseHandle(m_pid);
                m_pid = 0;
            } else {
                reaped = false;  // Still running, so terminate() reaps it
            }
        }
#endif
        if (reaped) {
            m_pidExited = true;
            m_pid = 0;
        }
        closeFds();
    }

    void closeFds() {
        if (m_writeFd != -1) {
            close(m_writeFd);
            m_writeFd = -1;
        }
        if (m_readFd != -1) {
            close(m_readFd);
            m_readFd = -1;
        }
    }

    bool open(const char* const* const cmd) {
        clear();
        setp(std::begin(m_writeBuf), std::end(m_writeBuf));
        setg(m_readBuf, m_readBuf, m_readBuf);
        if (VL_UNLIKELY(!cmd || !cmd[0])) return false;
        m_cmd = cmd;
        if (!m_logTried) {
            m_logTried = true;
            logOpen();
        }
#ifdef _VL_SOLVER_PIPE_UNIX
        int fd_stdin[2];  // Can't use std::array
        int fd_stdout[2];  // Can't use std::array
        constexpr int P_RD = 0;
        constexpr int P_WR = 1;

        if (VL_UNLIKELY(pipe(fd_stdin) != 0)) {
            perror("VlRProcess::open: pipe");
            return false;
        }
        if (VL_UNLIKELY(pipe(fd_stdout) != 0)) {
            perror("VlRProcess::open: pipe");
            close(fd_stdin[P_RD]);
            close(fd_stdin[P_WR]);
            return false;
        }

        if (fd_stdin[P_RD] <= 2 || fd_stdin[P_WR] <= 2 || fd_stdout[P_RD] <= 2
            || fd_stdout[P_WR] <= 2) {
            // We'd have to rearrange all of the FD usages in this case.
            // Too unlikely; verilator isn't a daemon.
            fprintf(stderr, "stdin/stdout closed before pipe opened\n");
            close(fd_stdin[P_RD]);
            close(fd_stdin[P_WR]);
            close(fd_stdout[P_RD]);
            close(fd_stdout[P_WR]);
            return false;
        }

        log("", "# Open: "s + cmd[0]);
        const pid_t pid = fork();
        if (VL_UNLIKELY(pid < 0)) {
            perror("VlRProcess::open: fork");
            close(fd_stdin[P_RD]);
            close(fd_stdin[P_WR]);
            close(fd_stdout[P_RD]);
            close(fd_stdout[P_WR]);
            return false;
        }
        if (pid == 0) {
            // Child
            close(fd_stdin[P_WR]);
            dup2(fd_stdin[P_RD], STDIN_FILENO);
            close(fd_stdin[P_RD]);
            close(fd_stdout[P_RD]);
            dup2(fd_stdout[P_WR], STDOUT_FILENO);
            close(fd_stdout[P_WR]);
            execvp(cmd[0], const_cast<char* const*>(cmd));
            std::stringstream msg;
            msg << "VlRProcess::open: execvp(" << cmd[0] << ")";
            const std::string str = msg.str();
            perror(str.c_str());
            _exit(127);
        }
        // Parent
        m_pid = pid;
        m_pidExited = false;
        m_pidStatus = 0;
        m_readFd = fd_stdout[P_RD];
        m_writeFd = fd_stdin[P_WR];

        close(fd_stdin[P_RD]);
        close(fd_stdout[P_WR]);

        return true;
#elif defined(_VL_SOLVER_PIPE_WIN)
        SECURITY_ATTRIBUTES sa;
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.lpSecurityDescriptor = nullptr;
        sa.bInheritHandle = TRUE;  // The child must inherit the pipe ends
        HANDLE fd_stdin_rd = nullptr;  // Pipe end the child reads (we write)
        HANDLE fd_stdin_wr = nullptr;
        HANDLE fd_stdout_rd = nullptr;  // Pipe end the child writes (we read)
        HANDLE fd_stdout_wr = nullptr;
        if (VL_UNLIKELY(!CreatePipe(&fd_stdin_rd, &fd_stdin_wr, &sa, 0))) {
            fprintf(stderr, "VlRProcess::open: CreatePipe failed\n");
            return false;
        }
        if (VL_UNLIKELY(!CreatePipe(&fd_stdout_rd, &fd_stdout_wr, &sa, 0))) {
            fprintf(stderr, "VlRProcess::open: CreatePipe failed\n");
            CloseHandle(fd_stdin_rd);
            CloseHandle(fd_stdin_wr);
            return false;
        }
        // The parent's pipe ends must not be inherited, else the child holds
        // copies of them and the pipes never reach EOF after we close our side
        SetHandleInformation(fd_stdin_wr, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(fd_stdout_rd, HANDLE_FLAG_INHERIT, 0);

        // Pass the parent's stderr through to the child, like the Unix version
        HANDLE stderrOrig = GetStdHandle(STD_ERROR_HANDLE);
        HANDLE stderrInheritable = nullptr;
        if (stderrOrig && (stderrOrig != INVALID_HANDLE_VALUE)) {
            DuplicateHandle(GetCurrentProcess(), stderrOrig, GetCurrentProcess(),
                            &stderrInheritable, 0, TRUE /* inheritable */, DUPLICATE_SAME_ACCESS);
        }

        // Build the command line string, quoting each argument
        std::string cmdline;
        for (const char* const* arg = cmd; *arg; ++arg) {
            if (arg != cmd) cmdline += ' ';
            cmdline += winQuoteArg(*arg);
        }

        STARTUPINFOA si;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = fd_stdin_rd;
        si.hStdOutput = fd_stdout_wr;
        si.hStdError = stderrInheritable ? stderrInheritable : fd_stdout_wr;
        PROCESS_INFORMATION pi;
        ZeroMemory(&pi, sizeof(pi));
        log("", "# Open: "s + cmd[0]);
        const BOOL procOk
            = CreateProcessA(nullptr, &cmdline[0], nullptr, nullptr, TRUE /* inherit */,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        // The child's ends are consumed by the child; close our references
        CloseHandle(fd_stdin_rd);
        CloseHandle(fd_stdout_wr);
        if (stderrInheritable) CloseHandle(stderrInheritable);
        if (VL_UNLIKELY(!procOk)) {
            std::stringstream msg;
            msg << "VlRProcess::open: CreateProcess(" << cmd[0] << ") error " << GetLastError();
            const std::string str = msg.str();
            fprintf(stderr, "%s\n", str.c_str());
            CloseHandle(fd_stdin_wr);
            CloseHandle(fd_stdout_rd);
            return false;
        }
        CloseHandle(pi.hThread);  // Only the process handle is of interest
        m_pid = pi.hProcess;
        m_pidExited = false;
        m_pidStatus = 0;
        // Hand the pipe ends to the C runtime as file descriptors, so the
        // streambuf overflow/underflow read/write code is platform independent
        m_writeFd
            = _open_osfhandle(reinterpret_cast<intptr_t>(fd_stdin_wr), _O_WRONLY | _O_BINARY);
        m_readFd
            = _open_osfhandle(reinterpret_cast<intptr_t>(fd_stdout_rd), _O_RDONLY | _O_BINARY);
        if (VL_UNLIKELY(m_writeFd == -1 || m_readFd == -1)) {
            // A handle taken by _open_osfhandle is owned by its descriptor and
            // closed by closeFds; close only the one the CRT did not take
            if (m_writeFd == -1) CloseHandle(fd_stdin_wr);
            if (m_readFd == -1) CloseHandle(fd_stdout_rd);
            terminate();
            return false;
        }
        return true;
#else
        return false;
#endif
    }

private:
    void logOpen() {
        const std::string filename = Verilated::threadContextp()->solverLogFilename();
        if (filename.empty()) return;
        m_logfp = std::make_unique<std::ofstream>(filename);
        if (m_logfp.get() && m_logfp.get()->fail()) m_logfp = nullptr;
        if (!m_logfp) {
            const std::string msg = "%Error: Can't write '"s + filename + "'";
            VL_FATAL_MT("", 0, "", msg.c_str());
            return;
        }
        *m_logfp << "# Verilator solver log\n";
    }
    void log(const std::string& prefix, const std::string& text) {
        if (VL_LIKELY(!m_logfp.get()) || text.empty()) return;
        if (m_logLastTime != Verilated::threadContextp()->time()) {
            m_logLastTime = Verilated::threadContextp()->time();
            *m_logfp << "# [" << Verilated::threadContextp()->timeWithUnitString() << "]\n";
        }
        std::size_t startPos = 0;
        while (1) {
            const std::size_t endPos = text.find('\n', startPos);
            if (endPos == std::string::npos) break;
            *m_logfp << prefix << text.substr(startPos, endPos - startPos) << '\n';
            startPos = endPos + 1;
        }
        if (startPos < text.length()) *m_logfp << prefix << text.substr(startPos) << '\n';
    }
};

//======================================================================
// Solver reply protocol

enum class VlSolverStatus : uint8_t { SAT, UNSAT, UNKNOWN, FAIL };

static bool isSolverError(const std::string& reply) { return reply.compare(0, 6, "(error") == 0; }

// One non-blank reply line, trimmed; false once the solver stops answering
static bool readLine(std::istream& is, std::string& liner) {
    while (std::getline(is, liner)) {
        const size_t first = liner.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        const size_t last = liner.find_last_not_of(" \t\r");
        liner = liner.substr(first, last - first + 1);
        return true;
    }
    return false;
}

static bool scanParenDepth(const std::string& str, int& depthr, bool& inStringr) {
    for (const char c : str) {
        if (inStringr) {
            if (c == '"') inStringr = false;
        } else if (c == '"') {
            inStringr = true;
        } else if (c == '(') {
            ++depthr;
        } else if (c == ')') {
            if (depthr == 0) return false;
            --depthr;
        }
    }
    return true;
}

// Append lines until the error s-expression started in liner is paren-balanced
static void finishErrorReply(std::istream& is, std::string& liner) {
    int depth = 0;
    bool inString = false;
    if (!scanParenDepth(liner, depth, inString)) return;
    while (depth > 0) {
        std::string chunk;
        if (!readLine(is, chunk)) return;
        liner += ' ';
        liner += chunk;
        if (!scanParenDepth(chunk, depth, inString)) return;
    }
}

static void warnSolverReply(const std::string& reply) {
    static bool s_warned = false;
    if (s_warned) return;
    s_warned = true;
    const std::string msg
        = "Solver did not answer with a status, so randomize() returns 0; warned once: " + reply;
    VL_WARN_MT(__FILE__, __LINE__, "randomize", msg.c_str());
}

// Read one solver status; only a print-success echo may precede it
static VlSolverStatus readStatus(std::istream& is) {
    std::string line;
    while (readLine(is, line)) {
        if (line == "success") continue;
        if (line == "sat") return VlSolverStatus::SAT;
        if (line == "unsat") return VlSolverStatus::UNSAT;
        if (line == "unknown") {
            static bool s_warnedUnknown = false;
            if (!s_warnedUnknown) {
                s_warnedUnknown = true;
                VL_WARN_MT(__FILE__, __LINE__, "randomize",
                           "Solver returned unknown (timed out or incomplete), so randomize() "
                           "may return 0; warned once");
            }
            return VlSolverStatus::UNKNOWN;
        }
        // Consume the whole error, so the next read starts on a reply boundary
        if (isSolverError(line)) finishErrorReply(is, line);
        warnSolverReply(line);
        return VlSolverStatus::FAIL;
    }
    return VlSolverStatus::FAIL;
}

// Read one complete paren-balanced s-expression, which may span lines
static bool readSExpr(std::istream& is, std::string& outr) {
    outr.clear();
    std::string pre;
    int depth = 0;
    bool inString = false;
    char c = 0;
    while (is.get(c)) {
        if (depth == 0) {
            if (c == '(') {
                if (!pre.empty()) break;
                outr += c;
                depth = 1;
            } else if (c == '\n') {
                if (pre == "success") pre.clear();
                if (!pre.empty()) break;
            } else if (c != ' ' && c != '\t' && c != '\r') {
                pre += c;
            }
            continue;
        }
        outr += c;
        if (inString) {
            if (c == '"') inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            assert(depth > 0);
            if (--depth == 0) return true;
        }
    }
    return false;
}

//======================================================================
// Solver session lifecycle

// With +verilator+rand+sampler+solver the solver's model is the random result, so
// Verilator's own sampling (UniGen2 cells, diversity pins and XOR rounds) is skipped.
static bool solverSamples() {
    return Verilated::threadContextp()->randSampler() == VerilatedRandSampler::SAMPLER_SOLVER;
}

// Owns the solver process; serializes transactions and replaces a solver that
// died or was left out of step with the reply stream
class VlSolverSession final {
    friend class VlRandomizer;
    friend class VlSolverTxn;
    enum class State : uint8_t { UNSTARTED, LIVE, BROKEN, DISABLED };
    static constexpr int MAX_CONSEC_FAILS = 3;

    VerilatedMutex m_mutex;  // Serializes whole solver transactions
    VlRProcess m_proc VL_GUARDED_BY(m_mutex);  // Solver subprocess and its pipes
    State m_state VL_GUARDED_BY(m_mutex) = State::UNSTARTED;
    int m_consecFails VL_GUARDED_BY(m_mutex) = 0;  // Failed transactions in a row
    bool m_dirty VL_GUARDED_BY(m_mutex) = false;  // Transaction left the pipe out of step
    bool m_stale VL_GUARDED_BY(m_mutex) = false;  // Replies of later commands may be queued
    std::string m_program VL_GUARDED_BY(m_mutex);  // Storage backing m_argv
    std::vector<const char*> m_argv VL_GUARDED_BY(m_mutex);  // Solver argv
    bool m_warnedRestart VL_GUARDED_BY(m_mutex) = false;

public:
    std::iostream& os() VL_REQUIRES(m_mutex) { return m_proc; }
    // The pipe may hold bytes of an abandoned reply, so replace the solver
    void abandon() VL_REQUIRES(m_mutex) { m_dirty = true; }

    // Read a check-sat status; once one fails, so does every later read until resync()
    VlSolverStatus readStatus() VL_REQUIRES(m_mutex) {
        // The failed read may have taken an error answering an earlier command of the batch
        // (SMT-LIB 2.6 section 4.1.2), so later replies cannot be matched to their commands
        if (m_stale) return VlSolverStatus::FAIL;
        const VlSolverStatus status = ::readStatus(m_proc);
        m_stale = status == VlSolverStatus::FAIL;
        return status;
    }
    // An unreadable reply means text of it may still be queued, so it is not
    // safe to read anything more from this solver
    bool readSExpr(std::string& outr) VL_REQUIRES(m_mutex) {
        if (::readSExpr(m_proc, outr)) return true;
        abandon();
        return false;
    }

    // Start a transaction, spawning or respawning the solver as needed
    bool begin() VL_REQUIRES(m_mutex) {
        m_dirty = false;
        if (m_state == State::BROKEN) {
            if (m_consecFails >= MAX_CONSEC_FAILS) {
                m_state = State::DISABLED;
                VL_WARN_MT(__FILE__, __LINE__, "randomize",
                           "Solver failed repeatedly, so randomize() returns 0 from now on");
            } else if (!m_warnedRestart) {
                m_warnedRestart = true;
                VL_WARN_MT(__FILE__, __LINE__, "randomize",
                           "Solver died or replied unreadably, so this randomize() returned 0; "
                           "restarting it, warned once");
            }
        }
        if (m_state == State::UNSTARTED || m_state == State::BROKEN) spawn();
        return m_state == State::LIVE;
    }

    // End a transaction; a solver left out of step or dead is replaced next time
    void end() VL_REQUIRES(m_mutex) {
        if (m_stale && !m_dirty) resync();
        bool healthy = !m_dirty && !m_proc.fail();
        if (healthy) {
            m_proc << "(reset)\n";
            m_proc.flush();
            healthy = !m_proc.fail();
        }
        if (healthy) {
            m_consecFails = 0;
        } else {
            m_proc.terminate();
            m_state = State::BROKEN;
            ++m_consecFails;
        }
        m_dirty = false;
        m_stale = false;
    }

private:
    // Skip queued replies up to an echoed marker; a solver that went away stays out of step
    void resync() VL_REQUIRES(m_mutex) {
        m_proc << "(echo \"vl_resync\")\n";
        std::string line;
        // SMT-LIB 2.6 section 4.2.9 echoes the string with its quotes, z3 without them
        while (readLine(m_proc, line) && line != "vl_resync" && line != "\"vl_resync\"") {
            // A queued error is read whole, as its text may hold a line like the marker
            if (isSolverError(line)) finishErrorReply(m_proc, line);
        }
        if (!m_proc.fail()) m_stale = false;
    }

    // A solver that will not start is not started again
    void spawn() VL_REQUIRES(m_mutex) {
        if (m_argv.empty()) {
            m_program = Verilated::threadContextp()->solverProgram();
            m_argv.emplace_back(&m_program[0]);
            for (char* argp = &m_program[0]; *argp; ++argp) {
                if (*argp == ' ') {
                    *argp = '\0';
                    m_argv.emplace_back(argp + 1);
                }
            }
            m_argv.emplace_back(nullptr);
        }
        m_proc.open(m_argv.data());
        // Names the sampler in the +verilator+solver+file log
        m_proc << "; sampler: " << (solverSamples() ? "solver" : "default") << "\n";
        m_proc << "(set-logic QF_ABV)\n";
        m_proc << "(check-sat)\n";
        m_proc << "(reset)\n";
        if (readStatus() == VlSolverStatus::SAT) {
            m_state = State::LIVE;
            m_dirty = false;
            return;
        }
        m_proc.terminate();
        m_state = State::DISABLED;
        std::stringstream msg;
        msg << "Unable to communicate with SAT solver, please check its installation or specify a "
               "different one in VERILATOR_SOLVER environment variable.\n";
        msg << " ... Tried: $";
        for (const char* const* argp = m_argv.data(); *argp; ++argp) msg << ' ' << *argp;
        msg << '\n';
        const std::string str = msg.str();
        VL_WARN_MT("", 0, "randomize", str.c_str());
    }
};

// Constructed before main(), so nothing here may touch the thread context
static VlSolverSession s_solverSession;

// One solver transaction; the caller holds the session mutex
class VlSolverTxn final {
    VlSolverSession& m_sess;
    const bool m_ok;  // Session transaction began successfully

public:
    explicit VlSolverTxn(VlSolverSession& sess) VL_REQUIRES(sess.m_mutex)
        : m_sess{sess}
        , m_ok{sess.begin()} {}
    // Analysis cannot see through the reference member back to the caller's lock
    ~VlSolverTxn() VL_NO_THREAD_SAFETY_ANALYSIS {
        if (m_ok) m_sess.end();
    }
    bool ok() const { return m_ok; }
};

static std::string readUntilBalanced(std::istream& stream) {
    std::string result;
    std::string token;
    int parenCount = 1;
    while (stream >> token) {
        for (const char c : token) {
            if (c == '(') {
                ++parenCount;
            } else if (c == ')') {
                --parenCount;
            }
        }
        result += token + " ";
        if (parenCount == 0) break;
    }
    return result;
}

static std::string parseNestedSelect(const std::string& nested_select_expr,
                                     std::vector<std::string>& indices) {
    std::istringstream nestedStream(nested_select_expr);
    std::string name;
    std::string idx;
    nestedStream >> name;
    if (name == "(select") {
        const std::string further_nested_expr = readUntilBalanced(nestedStream);
        name = parseNestedSelect(further_nested_expr, indices);
    }
    std::getline(nestedStream, idx, ')');
    indices.push_back(idx);
    return name;
}

//======================================================================
// VlRandomizer:: Methods

void VlRandomVar::emitGetValue(std::ostream& s) const { s << ' ' << m_name; }
void VlRandomVar::emitExtract(std::ostream& s, int i) const {
    s << " ((_ extract " << i << ' ' << i << ") " << m_name << ')';
}
void VlRandomVar::emitType(std::ostream& s) const { s << "(_ BitVec " << width() << ')'; }
// A scalar var IS its only element, so "element j" is just the whole var.
void VlRandomVar::emitElement(std::ostream& s, int /*j*/) const { s << ' ' << m_name; }
// Serialize the current runtime value as an SMT-LIB binary literal. Used by
// randomize(null) to pin a var via `(assert (= var #b...))`. Binary (#b)
// rather than hex (#x) sidesteps SMT-LIB's hex-width-multiple-of-4 rule.
void VlRandomVar::emitConcreteValue(std::ostream& s, int index) const {
    emitBits(s, width(), datap(index));
}
void VlRandomVar::emitBits(std::ostream& s, int w, const void* dp) {
    s << "#b";
    for (int i = w - 1; i >= 0; --i) {
        int bit = 0;
        if (w <= VL_BYTESIZE) {
            bit = (*static_cast<const CData*>(dp) >> i) & 1;
        } else if (w <= VL_SHORTSIZE) {
            bit = (*static_cast<const SData*>(dp) >> i) & 1;
        } else if (w <= VL_IDATASIZE) {
            bit = (*static_cast<const IData*>(dp) >> i) & 1;
        } else if (w <= VL_QUADSIZE) {
            bit = (*static_cast<const QData*>(dp) >> i) & 1;
        } else {
            const WDataInP wp = WDataInP::external(static_cast<const EData*>(dp));
            bit = (wp[VL_BITWORD_E(i)] >> VL_BITBIT_E(i)) & 1;
        }
        s << (bit ? '1' : '0');
    }
}
int VlRandomVar::totalWidth() const { return m_width; }
// True if val is "#b/#o/#x/#h" followed by digits legal for that base
static bool validSMTNum(const std::string& val) {
    size_t i = val.find('#');
    if (i == std::string::npos || ++i >= val.size()) return false;
    int base;
    switch (val[i++]) {
    case 'b': base = 2; break;
    case 'o': base = 8; break;
    case 'h':  // FALLTHRU
    case 'x': base = 16; break;
    default: return false;
    }
    const size_t end = val.find_last_not_of(" \t\r");
    if (end < i) return false;
    for (; i <= end; ++i) {
        const char c = val[i];
        int digit;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            return false;
        }
        if (digit >= base) return false;
    }
    return true;
}

// val must have passed validSMTNum
static void parseSMTNum(int obits, WDataOutP owp, const std::string& val) {
    size_t i = val.find('#') + 1;
    switch (val[i++]) {
    case 'b': _vl_vsss_based(owp, obits, 1, &val[i], 0, val.size() - i); break;
    case 'o': _vl_vsss_based(owp, obits, 3, &val[i], 0, val.size() - i); break;
    default: _vl_vsss_based(owp, obits, 4, &val[i], 0, val.size() - i); break;
    }
}
void VlRandomVar::set(const std::string& idx, const std::string& val) const {
    VlWide<VL_WQ_WORDS_E> qiwp;
    VL_SET_WQ(qiwp, 0ULL);
    if (!idx.empty()) parseSMTNum(64, qiwp, idx);
    setBits(width(), datap(qiwp[0]), val);
}
void VlRandomVar::setBits(int obits, void* dp, const std::string& val) {
    VlWide<VL_WQ_WORDS_E> qowp;
    VL_SET_WQ(qowp, 0ULL);
    WDataOutP owp = qowp;
    if (obits > VL_QUADSIZE) owp = WDataOutP::external(reinterpret_cast<EData*>(dp));
    parseSMTNum(obits, owp, val);

    if (obits <= VL_BYTESIZE) {
        CData* const p = static_cast<CData*>(dp);
        *p = VL_CLEAN_II(obits, obits, owp[0]);
    } else if (obits <= VL_SHORTSIZE) {
        SData* const p = static_cast<SData*>(dp);
        *p = VL_CLEAN_II(obits, obits, owp[0]);
    } else if (obits <= VL_IDATASIZE) {
        IData* const p = static_cast<IData*>(dp);
        *p = VL_CLEAN_II(obits, obits, owp[0]);
    } else if (obits <= VL_QUADSIZE) {
        QData* const p = static_cast<QData*>(dp);
        *p = VL_CLEAN_QQ(obits, obits, VL_SET_QW(owp));
    } else {
        _vl_clean_inplace_w(obits, owp);
    }
}

void VlRandomizer::randomConstraint(std::ostream& os, VlRNG& rngr, int bits,
                                    const std::vector<std::string>* layerVarsp) {
    // layerVarsp scopes sampling to the current phase's own layer, so a
    // phased solve's diversity constraint can't be built entirely out of a
    // later phase's (still-unsolved) variable instead of this one's.
    std::vector<const VlRandomVar*>& vars = m_randomConstraintVars;
    vars.clear();
    int varBits = 0;
    if (layerVarsp) {
        for (const auto& name : *layerVarsp) {
            const auto it = m_vars.find(name);
            // buildSolveLayers() only ever adds a name after confirming
            // it's already in m_vars.
            assert(it != m_vars.end());
            vars.push_back(it->second.get());
            varBits += it->second->totalWidth();
        }
    } else {
        for (const auto& var : m_vars) {
            vars.push_back(var.second.get());
            varBits += var.second->totalWidth();
        }
    }

    if (varBits == 0) {
        // Nothing to sample (e.g. a still-unsized queue/dynamic array, in a
        // layer or the whole class) -- tautology instead of the degenerate
        // empty-operand expression the loop below would otherwise build.
        os << "(= #b1 #b1)";
        return;
    }
    const IData hash = VL_RANDOM_RNG_I(rngr) & ((1 << bits) - 1);
    os << "(= #b";
    for (int i = bits - 1; i >= 0; i--) os << (VL_BITISSET_I(hash, i) ? '1' : '0');
    if (bits > 1) os << " (concat";
    for (int i = 0; i < bits; ++i) {
        IData varBitsLeft = varBits;
        IData varBitsWant = (varBits + 1) / 2;
        if (varBits > 2) os << " (bvxor";
        for (const auto& varp : vars) {  // LCOV_EXCL_BR_LINE - reservoir-sampling below
                                         // always forces its last pick before exhausting vars
            for (int j = 0; j < varp->totalWidth(); j++, varBitsLeft--) {
                const bool doEmit = (VL_RANDOM_RNG_I(rngr) % varBitsLeft) < varBitsWant;
                if (doEmit) {
                    varp->emitExtract(os, j);
                    if (--varBitsWant == 0) break;
                }
            }
            if (varBitsWant == 0) break;
        }
        if (varBits > 2) os << ')';
    }
    if (bits > 1) os << ')';
    os << ')';
}

size_t VlRandomizer::hashConstraints(const std::vector<std::string>& extras) const {
    size_t h = 0;
    for (const auto* terms : {&m_functionDefs, &m_constraints, &extras}) {
        for (const auto& c : *terms) {
            h ^= std::hash<std::string>{}(c) + 0x9e3779b9 + (h << 6) + (h >> 2);
        }
    }
    for (const auto& var : m_vars) {
        h ^= std::hash<std::string>{}(var.first) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(var.second->width()) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(var.second->dimension()) + 0x9e3779b9 + (h << 6) + (h >> 2);
    }
    // Keys are one per array element, so a resized queue gets a different hash.
    for (const auto& elem : m_arr_vars) {
        h ^= std::hash<std::string>{}(elem.first) + 0x9e3779b9 + (h << 6) + (h >> 2);
    }
    return h;
}

bool VlRandomizer::hasRandcHistory() const {
    if (!m_randcUsedValues.empty()) return true;
    for (const auto& member : m_randcMembers) {
        if (member.second && !member.second->empty()) return true;
    }
    return false;
}

bool VlRandomizer::emitRandcExclusions(VlSolverSession& sess,
                                       std::set<std::string>* restartp) const
    VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    for (const auto& member : m_randcMembers) {
        const std::string& name = member.first;
        const auto varIt = m_vars.find(name);
        if (varIt == m_vars.end() || isFrozenVar(name, *varIt->second)) continue;
        const std::set<std::string>* usedp = member.second;
        if (!usedp) {
            const auto usedIt = m_randcUsedValues.find(name);
            if (usedIt == m_randcUsedValues.end()) continue;
            usedp = &usedIt->second;
        }
        if (usedp->empty()) continue;
        // On retry, keep each cycle that is still feasible together with earlier ones.
        // A two-value cycle can restart while a four-value cycle continues.
        if (restartp) {
            if (restartp->count(name)) continue;
            if (m_randcMembers.size() == 1) {
                restartp->insert(name);
                continue;
            }
            os << "(push 1)\n";
        }
        for (const std::string& val : *usedp) {
            os << "(assert (not (= " << name << ' ' << val << ")))\n";
        }
        if (restartp) {
            os << "(check-sat)\n";
            const VlSolverStatus status = sess.readStatus();
            if (status == VlSolverStatus::UNSAT) {
                os << "(pop 1)\n";
                restartp->insert(name);
            } else if (status != VlSolverStatus::SAT) {
                return false;
            }
        }
    }
    return true;
}

void VlRandomizer::recordRandcValues(const std::set<std::string>* restartp) {
    for (const auto& member : m_randcMembers) {
        const std::string& name = member.first;
        const auto varIt = m_vars.find(name);
        if (varIt == m_vars.end()) continue;
        const VlRandomVar& var = *varIt->second;
        if (isFrozenVar(name, var)) continue;
        auto& used = member.second ? *member.second : m_randcUsedValues[name];
        if (restartp && restartp->count(name)) used.clear();
        std::ostringstream val;
        var.emitConcreteValue(val);
        used.insert(val.str());
    }
}

bool VlRandomizer::isFrozenVar(const std::string& name, const VlRandomVar& var) const {
    if (!var.randModeIdxNone()) {
        const VlQueue<CData>* const modep
            = m_staticVars.count(name) ? m_static_randmodep : m_randmodep;
        // modep is never null in practice, the fallthrough matches the return below
        if (VL_UNCOVERABLE(!modep)) return m_disabledVars.count(name) != 0;
        if (!modep->at(var.randModeIdx())) return true;
    }
    // Struct/nested members are disabled via m_disabledVars.
    // They have no randModeIdx of their own.
    return m_disabledVars.count(name) != 0;
}

bool VlRandomizer::hasFrozenVar() const {
    // A disabled var may be another class's static, with no rand_mode in this class
    const bool mayBeFrozen = m_randmodep || m_static_randmodep || !m_disabledVars.empty();
    if (!mayBeFrozen) return false;
    for (const auto& var : m_vars) {
        if (isFrozenVar(var.first, *var.second)) return true;
    }
    return false;
}

bool VlRandomizer::next_check_only(VlRNGReseeds& rngr) { return nextRandomize(rngr, true); }

bool VlRandomizer::next(VlRNGReseeds& rngr) { return nextRandomize(rngr, false); }

bool VlRandomizer::nextRandomize(VlRNGReseeds& rngr, bool checkOnly) {
    // No rand variables: randomize() still checks the constraints (IEEE 1800-2023 18.11.1)
    if (!checkOnly && m_vars.empty() && m_uniqueArrays.empty() && m_constraints.empty()) {
        return true;
    }
    if (checkOnly && m_vars.empty() && m_constraints.empty()) return true;
    VlSolverSession& sess = s_solverSession;
    const VerilatedLockGuard lock{sess.m_mutex};
    m_checkOnly = checkOnly;
    if (!m_softDisables.empty()) applySoftDisables();
    UniqueReads extraOrder;
    std::vector<std::string> uniqueExprs
        = buildUniqueExprs(m_functionDefs.empty() ? nullptr : &extraOrder);
    // A handle can point back to the object being randomized. Inline constraints can
    // register its local field after the handle paths have already been collected.
    if (!m_objectFieldNames.empty()) {
        for (const auto& entry : m_vars) {
            const auto alias = m_objectFieldNames.find(entry.second->storagep());
            if (alias == m_objectFieldNames.end() || m_objectFields.count(entry.first)) continue;
            const VlRandomVar& field = *m_vars.at(alias->second);
            if (field.width() != entry.second->width()
                || field.dimension() != entry.second->dimension()) {
                continue;
            }
            uniqueExprs.push_back("(__Vbv (= " + entry.first + " " + alias->second + "))");
            if (!m_functionDefs.empty()) {
                extraOrder[uniqueExprs.back()] = {&entry.first, &alias->second};
            }
        }
    }
    if (!checkOnly) appendSizeFallbacks(uniqueExprs);

    // A member retains its history until the remaining values become infeasible.
    // Solver-local cycles still restart after a successful change of constraints.
    const size_t previousHash = m_randcConstraintHash;
    decltype(m_randcUsedValues) previousValues;
    if (!checkOnly && !m_randcMembers.empty()) {
        const size_t currentHash = hashConstraints(uniqueExprs);
        // Invalidate history if constraints changed (e.g., constraint_mode toggled)
        if (currentHash != m_randcConstraintHash) {
            previousValues.swap(m_randcUsedValues);
            m_randcConstraintHash = currentHash;
        }
    }

    // Reseeded from outside, so everything cached came from the old seed.
    if (m_ug2.rngReseeds != rngr.reseeds()) m_ug2 = Unigen2State{};

    // Pinned vars make phase ordering moot; skip phased path in check-only.
    bool result;
    if (!m_checkOnly && (!m_solveBefore.empty() || !m_functionDefs.empty())) {
        result = nextPhased(rngr, sess, uniqueExprs, extraOrder);
    } else {
        result = nextFlat(rngr, sess, uniqueExprs);
    }
    m_ug2.rngReseeds = rngr.reseeds();
    if (!result && previousHash != m_randcConstraintHash) {
        previousValues.swap(m_randcUsedValues);
        m_randcConstraintHash = previousHash;
    }
    m_checkOnly = false;
    return result;
}

template <typename T_Names>
std::string VlRandomizer::uniqueGroupExpr(const T_Names& names,
                                          std::vector<const std::string*>* readsp) const {
    size_t count = 0;
    std::ostringstream operands;
    for (const auto& operand : names) {
        const auto it = findUniqueVar(operand);
        if (it == m_vars.end()) continue;
        const int elements = it->second->emitElements(operands, m_arr_vars);
        if (!elements) continue;
        count += elements;
        // The map key lives through this solve; the caller's name may be temporary.
        if (readsp) readsp->push_back(&it->first);
    }
    return count < 2 ? std::string{} : "(__Vbv (distinct" + operands.str() + "))";
}

template <typename T_Operand>
std::string VlRandomizer::guardedUniqueExpr(std::initializer_list<T_Operand> names,
                                            bool recordOrder) {
    std::vector<const std::string*> reads;
    const std::string expr = uniqueGroupExpr(names, recordOrder ? &reads : nullptr);
    if (expr.empty()) return "#b1";
    for (const std::string* namep : reads) m_orderNames.emplace_back(0, *namep);
    return expr;
}

std::string VlRandomizer::uniqueExpr(std::initializer_list<const char*> names, bool recordOrder) {
    return guardedUniqueExpr(names, recordOrder);
}

std::string VlRandomizer::uniqueExpr(bool recordOrder,
                                     std::initializer_list<UniqueOperand> operands) {
    return guardedUniqueExpr(operands, recordOrder);
}

std::vector<std::string> VlRandomizer::buildUniqueExprs(UniqueReads* orderp) const {
    std::vector<std::string> exprs;
    for (const auto& group : m_uniqueArrays) {
        std::vector<const std::string*> reads;
        std::string expr = uniqueGroupExpr(group.second, orderp ? &reads : nullptr);
        if (expr.empty()) continue;
        exprs.push_back(std::move(expr));
        if (orderp) orderp->emplace(exprs.back(), std::move(reads));
    }
    return exprs;
}

// Seed the solver from the object's generator, so a solver-sampled result still
// follows +verilator+seed and the object's random stability.
static void emitSolverSeed(std::ostream& os, VlRNG& rngr) {
    os << "(set-option :random-seed " << (VL_RANDOM_RNG_I(rngr) & 0x7fffffffU) << ")\n";
}

// The runtime's own symbols (these, the __Va<N> and __Vd<N> literals and the __Vcons<N>
// labels) use the __V prefix Verilator reserves, so no random variable shares them
void VlRandomizer::emitDefines(std::ostream& os) const {
    os << "(define-fun __Vbv ((b Bool)) (_ BitVec 1) (ite b #b1 #b0))\n";
    os << "(define-fun __Vbool ((v (_ BitVec 1))) Bool (= #b1 v))\n";
}

void VlRandomizer::emitDeclares(std::ostream& os, bool pinCurrent) const {
    for (const auto& var : m_vars) {
        if (var.second->dimension() > 0) {
            auto arrVarsp = std::make_shared<const ArrayInfoMap>(m_arr_vars);
            var.second->setArrayInfo(arrVarsp);
        }
        os << "(declare-fun " << var.first << " () ";
        var.second->emitType(os);
        os << ")\n";
        // A frozen object field can also be named by a constraint on its parent.
        const bool frozenField = !var.second->dimension() && m_objectFields.count(var.first)
                                 && isFrozenVar(var.first, *var.second);
        if (pinCurrent || frozenField) {
            assert(var.second->dimension() == 0);
            os << "(assert (= " << var.first << ' ';
            var.second->emitConcreteValue(os);
            os << "))\n";
        } else if (var.second->dimension() && m_objectFields.count(var.first)
                   && isFrozenVar(var.first, *var.second)) {
            // A disabled container can still be selected through another handle.
            // Constrain the values at its registered indices or associative keys.
            const VlRandomVar& field = *var.second;
            const int count = field.totalWidth() / field.width();
            for (int i = 0; i < count; ++i) {
                os << "(assert (=";
                field.emitElement(os, i);
                os << ' ';
                field.emitConcreteValue(os, i);
                os << "))\n";
            }
        }
    }
    for (const auto& def : m_functionDefs) os << def;
    for (const auto& shape : m_shapeSymbols) {
        os << "(declare-fun __Vshape" << shape.second << " () (Array (_ BitVec "
           << (32 * shape.first.second) << ") (_ BitVec 32)))\n";
        const auto bindings = m_shapeBindings.find(shape.first);
        if (bindings != m_shapeBindings.end()) {
            for (const auto& entry : bindings->second) {
                os << "(assert (= (select __Vshape" << shape.second << ' ' << entry.first << ") "
                   << entry.second << "))\n";
            }
        }
    }
    // A witness selects a matching element if one exists. Expose the value at this
    // concrete index to the model, including when a random scalar depends on membership.
    for (size_t i = 0; i < m_membershipPredicates.size(); ++i) {
        os << "(define-fun __Vmembership" << i << " ((__VmemberIdx (_ BitVec 32))) Bool "
           << m_membershipPredicates[i] << ")\n";
        os << "(declare-fun __Vwitness" << i << " () (_ BitVec 32))\n";
        os << "(assert (forall ((i (_ BitVec 32))) (=> (__Vmembership" << i << " i) (__Vmembership"
           << i << " __Vwitness" << i << "))))\n";
    }
}

void VlRandomizer::emitAsserts(std::ostream& os, const std::vector<std::string>& extras,
                               bool named, const std::set<std::string>* omitp) const {
    for (const auto& domain : m_varDomains) {
        const auto it = m_vars.find(domain.first);
        if (m_checkOnly || it == m_vars.end() || isFrozenVar(it->first, *it->second)) continue;
        const VlRandomVar& var = *it->second;
        const int elements = var.totalWidth() / var.width();
        for (int i = 0; i < elements; ++i) {
            os << "(assert (let ((__Venum ";
            var.emitElement(os, i);
            os << ")) " << domain.second << "))\n";
        }
    }
    int j = 0;
    for (const std::string& constraint : m_constraints) {
        if (omitp && omitp->count(constraint)) continue;
        if (named) {
            os << "(assert (! (= #b1 " << constraint << ") :named __Vcons" << j++ << "))\n";
        } else {
            os << "(assert (= #b1 " << constraint << "))\n";
        }
    }
    for (const std::string& extra : extras) {
        if (omitp && omitp->count(extra)) continue;
        if (named) {
            os << "(assert (! (= #b1 " << extra << ") :named __Vcons" << j++ << "))\n";
        } else {
            os << "(assert (= #b1 " << extra << "))\n";
        }
    }
}

bool VlRandomizer::nextFlat(VlRNG& rngr, VlSolverSession& sess,
                            const std::vector<std::string>& uniqueExprs)
    VL_REQUIRES(sess.m_mutex) {
    if (!solverSamples() && m_randcMembers.empty() && !m_checkOnly && !hasFrozenVar()
        && unigen2(rngr, sess, uniqueExprs)) {
        return true;
    }
    VlSolverTxn txn{sess};
    if (!txn.ok()) return false;
    std::iostream& os = sess.os();
    const bool hasRandc = !m_checkOnly && !m_randcMembers.empty();
    std::set<std::string> restarted;
    for (int attempt = 0; attempt < (hasRandc ? 2 : 1); ++attempt) {
        os << "(set-option :produce-models true)\n";
        if (!solverSamples()) {
            // Lets the scalar pin path learn which free-bit assumptions conflict.
            os << "(set-option :produce-unsat-assumptions true)\n";
        } else if (!m_checkOnly) {
            // Check-only results are not random, so leave the random state alone
            emitSolverSeed(os, rngr);
        }
        os << "(set-logic " << flatLogic() << ")\n";
        emitDefines(os);
        emitDeclares(os, m_checkOnly);
        emitAsserts(os, uniqueExprs, false);

        // randc exclusions vs. a pinned current value would make every check
        // trivially UNSAT after the first cycle.
        if (hasRandc && !emitRandcExclusions(sess, attempt ? &restarted : nullptr)) return false;

        relaxSoftConstraints(rngr, sess);
        os << "(check-sat)\n";
        const VlSolverStatus status = sess.readStatus();

        if (status != VlSolverStatus::SAT) {
            if (status != VlSolverStatus::UNSAT) return false;
            os << "(reset)\n";
            // Retry with the remaining feasible cycles.
            if (hasRandc && hasRandcHistory() && attempt == 0) { continue; }
            // Skip the unsat-core path in check-only: it re-declares vars
            // without pinning, so the solver's free assignment would clobber
            // user state.
            if (m_checkOnly) return false;
            // Genuine unsat: report via unsat-core
            reportUnsatSetup(sess, uniqueExprs);
            return false;
        }
        if (!applyModel(sess)) return false;

        if (!m_checkOnly) {
            if (!solverSamples()) solveDiversity(rngr, sess);
            // Check-only must not advance randc cycle state.
            recordRandcValues(attempt ? &restarted : nullptr);
        }
        return true;
    }
    return false;  // Should not reach here
}

// Enumerate one cell of the solution space, and cache the solutions in m_ug2.loThreshWitnesses.
// The next call with the same constraint set will drain the cache before running the full
// mechanism again.
bool VlRandomizer::unigen2(VlRNG& rngr, VlSolverSession& sess,
                           const std::vector<std::string>& uniqueExprs) VL_REQUIRES(sess.m_mutex) {
    if (!m_softConstraints.empty()) return false;

    const size_t currentHash = hashConstraints(uniqueExprs);
    // Params and batch are computed for specific constraint set, so drop them
    // once it changes.
    if (m_ug2.paramHash != currentHash) {
        m_ug2.loThreshWitnesses.clear();
        m_ug2.paramsValid = false;
        m_ug2.isLargeSpace = false;
        m_ug2.paramHash = currentHash;
        // First sighting of this constraint set.
        // Decline now and let the next call with the same set run UG2.
        return false;
    }

    // Nothing cached from a previous UG2 run, so refill the batch first.
    if (m_ug2.loThreshWitnesses.empty()) {
        VlSolverTxn txn{sess};
        if (!txn.ok()) return false;
        std::iostream& solver = sess.os();

        solver << "(set-option :produce-models true)\n";
        solver << "(set-logic " << flatLogic() << ")\n";
        emitDefines(solver);
        emitDeclares(solver, false);
        emitAsserts(solver, uniqueExprs, false);

        if (!m_ug2.paramsValid) {
            // Searches once per constraint set for how finely to cut the space, and
            // caches parameters
            if (!estimateParameters(sess, rngr)) return false;
            m_ug2.paramsValid = true;
            m_ug2.lastSuccessI = -1;  // new params, so the old hint no longer applies
        }

        // A failed enumeration, as after a solver error, falls back to the plain solve
        if (!generateSamples(sess, rngr)) return false;
    }

    // Cached or just refilled - there is a witness to write into the variables
    Witness witness = std::move(m_ug2.loThreshWitnesses.back());
    m_ug2.loThreshWitnesses.pop_back();
    writeBackWitness(witness);
    return true;
}

void VlRandomizer::writeBackWitness(const Witness& witness) {
    for (const auto& varEntry : witness) {
        const auto& varp = m_vars.at(varEntry.first);
        for (const auto& elemEntry : varEntry.second) {
            if (varp->dimension() > 0) {
                // set() needs current array info, and a witness from the
                // cached batch skips the solver, so nothing else sets it.
                auto arrVarsp = std::make_shared<const ArrayInfoMap>(m_arr_vars);
                varp->setArrayInfo(arrVarsp);
                std::ostringstream idxStream;
                idxStream << "#x" << std::hex << std::setw(8) << std::setfill('0')
                          << elemEntry.first;
                varp->set(idxStream.str(), elemEntry.second);
            } else {
                varp->set("", elemEntry.second);
            }
        }
    }
}

// Ask for a solution, block it, ask again - so every answer is a new one.
int VlRandomizer::bsat(VlSolverSession& sess, size_t bound, std::vector<Witness>& witnesses,
                       VlRNG* diversifyRngp) VL_REQUIRES(sess.m_mutex) {
    std::iostream& solver = sess.os();
    witnesses.clear();
    witnesses.reserve(bound);
    // get-value responses preserve request order, so build the (var,
    // element) order once and read results back positionally.
    std::vector<std::pair<std::string, int>>& order = m_ug2.bsatOrder;
    order.clear();
    for (const auto& var : m_vars) {
        const int elementCount = var.second->totalWidth() / var.second->width();
        for (int j = 0; j < elementCount; ++j) order.emplace_back(var.first, j);
    }

    int assumeNum = 0;
    while (witnesses.size() < bound) {
        VlSolverStatus status = VlSolverStatus::FAIL;
        if (diversifyRngp && !witnesses.empty()) {
            // To increase the randomization, add an assumption for one var in one specific call
            const Witness& prev = witnesses.back();
            const std::pair<std::string, int>& pick
                = order[VL_RANDOM_RNG_I(*diversifyRngp) % order.size()];
            solver << "(declare-fun __Vd" << assumeNum << " () Bool)\n";
            solver << "(assert (= __Vd" << assumeNum << " (not (=";
            m_vars.at(pick.first)->emitElement(solver, pick.second);
            solver << ' ' << prev.at(pick.first).at(pick.second) << "))))\n";
            solver << "(check-sat-assuming (__Vd" << assumeNum << "))\n";
            ++assumeNum;
            status = sess.readStatus();
            // The solver may not support assumptions; get back in step for the plain check
            if (status == VlSolverStatus::FAIL) sess.resync();
        }
        if (status != VlSolverStatus::SAT) {
            solver << "(check-sat)\n";
            status = sess.readStatus();
        }
        if (status != VlSolverStatus::SAT) {
            // "unsat" is the cell running out; anything else is the solver giving up
            if (VL_UNLIKELY(status != VlSolverStatus::UNSAT)) return -1;
            break;
        }

        solver << "(get-value (";
        for (const auto& entry : order) m_vars.at(entry.first)->emitElement(solver, entry.second);
        solver << "))\n";

        // Read the whole balanced reply first, so a malformed one cannot desync the pipe
        std::string reply;
        if (VL_UNLIKELY(!sess.readSExpr(reply))) return -1;
        std::istringstream is{reply};
        char c = 0;
        is >> c;  // readSExpr only returns a reply that opens with '('
        Witness witness;
        for (const auto& entry : order) {
            if (VL_UNLIKELY(!(is >> c) || c != '(')) return -1;  // LCOV_EXCL_BR_LINE
            std::string exprHead;
            is >> exprHead;  // bare var name, or literally "(select" if an array element
            const bool isSelect = exprHead == "(select";
            if (isSelect) readUntilBalanced(is);
            if (VL_UNLIKELY(!isSelect && exprHead != entry.first)) return -1;
            std::string value;
            std::getline(is, value, ')');
            // The batch outlives this call, so reject a bad value before it is cached
            if (VL_UNLIKELY(!validSMTNum(value))) return -1;
            witness[entry.first][entry.second] = value;
        }  // LCOV_EXCL_BR_LINE
        if (VL_UNLIKELY(!(is >> c) || c != ')')) return -1;  // LCOV_EXCL_BR_LINE

        // Forbid this exact assignment so the next
        // (check-sat) is forced to find a genuinely different witness.
        solver << "(assert (not (and";
        for (const auto& varEntry : witness) {
            for (const auto& elemEntry : varEntry.second) {
                solver << " (=";
                m_vars.at(varEntry.first)->emitElement(solver, elemEntry.first);
                solver << ' ' << elemEntry.second << ")";
            }
        }
        solver << ")))\n";
        witnesses.push_back(std::move(witness));
    }  // LCOV_EXCL_BR_LINE
    return static_cast<int>(witnesses.size());
}

// Each equation selects a random subset of bits by a coin-flip for each bit, and then sets the XOR
// of those bits to a random value.
void VlRandomizer::unigenXors(std::iostream& solver, VlRNG& rngr, int bits) {
    if (bits <= 0) return;  // 0 hash constraints == no extra assertion needed at all
    std::vector<bool> target(bits);
    for (int k = 0; k < bits; ++k) target[k] = VL_RANDOM_RNG_I(rngr) & 1;

    solver << "(assert ";
    solver << "(= #b";
    for (int k = 0; k < bits; ++k) solver << (target[k] ? '1' : '0');
    if (bits > 1) solver << " (concat";
    for (int k = 0; k < bits; ++k) {
        // #b0 seeds the bvxor chain so it's always >=2 operands (valid even
        // if this equation's coin flips happen to select zero/one bits).
        // 0 xor 0 == 0, 0 xor 1 == 1, so the seed cannot change the result.
        solver << " (bvxor #b0";
        for (const auto& var : m_vars) {
            for (int j = 0; j < var.second->totalWidth(); ++j) {
                if (VL_RANDOM_RNG_I(rngr) & 1) var.second->emitExtract(solver, j);
            }
        }
        solver << ')';
    }
    if (bits > 1) solver << ')';
    solver << "))\n";
}

// --- UniGen2 constants ---
static constexpr double ug2Kappa = 0.638;  // Parameter controlling the tolerance of the uniformity
                                           // guarantee. Set at the paper's default value.
// Values used in the large space mode:
static constexpr int ug2HiThreshLargeSpace = 16;  // Num of solutions to enumerate
static constexpr int ug2BatchLargeSpace = 16;  // Num of solutions to cache
static constexpr int ug2HashBitsLargeSpace
    = 10;  // Num of XORs to add to the solver, also cap of the bsat() search

bool VlRandomizer::estimateParameters(VlSolverSession& sess, VlRNG& rngr)
    VL_REQUIRES(sess.m_mutex) {
    std::iostream& solver = sess.os();
    // Below formulas are taken from the UniGen2 paper, Sec. 4, Algorithm 1
    const double pivot = ceil(4.03 * pow((1 + 1 / ug2Kappa), 2));
    m_ug2.hiThresh = static_cast<int>(ceil(1 + sqrt(2) * (1 + ug2Kappa) * pivot));
    m_ug2.loThresh = static_cast<int>(floor(pivot / (sqrt(2) * (1 + ug2Kappa))));

    // A space so small can never reach loThresh, so enumerate it whole instead.
    // push/pop keeps bsat() blocking clauses out of that search.
    solver << "(push 1)\n";
    std::vector<Witness> tinyWitnesses;
    const int tinyCellSize = bsat(sess, 61, tinyWitnesses);
    solver << "(pop 1)\n";
    if (tinyCellSize < 0) return false;
    if (tinyCellSize >= 1 && tinyCellSize <= 60) {
        m_ug2.hashBits = 0;
        m_ug2.loThresh = tinyCellSize;  // batch = the whole enumerated set
        m_ug2.hiThresh = tinyCellSize + 1;
        return true;
    }

    int totalBits = 0;
    for (const auto& var : m_vars) totalBits += var.second->totalWidth();
    int solCount = 0;
    // Cap the search with ug2HashBitsLargeSpace: Larger spaces cannot be hashed in useful
    // time, so stop and just use fixed number of XORs. Limit set empirically from measured solve
    // times.
    const int iMax = totalBits < ug2HashBitsLargeSpace ? totalBits : ug2HashBitsLargeSpace;
    std::vector<Witness> witnesses;  // Reused across trials; bsat() clears it
    for (int i = 1; i <= iMax; ++i) {
        solver << "(push 1)\n";
        unigenXors(solver, rngr, i);
        const int bound = 61;
        solCount = bsat(sess, bound, witnesses);
        if (solCount < 0) {
            solver << "(pop 1)\n";
            return false;
        }
        if (solCount >= 1 && solCount < bound) {
            m_ug2.hashBits
                = static_cast<int>(round(log2(solCount) + i + log2(1.8)
                                         - log2(pivot)));  // formula taken from the Unigen2 paper
            solver << "(pop 1)\n";
            return true;
        }
        solver << "(pop 1)\n";
    }
    m_ug2.isLargeSpace = true;
    m_ug2.hashBits = ug2HashBitsLargeSpace;
    m_ug2.hiThresh = ug2HiThreshLargeSpace;
    return true;
}

bool VlRandomizer::generateSamples(VlSolverSession& sess, VlRNG& rngr) VL_REQUIRES(sess.m_mutex) {
    std::iostream& solver = sess.os();
    // Try whichever of hashBits number worked last call first
    // (UniGen2 Sec. 4, "leapfrogging" in spirit but without weakening guarantees).
    // On a large space no cell was ever enumerable, so just try most hash bits first for the
    // smallest cell.
    const int lowestCount = m_ug2.hashBits - 2;
    int candidates[3] = {lowestCount, lowestCount + 1, lowestCount + 2};
    if (m_ug2.isLargeSpace) {
        candidates[0] = m_ug2.hashBits;
        candidates[1] = m_ug2.hashBits - 1;
        candidates[2] = m_ug2.hashBits - 2;
    } else if (m_ug2.lastSuccessI >= 0) {
        std::swap(candidates[0], candidates[m_ug2.lastSuccessI - lowestCount]);
    }

    std::vector<Witness> witnesses;  // Reused across candidates; bsat() clears it
    for (int t = 0; t < 3; ++t) {
        const int i = candidates[t];
        if (i < 0) continue;  // hashBits below 2 leaves fewer than three counts to try

        solver << "(push 1)\n";
        unigenXors(solver, rngr, i);
        const int solCount
            = bsat(sess, m_ug2.hiThresh, witnesses, m_ug2.isLargeSpace ? &rngr : nullptr);
        if (m_ug2.loThresh <= solCount && (solCount < m_ug2.hiThresh || m_ug2.isLargeSpace)) {
            m_ug2.lastSuccessI = i;
            const int take
                = m_ug2.isLargeSpace ? std::min(ug2BatchLargeSpace, solCount) : m_ug2.loThresh;
            // Pick them at random rather than the first ones enumerated -
            // partial Fisher-Yates, so the picks stay distinct.
            m_ug2.loThreshWitnesses.clear();
            std::vector<int> indices(witnesses.size());
            for (size_t k = 0; k < indices.size(); ++k) indices[k] = static_cast<int>(k);
            for (int k = 0; k < take; ++k) {
                const size_t pick
                    = static_cast<size_t>(k) + (VL_RANDOM_RNG_I(rngr) % (indices.size() - k));
                std::swap(indices[k], indices[pick]);
                m_ug2.loThreshWitnesses.push_back(std::move(witnesses[indices[k]]));
            }
            solver << "(pop 1)\n";
            return true;
        }
        solver << "(pop 1)\n";
    }
    m_ug2.lastSuccessI = -1;
    return false;
}

void VlRandomizer::solveDiversity(VlRNG& rngr, VlSolverSession& sess) VL_REQUIRES(sess.m_mutex) {
    bool hasArray = false;
    for (const auto& var : m_vars) {
        if (var.second->dimension() > 0) {
            hasArray = true;
            break;
        }
    }
    if (hasArray) {
        solveDiversityXor(rngr, sess);
    } else {
        solveDiversityPins(rngr, sess);
    }
}

void VlRandomizer::solveDiversityPins(VlRNG& rngr, VlSolverSession& sess)
    VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    // Tie each free bit to a random target via an assumption literal;
    // drop one conflicting literal per round until compatible
    int npins = 0;
    for (const auto& var : m_vars) {
        const int w = var.second->totalWidth();
        for (int b = 0; b < w; ++b) {
            const bool target = (VL_RANDOM_RNG_I(rngr) & 1);
            os << "(declare-fun __Va" << npins << " () Bool)\n";
            os << "(assert (= __Va" << npins << " (=";
            var.second->emitExtract(os, b);
            os << " #b" << (target ? '1' : '0') << ")))\n";
            ++npins;
        }
    }
    std::vector<bool> dropped(npins, false);
    for (int round = 0; round <= npins; ++round) {
        os << "(check-sat-assuming (";
        for (int k = 0; k < npins; ++k) {
            if (!dropped[k]) os << " __Va" << k;
        }
        os << "))\n";
        const VlSolverStatus status = sess.readStatus();
        if (status == VlSolverStatus::SAT) {
            applyModel(sess);
            return;
        }
        // Unknown or failure: the base solution already written stands
        if (status != VlSolverStatus::UNSAT) return;
        // get-unsat-assumptions only echoes still-active literals,
        // so the first in-range index is a live conflicting bit.
        const std::vector<int> core = readUnsatAssumptions(sess);
        bool droppedOne = false;
        for (const int idx : core) {
            if (idx < npins) {
                dropped[idx] = true;
                droppedOne = true;
                break;
            }
        }
        if (!droppedOne) return;
    }
}

void VlRandomizer::solveDiversityXor(VlRNG& rngr, VlSolverSession& sess)
    VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    for (int i = 0; i < _VL_SOLVER_HASH_LEN_TOTAL; ++i) {
        os << "(assert ";
        randomConstraint(os, rngr, _VL_SOLVER_HASH_LEN);
        os << ")\n";
        os << "\n(check-sat)\n";
        if (sess.readStatus() != VlSolverStatus::SAT) break;
        if (!applyModel(sess)) break;
    }
}

// Counts of weighted values can exceed a machine word. Do this arithmetic only when the
// initially sampled preference conflicts or a range depends on the current solution.
namespace {
class DistCount final {
    std::vector<uint32_t> m_words;  // Unsigned, least-significant word first
    void trim() {
        while (!m_words.empty() && !m_words.back()) m_words.pop_back();
    }

public:
    explicit DistCount(uint32_t value = 0) {
        if (value) m_words.push_back(value);
    }
    explicit DistCount(const VlRandomizer::DistValue& value) {
        m_words.resize(value.words.size() / sizeof(uint32_t));
        if (!m_words.empty()) std::memcpy(m_words.data(), value.words.data(), value.words.size());
        trim();
    }
    DistCount(int bits, const std::string& literal) {
        m_words.resize(VL_WORDS_I(bits));
        parseSMTNum(bits, WDataOutP::external(m_words.data()), literal);
        trim();
    }
    bool zero() const { return m_words.empty(); }
    bool operator<(const DistCount& rhs) const {
        if (m_words.size() != rhs.m_words.size()) return m_words.size() < rhs.m_words.size();
        return std::lexicographical_compare(m_words.rbegin(), m_words.rend(), rhs.m_words.rbegin(),
                                            rhs.m_words.rend());
    }
    DistCount operator+(const DistCount& rhs) const {
        DistCount out;
        uint64_t carry = 0;
        for (size_t i = 0; i < std::max(m_words.size(), rhs.m_words.size()); ++i) {
            if (i < m_words.size()) carry += m_words[i];
            if (i < rhs.m_words.size()) carry += rhs.m_words[i];
            out.m_words.push_back(static_cast<uint32_t>(carry));
            carry >>= 32;
        }
        if (carry) out.m_words.push_back(static_cast<uint32_t>(carry));
        return out;
    }
    DistCount operator-(const DistCount& rhs) const {
        DistCount out = *this;
        uint64_t borrow = 0;
        for (size_t i = 0; i < m_words.size(); ++i) {
            if (i < rhs.m_words.size()) borrow += rhs.m_words[i];
            out.m_words[i] -= static_cast<uint32_t>(borrow);
            borrow = m_words[i] < borrow;
        }
        out.trim();
        return out;
    }
    DistCount operator*(const DistCount& rhs) const {
        DistCount out;
        if (zero() || rhs.zero()) return out;
        out.m_words.resize(m_words.size() + rhs.m_words.size());
        for (size_t i = 0; i < m_words.size(); ++i) {
            uint64_t carry = 0;
            for (size_t j = 0; j < rhs.m_words.size(); ++j) {
                carry += static_cast<uint64_t>(m_words[i]) * rhs.m_words[j] + out.m_words[i + j];
                out.m_words[i + j] = static_cast<uint32_t>(carry);
                carry >>= 32;
            }
            out.m_words[i + rhs.m_words.size()] = static_cast<uint32_t>(carry);
        }
        out.trim();
        return out;
    }
    static DistCount power2(size_t bits) {
        DistCount out;
        out.m_words.resize(bits / 32 + 1);
        out.m_words.back() = 1U << (bits % 32);
        return out;
    }
    size_t bits() const {
        return zero() ? 0 : 32 * (m_words.size() - 1) + VL_MOSTSETBITP1_I(m_words.back());
    }
    size_t asIndex() const { return zero() ? 0 : m_words.front(); }
    DistCount half() const {
        DistCount out = *this;
        uint32_t carry = 0;
        for (auto it = out.m_words.rbegin(); it != out.m_words.rend(); ++it) {
            const uint32_t next = *it << 31;
            *it = (*it >> 1) | carry;
            carry = next;
        }
        out.trim();
        return out;
    }
    DistCount drawBelow(VlRNG& rngr) const {
        const DistCount max = *this - DistCount{1};
        if (max.zero()) return max;
        DistCount draw = max;
        const uint32_t mask = VL_MASK_I(VL_MOSTSETBITP1_I(max.m_words.back()));
        do {
            for (uint32_t& word : draw.m_words) word = VL_RANDOM_RNG_I(rngr);
            draw.m_words.back() &= mask;
        } while (max < draw);
        draw.trim();
        return draw;
    }
    std::string literal(int bits) const {
        std::string s(bits + 2, '0');
        s[0] = '#';
        s[1] = 'b';
        for (int i = 0; i < bits && static_cast<size_t>(i / 32) < m_words.size(); ++i)
            s[s.size() - 1 - i] += (m_words[i / 32] >> (i % 32)) & 1;
        return s;
    }
};
}  // namespace

// IEEE 1800-2023 18.5.3: retain the entire weight of each feasible range, even
// when only part of it survives. First choose a bucket, then choose its value.
bool VlRandomizer::retryDist(VlRNG& rngr, VlSolverSession& sess, size_t index)
    VL_REQUIRES(sess.m_mutex) {
    const DistCount one{1};
    struct Bucket final {
        const DistItem* itemp;
        DistCount weight, count;  // A symbolic count stays in the solver
        bool symbolicCount;
        std::string start, end;  // Cumulative SMT masses when a := size is symbolic
    };
    const DistChoice& choice = m_distChoices[index];
    std::vector<Bucket> buckets;
    size_t maxMassBits = 1;
    for (size_t n = index ? m_distChoices[index - 1].end : 0; n < choice.end; ++n) {
        const DistItem& item = m_distItems[n];
        const DistCount weight{item.weight};
        const DistCount count
            = !item.offsetBits || item.count.solverBits ? one : DistCount{item.count};
        if (weight.zero() || (count.zero() && !item.whole)) continue;
        const size_t countBits = item.count.solverBits ? item.count.solverBits : count.bits();
        maxMassBits = std::max(maxMassBits, weight.bits() + (item.whole ? 0 : countBits));
        buckets.push_back({&item, weight, count, item.count.solverBits != 0, {}, {}});
    }
    if (buckets.empty()) return true;
    std::iostream& os = sess.os();
    const std::string offset = "|@dist.offset." + std::to_string(index) + "|";
    const std::string rank = "|@dist.rank." + std::to_string(index) + "|";
    const auto declare = [&](const std::string& name, size_t bits) {
        os << "(declare-fun " << name << " () (_ BitVec " << bits << "))\n";
    };
    const auto zeroExtend = [](const std::string& value, size_t bits, size_t target) {
        return bits == target
                   ? value
                   : "((_ zero_extend " + std::to_string(target - bits) + ") " + value + ")";
    };
    const auto range = [](const std::string& lower, const std::string& value,
                          const std::string& upper) {
        return "(and (bvule " + lower + " " + value + ") (bvult " + value + " " + upper + "))";
    };
    const auto member
        = [&](const DistItem& item, const std::string& point, const std::string& rule) {
              os << "(assert (= #b1 (let ((|@dist.offset| " << point << ") (|@dist.rank-ok| "
                 << rule << ")) " << item.term << ")))\n";
          };
    const auto check = [&](bool commit) VL_REQUIRES(sess.m_mutex) {
        os << "(check-sat)\n";
        const VlSolverStatus status = sess.readStatus();
        if (!commit || status != VlSolverStatus::SAT) os << "(pop 1)\n";
        return status;
    };
    // A previous solve layer or a relation between two still-free endpoints can
    // determine the size exactly. Use native arithmetic only after proving that
    // every remaining model has that size. The endpoints themselves remain free.
    for (Bucket& b : buckets) {
        if (!b.symbolicCount) continue;
        const DistValue& count = b.itemp->count;
        os << "(push 1)\n(define-fun |@dist.count| () (_ BitVec " << count.solverBits << ") "
           << count.words << ")\n(check-sat)\n";
        const VlSolverStatus base = sess.readStatus();
        if (base != VlSolverStatus::SAT) {
            os << "(pop 1)\n";
            return base != VlSolverStatus::FAIL;
        }
        os << "(get-value (|@dist.count|))\n";
        std::map<std::string, std::string> values;
        if (!readPhaseValues(sess, values) || values.size() != 1
            || !validSMTNum(values.begin()->second)) {
            os << "(pop 1)\n";
            return false;
        }
        const std::string& literal = values.begin()->second;
        os << "(assert (distinct |@dist.count| " << literal << "))\n";
        const VlSolverStatus different = check(false);
        if (different == VlSolverStatus::FAIL) return false;
        if (different == VlSolverStatus::UNSAT) {
            b.count = DistCount{count.solverBits, literal};
            b.symbolicCount = false;
        }
    }
    buckets.erase(
        std::remove_if(buckets.begin(), buckets.end(),
                       [](const Bucket& b) { return b.count.zero() && !b.itemp->whole; }),
        buckets.end());
    if (buckets.empty()) return true;
    // A uniform rank in [0,P) gives exactly floor(P/size) tickets to every
    // ordinal. The unused upper tail is rejected. Bounds remain free to vary.
    const auto partition = [&](size_t bits, const std::string& r, const std::string& size,
                               const std::string& lo, const std::string& end) {
        const std::string stride
            = "(bvudiv " + DistCount::power2(bits).literal(bits + 1) + " " + size + ")";
        return "(let ((|@dist.unit| " + stride + ")) "
               + range("(bvmul |@dist.unit| " + lo + ")", zeroExtend(r, bits, bits + 1),
                       "(bvmul |@dist.unit| " + end + ")")
               + ")";
    };
    const auto sampleDistValues = [&](const DistCount& count,
                                      const auto& probe) VL_REQUIRES(sess.m_mutex) {
        using Span = std::pair<DistCount, DistCount>;  // Half-open intervals of possible ranks
        // Interleaved feasible ranks (e.g. fixed low bits) can defeat interval
        // pruning. Search in bit-reversed order when pruning makes little progress.
        // Each pool independently retains every feasible rank exactly once.
        std::vector<Span> forward{{DistCount{}, count}};
        std::vector<Span> reverse;
        DistCount available = count;
        const DistCount max = count - one;
        const size_t width = max.bits();
        DistCount other = DistCount::power2(width);
        bool lowFirst = false;
        const auto testSpan = [&](const DistCount& lo, const DistCount& end,
                                  bool commit) VL_REQUIRES(sess.m_mutex) {
            const auto rankTerm = [&](size_t bits) {
                if (commit) {
                    std::string point = lo.literal(bits);
                    if (lowFirst) {
                        std::reverse(point.end() - width, point.end());
                        // A non-power-of-two bucket has padding in the reversed order.
                        if (point > max.literal(bits)) os << "(assert false)\n";
                    }
                    return point;
                }
                declare(rank, bits);
                if (lowFirst) {
                    // Aligned power-of-two spans fix a suffix of the actual rank.
                    const size_t fixed = width + 1 - (end - lo).bits();
                    os << "(assert (bvule " << rank << " " << max.literal(bits) << "))\n";
                    if (fixed) {
                        std::string suffix = lo.literal(width).substr(2, fixed);
                        std::reverse(suffix.begin(), suffix.end());
                        os << "(assert (= ((_ extract " << fixed - 1 << " 0) " << rank << ") #b"
                           << suffix << "))\n";
                    }
                } else {
                    os << "(assert (bvuge " << rank << " " << lo.literal(bits) << "))\n"
                       << "(assert (bvule " << rank << " " << (end - one).literal(bits) << "))\n";
                }
                return rank;
            };
            return probe(rankTerm, commit);
        };
        while (true) {
            if (lowFirst && reverse.empty()) reverse.emplace_back(DistCount{}, available);
            auto& spans = lowFirst ? reverse : forward;
            DistCount pick = available.drawBelow(rngr);
            size_t selected = 0;
            while (!(pick < spans[selected].second - spans[selected].first)) {
                pick = pick - (spans[selected].second - spans[selected].first);
                ++selected;
            }
            const Span span = spans[selected];
            const DistCount value = span.first + pick;
            VlSolverStatus status = testSpan(value, value + one, true);
            if (status != VlSolverStatus::UNSAT) return status;
            DistCount lo = span.first, end = span.second;
            // A sparse 128-bit range may have just one feasible value. Remove a whole
            // proven-infeasible interval, keeping every other value equally likely.
            while (one < end - lo) {
                status = testSpan(lo, end, false);
                if (status == VlSolverStatus::UNSAT) break;
                if (status != VlSolverStatus::SAT) return status;
                const DistCount mid = lo + (end - lo).half();
                // Keep reversed spans aligned by retaining each sibling separately.
                if (value < mid) {
                    if (lowFirst) spans.emplace_back(mid, end);
                    end = mid;
                } else {
                    if (lowFirst) spans.emplace_back(lo, mid);
                    lo = mid;
                }
            }
            spans.erase(spans.begin() + selected);
            if (!lowFirst) {
                if (span.first < lo) spans.emplace_back(span.first, lo);
                if (end < span.second) spans.emplace_back(end, span.second);
            }
            if (spans.empty()) return VlSolverStatus::UNSAT;
            available = available - (end - lo);
            // Prefer the smaller search space. Try the other direction when
            // similarly sized pools would otherwise prune only small intervals.
            if (other.bits() <= available.bits() + 1 && (end - lo).bits() + 1 < available.bits()) {
                std::swap(available, other);
                lowFirst = !lowFirst;
            }
        }
    };
    const auto drawValue = [&](const Bucket& bucket) VL_REQUIRES(sess.m_mutex) {
        const DistItem& item = *bucket.itemp;
        if (bucket.count.zero()) return VlSolverStatus::UNSAT;
        if (!bucket.symbolicCount) {
            const auto probe = [&](const auto& rankTerm, bool commit) VL_REQUIRES(sess.m_mutex) {
                os << "(push 1)\n";
                member(item, item.offsetBits ? rankTerm(item.offsetBits) : "#b0", "true");
                return check(commit);
            };
            return sampleDistValues(bucket.count, probe);
        }
        const size_t bits = item.count.solverBits + 32;
        const std::string count = zeroExtend(item.count.words, item.count.solverBits, bits + 1);
        const std::string off = zeroExtend(offset, item.offsetBits, bits + 1);
        const std::string upper = "(bvadd " + off + " " + one.literal(bits + 1) + ")";
        const auto probe = [&](const auto& rankTerm, bool commit) VL_REQUIRES(sess.m_mutex) {
            os << "(push 1)\n";
            declare(offset, item.offsetBits);
            const std::string r = rankTerm(bits);
            // off < count also excludes an empty/descending range.
            member(item, offset,
                   "(and (bvult " + off + " " + count + ") "
                       + partition(bits, r, count, off, upper) + ")");
            return check(commit);
        };
        return sampleDistValues(DistCount::power2(bits), probe);
    };
    if (std::none_of(buckets.begin(), buckets.end(),
                     [](const Bucket& b) { return !b.itemp->whole && b.symbolicCount; })) {
        // A failed sample inside a still-feasible bucket must stay in that bucket.
        // Subsequent tickets are needed only after exhausting an entire bucket.
        DistCount ticket;
        bool original = !choice.symbolic;
        if (original) ticket = DistCount{choice.ticket} - one;
        while (!buckets.empty()) {
            const auto mass
                = [](const Bucket& b) { return b.itemp->whole ? b.weight : b.weight * b.count; };
            if (!original) {
                DistCount total;
                for (const Bucket& b : buckets) total = total + mass(b);
                ticket = total.drawBelow(rngr);
            }
            original = false;
            size_t selected = 0;
            while (selected + 1 < buckets.size() && !(ticket < mass(buckets[selected]))) {
                ticket = ticket - mass(buckets[selected]);
                ++selected;
            }
            const VlSolverStatus status = drawValue(buckets[selected]);
            if (status != VlSolverStatus::UNSAT) return status != VlSolverStatus::FAIL;
            buckets.erase(buckets.begin() + selected);
        }
        return true;
    }
    // A := weight depends on a solver-chosen cardinality. Select by its cumulative
    // mass within the current model, without introducing a solve-before edge or
    // substituting a previous randomize() call's C++ endpoint values.
    for (auto it = buckets.begin(); it != buckets.end();) {
        os << "(push 1)\n";
        if (it->itemp->offsetBits) declare(offset, it->itemp->offsetBits);
        member(*it->itemp, it->itemp->offsetBits ? offset : "#b0", "true");
        const VlSolverStatus status = check(false);
        if (status == VlSolverStatus::UNSAT)
            it = buckets.erase(it);
        else if (status == VlSolverStatus::SAT)
            ++it;
        else
            return status != VlSolverStatus::FAIL;
    }
    if (buckets.empty()) return true;
    const size_t bits = maxMassBits + DistCount{static_cast<uint32_t>(buckets.size())}.bits() + 32;
    const size_t width = bits + 1;
    os << "(push 1)\n";
    std::string total = DistCount{}.literal(width);
    for (size_t i = 0; i < buckets.size(); ++i) {
        Bucket& b = buckets[i];
        b.start = total;
        std::string mass = b.weight.literal(width);
        if (!b.itemp->whole) {
            const auto& c = b.itemp->count;
            const std::string count = b.symbolicCount ? zeroExtend(c.words, c.solverBits, width)
                                                      : b.count.literal(width);
            mass = "(bvmul " + mass + " " + count + ")";
        }
        b.end = "|@dist.sum." + std::to_string(index) + "." + std::to_string(i) + "|";
        os << "(define-fun " << b.end << " () (_ BitVec " << width << ") (bvadd " << total << " "
           << mass << "))\n";
        total = b.end;
    }
    size_t selected = 0;
    const size_t first
        = DistCount{static_cast<uint32_t>(buckets.size())}.drawBelow(rngr).asIndex();
    const std::string bucketOffset = "|@dist.bucket.offset." + std::to_string(index) + "|";
    const auto choose = [&](const auto& rankTerm, bool commit) VL_REQUIRES(sess.m_mutex) {
        for (size_t j = 0; j < buckets.size(); ++j) {
            const size_t i = (j + first) % buckets.size();
            Bucket& b = buckets[i];
            os << "(push 1)\n";
            if (b.itemp->offsetBits) declare(bucketOffset, b.itemp->offsetBits);
            const std::string r = rankTerm(bits);
            member(*b.itemp, b.itemp->offsetBits ? bucketOffset : "#b0",
                   partition(bits, r, total, b.start, b.end));
            const VlSolverStatus status = check(commit);
            if (status != VlSolverStatus::UNSAT) {
                selected = i;
                return status;
            }
        }
        return VlSolverStatus::UNSAT;
    };
    VlSolverStatus status = sampleDistValues(DistCount::power2(bits), choose);
    if (status == VlSolverStatus::SAT) {
        status = drawValue(buckets[selected]);
        if (status != VlSolverStatus::SAT) os << "(pop 1)\n";
    }
    if (status != VlSolverStatus::SAT) os << "(pop 1)\n";
    return status != VlSolverStatus::FAIL;
}

// Re-add softs highest-priority first, dropping incompatible ones.
void VlRandomizer::relaxSoftConstraints(VlRNG& rngr, VlSolverSession& sess,
                                        const std::set<std::string>* omitp,
                                        const std::vector<std::string>* layerp,
                                        const std::map<std::string, std::string>* solvedp)
    VL_REQUIRES(sess.m_mutex) {
    if (m_softConstraints.empty()) return;
    std::iostream& os = sess.os();
    const auto omit = [&](const SoftConstraint& soft) {
        if (omitp && omitp->count(soft.term)) return true;
        if (!solvedp || soft.distIndex == std::string::npos) return false;
        // A later target's preference must not bias the current layer. Its hard
        // membership and any ordinary source soft still constrain every phase.
        const std::string& target = m_distChoices[soft.distIndex].target;
        if (target.empty()) return false;
        if (layerp) return std::find(layerp->begin(), layerp->end(), target) == layerp->end();
        return solvedp->count(target) != 0;
    };
    const auto needsModel = [&](const SoftConstraint& soft) {
        return !omit(soft) && soft.distIndex != std::string::npos
               && m_distChoices[soft.distIndex].symbolic;
    };
    if (std::none_of(m_softConstraints.begin(), m_softConstraints.end(), needsModel)) {
        os << "(push 1)\n";
        for (const SoftConstraint& soft : m_softConstraints) {
            if (!omit(soft)) os << "(assert (= #b1 " << soft.term << "))\n";
        }
        os << "(check-sat)\n";
        const VlSolverStatus status = sess.readStatus();
        if (status == VlSolverStatus::SAT || status == VlSolverStatus::FAIL) return;
        os << "(pop 1)\n";
    }
    // IEEE 18.5.13.2: even a lower-priority source soft precedes a bucket draw.
    for (const bool choices : {false, true}) {
        for (auto it = m_softConstraints.rbegin(); it != m_softConstraints.rend(); ++it) {
            if ((it->kind != SoftKind::SOURCE) != choices) continue;
            if (omit(*it)) continue;
            if (needsModel(*it)) {
                if (!retryDist(rngr, sess, it->distIndex)) return;
                continue;
            }
            os << "(push 1)\n";
            os << "(assert (= #b1 " << it->term << "))\n";
            os << "(check-sat)\n";
            const VlSolverStatus probe = sess.readStatus();
            if (probe == VlSolverStatus::FAIL) return;
            if (probe != VlSolverStatus::SAT) {
                os << "(pop 1)\n";
                if (it->distIndex != std::string::npos && !retryDist(rngr, sess, it->distIndex))
                    return;
            }
        }
    }
}

// Every complete run of digits in the reply, in order
static std::vector<int> scanIntRuns(const std::string& reply) {
    std::vector<int> idxs;
    std::string num;
    for (const char c : reply) {
        // Cap the run so a garbled reply cannot overflow std::stoi
        if (std::isdigit(static_cast<unsigned char>(c)) && num.size() < 9) {
            num += c;
        } else if (!num.empty()) {
            idxs.push_back(std::stoi(num));
            num.clear();
        }
    }
    if (!num.empty()) idxs.push_back(std::stoi(num));
    return idxs;
}

std::vector<int> VlRandomizer::readUnsatAssumptions(VlSolverSession& sess)
    VL_REQUIRES(sess.m_mutex) {
    sess.os() << "(get-unsat-assumptions)\n";
    std::string reply;
    if (!sess.readSExpr(reply)) return {};
    if (isSolverError(reply)) {
        warnSolverReply(reply);
        return {};
    }
    // The response lists only "__Va<N>" literals; collect each full integer run.
    return scanIntRuns(reply);
}

// Re-solve with named asserts so an unsat core can name the failing constraints
void VlRandomizer::reportUnsatSetup(VlSolverSession& sess,
                                    const std::vector<std::string>& uniqueExprs)
    VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    os << "(set-option :produce-unsat-cores true)\n";
    os << "(set-logic " << flatLogic() << ")\n";
    emitDefines(os);
    emitDeclares(os, false);
    emitAsserts(os, uniqueExprs, true);
    os << "(check-sat)\n";
    if (sess.readStatus() == VlSolverStatus::UNSAT) reportUnsatCore(sess);
}

void VlRandomizer::reportUnsatCore(VlSolverSession& sess) VL_REQUIRES(sess.m_mutex) {
    sess.os() << "(get-unsat-core)\n";
    std::string reply;
    if (!sess.readSExpr(reply)) return;
    if (isSolverError(reply)) {
        warnSolverReply(reply);
        return;
    }
    const std::vector<int> numbers = scanIntRuns(reply);
    if (Verilated::threadContextp()->warnUnsatConstr()) {
        for (const int n : numbers) {
            if (static_cast<size_t>(n) < m_constraints_line.size()) {
                const std::string& constraint_info = m_constraints_line[n];
                // Parse "filename:linenum   source" format, parts optional
                std::string filename;
                int linenum = 0;
                std::string source = constraint_info;
                const size_t colon_pos = constraint_info.find(':');
                if (colon_pos != std::string::npos) {
                    filename = constraint_info.substr(0, colon_pos);
                    const size_t space_pos = constraint_info.find("   ", colon_pos);
                    const size_t num_end
                        = space_pos == std::string::npos ? constraint_info.size() : space_pos;
                    linenum = std::atoi(
                        constraint_info.substr(colon_pos + 1, num_end - colon_pos - 1).c_str());
                    source = space_pos == std::string::npos
                                 ? ""
                                 : constraint_info.substr(space_pos + 3);
                }
                std::string msg = "UNSATCONSTR: Unsatisfied constraint";
                const size_t start = source.find_first_not_of(" \t");
                if (start != std::string::npos) msg += ": '" + source.substr(start) + "'";
                VL_WARN_MT(filename.c_str(), linenum, "", msg.c_str());
            }
        }
    }
}

bool VlRandomizer::applyModel(VlSolverSession& sess) VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    size_t requested = 0;
    std::stringstream getValueStr;
    for (const auto& var : m_vars) {
        if (var.second->dimension() > 0) {
            auto arrVarsp = std::make_shared<const ArrayInfoMap>(m_arr_vars);
            var.second->setArrayInfo(arrVarsp);
            requested += var.second->countMatchingElements(m_arr_vars, var.second->name());
        } else {
            ++requested;
        }
        var.second->emitGetValue(getValueStr);
    }
    if (getValueStr.str() == "") {
        // Mark as m_checkOnly to skip generation of any subsequent solver calls
        m_checkOnly = true;
        return true;
    }
    os << "(get-value (" << getValueStr.str() << "))\n";
    std::string reply;
    if (!sess.readSExpr(reply)) return false;
    if (isSolverError(reply)) {
        warnSolverReply(reply);
        return false;
    }
    std::istringstream is{reply};
    return parseModel(is, requested);
}

bool VlRandomizer::parseModel(std::istream& is, size_t requested) {
    // Quasi-parse S-expression of the form ((x #xVALUE) (y #bVALUE) (z #xVALUE))
    char c = 0;
    is >> c;  // The '(' opening the readSExpr-balanced reply
    // Stage writes; commit only after the whole reply parses so failure keeps prior values
    std::vector<std::tuple<const VlRandomVar*, std::string, std::string>> staged;
    // Every requested term must come back exactly once, whether or not it is written
    std::set<std::string> answered;
    while (true) {
        if (VL_UNCOVERABLE(!(is >> c))) return false;  // Balanced reply breaks at ')' first
        if (c == ')') break;
        if (c != '(') {
            VL_WARN_MT(__FILE__, __LINE__, "randomize",
                       "Internal: Unable to parse solver's response: invalid S-expression");
            return false;
        }
        std::string name;
        std::string idx;
        std::string value;
        std::vector<std::string> indices;
        is >> name;
        indices.clear();
        if (name == "(select") {
            const std::string selectExpr = readUntilBalanced(is);
            name = parseNestedSelect(selectExpr, indices);
        }
        std::getline(is, value, ')');
        const auto it = m_vars.find(name);
        if (it == m_vars.end()) {
            VL_WARN_MT(__FILE__, __LINE__, "randomize",
                       "Internal: Unable to parse solver's response: unknown variable");
            return false;
        }
        const VlRandomVar& varr = *it->second;
        std::string key = name;
        for (const auto& index : indices) key += index;
        if (!answered.insert(key).second) {
            VL_WARN_MT(__FILE__, __LINE__, "randomize",
                       "Internal: Unable to parse solver's response: repeated variable");
            return false;
        }
        if (!varr.randModeIdxNone()) {
            // Static rand vars have their rand_mode in a class-package shared queue,
            // not the per-instance one.
            const VlQueue<CData>* const modep
                = m_staticVars.count(name) ? m_static_randmodep : m_randmodep;
            if (modep && !modep->at(varr.randModeIdx())) continue;
        }
        if (m_disabledVars.count(name)) continue;
        if (!indices.empty()) {
            std::ostringstream oss;
            oss << varr.name();
            for (const auto& hex_index : indices) {
                const size_t start = hex_index.find_first_not_of(" ");
                if (start == std::string::npos || hex_index.substr(start, 2) != "#x") {
                    VL_FATAL_MT(__FILE__, __LINE__, "randomize",
                                "hex_index contains invalid format");
                    continue;
                }
                std::string trimmed_hex = hex_index.substr(start + 2);
                if (!validSMTNum(hex_index)) {
                    VL_WARN_MT(__FILE__, __LINE__, "randomize",
                               "Internal: Unable to parse solver's response: invalid array index");
                    return false;
                }

                if (trimmed_hex.size() <= 8) {  // Small numbers: <= 32 bits
                    // Convert to decimal and output directly
                    oss << "[" << std::to_string(std::stoll(trimmed_hex, nullptr, 16)) << "]";
                } else {  // Large numbers: > 32 bits
                    // Trim leading zeros and handle empty case
                    trimmed_hex.erase(0, trimmed_hex.find_first_not_of('0'));
                    oss << "[" << (trimmed_hex.empty() ? "0" : trimmed_hex) << "]";
                }
            }
            const std::string indexed_name = oss.str();

            const auto iti = std::find_if(m_arr_vars.begin(), m_arr_vars.end(),
                                          [&indexed_name](const auto& entry) {
                                              return entry.second->m_name == indexed_name;
                                          });
            if (iti != m_arr_vars.end()) {
                std::ostringstream ss;
                ss << "#x" << std::hex << std::setw(8) << std::setfill('0')
                   << iti->second->m_index;
                idx = ss.str();
            } else {
                VL_FATAL_MT(__FILE__, __LINE__, "randomize",
                            "indexed_name not found in m_arr_vars");
            }
        }
        // Reject before any commit, so a bad value later in the reply cannot
        // leave earlier ones written
        if (!validSMTNum(value)) {
            VL_WARN_MT(__FILE__, __LINE__, "randomize",
                       "Internal: Unable to parse solver's response: invalid value");
            return false;
        }
        staged.emplace_back(&varr, idx, value);
    }
    if (answered.size() != requested) {
        VL_WARN_MT(__FILE__, __LINE__, "randomize",
                   "Internal: Unable to parse solver's response: incomplete model");
        return false;
    }
    for (const auto& entry : staged)
        std::get<0>(entry)->set(std::get<1>(entry), std::get<2>(entry));
    return true;
}

void VlRandomizer::hard(std::string constraint, std::initializer_list<const char*> varNames,
                        const char* filename, uint32_t linenum, const char* source) {
    m_constraints.emplace_back(std::move(constraint));
    // Stored for every constraint: a randomize() with clause registers its constraints
    // before markRandc() marks its randc variables, so whether the names are needed isn't
    // known yet here
    m_constraintVarNames.insert(m_constraintVarNames.end(), varNames.begin(), varNames.end());
    m_constraintVarEnds.push_back(m_constraintVarNames.size());
    // Format constraint location: "filename:linenum   source"
    if (filename[0] != '\0' || source[0] != '\0') {
        std::string line;
        if (filename[0] != '\0') {
            line = std::string(filename) + ":" + std::to_string(linenum);
            if (source[0] != '\0') line += "   " + std::string(source);
        } else {
            line = source;
        }
        m_constraints_line.emplace_back(std::move(line));
    }
}

void VlRandomizer::soft(std::string constraint, std::initializer_list<const char*> variables,
                        const char* /*filename*/, uint32_t /*linenum*/, const char* /*source*/) {
    for (const char* name : variables) m_softVariables.append(name).push_back('\0');
    m_softConstraints.push_back(
        {std::move(constraint), m_softVariableBegin, m_softVariables.size(), {}});
    m_softVariableBegin = m_softVariables.size();
}

void VlRandomizer::applySoftDisables() {
    // Registration of an inline variable or object path can follow its disable directive.
    // Earlier erasures shift every later cutoff by the total number removed so far.
    const size_t originalSize = m_softConstraints.size();
    for (const SoftDisable& disable : m_softDisables) {
        discardSoftPrefix(disable, disable.end - (originalSize - m_softConstraints.size()));
    }
    m_softDisables.clear();
}

// A row operand can refer to a different variable on each solve. Preserve its SMT
// coordinates so a disable directive can select the same row before it is allocated.
std::string VlRandomizer::rowOperand(const std::string& root,
                                     std::initializer_list<std::string> coordinates,
                                     bool extentOnly) {
    std::string name = root;
    for (const std::string& index : coordinates) {
        name += '.';
        if (index.compare(0, 2, "#x") == 0) {
            name += index.substr(2);  // Same spelling as a native 32-bit subscript
        } else {
            name += "[" + std::to_string(index.size()) + ":" + index + "]";
        }
    }
    if (extentOnly) name += ".size()";
    m_rowOperands.emplace(name, RowOperand{root, coordinates, extentOnly});
    return name;
}

std::string VlRandomizer::rowOverlap(const RowOperand& disabled, const RowOperand& referenced) {
    if (disabled.extentOnly
        && (!referenced.extentOnly
            || disabled.coordinates.size() != referenced.coordinates.size())) {
        return {};
    }
    if (disabled.root != referenced.root
        || disabled.coordinates.size() > referenced.coordinates.size())
        return {};
    std::string condition = "#b1";
    for (size_t i = 0; i < disabled.coordinates.size(); ++i) {
        const std::string& lhs = disabled.coordinates[i];
        const std::string& rhs = referenced.coordinates[i];
        if (lhs == rhs) continue;
        const std::string equal = "(__Vbv (= " + lhs + " " + rhs + "))";
        condition = condition == "#b1" ? equal : "(bvand " + condition + " " + equal + ")";
    }
    return condition;
}

void VlRandomizer::discardSoftPrefix(const SoftDisable& disable, size_t end) {
    // IEEE 1800-2023 18.5.13: discard earlier soft constraints that reference this variable.
    const auto target = m_vars.find(disable.name);
    const VlRandomVar* const targetp = target != m_vars.end() ? target->second.get() : nullptr;
    const auto matches = [&](const std::string& name) {
        if (name == disable.name || (!disable.sizeName.empty() && name == disable.sizeName)) {
            return true;
        }
        if (name.size() > disable.name.size() && name[disable.name.size()] == '.'
            && name.compare(0, disable.name.size(), disable.name) == 0) {
            return true;
        }
        if (!m_objectFields.count(name) && !m_objectFields.count(disable.name)) return false;
        const auto candidate = m_vars.find(name);
        if (candidate == m_vars.end()) return false;
        const VlRandomVar& field = *candidate->second;
        if (disable.storagep) {
            return field.storagep() == disable.storagep && field.width() == disable.width
                   && field.dimension() == disable.dimension;
        }
        return targetp && field.storagep() == targetp->storagep()
               && field.width() == targetp->width() && field.dimension() == targetp->dimension();
    };
    const auto references = [&](const SoftConstraint& soft) {
        if (soft.kind == SoftKind::DIST) return false;
        if (soft.firstVariable != std::string::npos) {
            for (size_t pos = soft.firstVariable; pos < soft.endVariable;) {
                const std::string name{m_softVariables.data() + pos};
                if (matches(name)) return true;
                pos += name.size() + 1;
            }
            return false;
        }
        // Older generated callers provide only the SMT term.
        VarLevels levels;
        legacyVarLevels(soft.term, 0, levels, false);
        for (const auto& names : levels) {
            if (std::any_of(names.begin(), names.end(), matches)) return true;
        }
        return false;
    };
    const auto stop = m_softConstraints.begin() + end;
    const auto disabled = m_rowOperands.find(disable.name);
    if (disabled != m_rowOperands.end()) {
        for (auto it = m_softConstraints.begin(); it != stop; ++it) {
            if (it->kind != SoftKind::SOURCE || it->firstVariable == std::string::npos) continue;
            for (size_t pos = it->firstVariable; pos < it->endVariable;) {
                const std::string name{m_softVariables.data() + pos};
                pos += name.size() + 1;
                const auto ref = m_rowOperands.find(name);
                if (ref == m_rowOperands.end() || matches(name)) continue;
                const std::string overlap = rowOverlap(disabled->second, ref->second);
                if (overlap.empty()) continue;
                // When the indices agree the preference is vacuous and supplies no reason
                // to change a prior extent. Other rows retain the original preference.
                it->activeTerm = "(bvand (bvnot " + overlap + ") "
                                 + (it->activeTerm.empty() ? it->term : it->activeTerm) + ")";
                it->term = "(bvor " + overlap + " " + it->term + ")";
            }
        }
    }
    m_softConstraints.erase(std::remove_if(m_softConstraints.begin(), stop, references), stop);
}

void VlRandomizer::recordObjectFields(const std::string& name) {
    const auto record = [this](const std::string& fieldName, const VlRandomVar& var) {
        if (!m_objectFields.insert(fieldName).second) return;
        const auto entry = m_objectFieldNames.emplace(var.storagep(), fieldName);
        // Several slots may hold the same object. Every reference names the same value.
        if (!entry.second && m_vars.at(entry.first->second)->width() == var.width()
            && m_vars.at(entry.first->second)->dimension() == var.dimension()) {
            hardDomain("(__Vbv (= " + entry.first->second + " " + fieldName + "))",
                       {entry.first->second.c_str(), fieldName.c_str()});
        }
    };
    const auto found = m_vars.find(name);
    if (found != m_vars.end()) {
        record(found->first, *found->second);
    } else {
        // Unpacked structures register their member names separately.
        const std::string prefix = name + ".";
        for (auto it = m_vars.lower_bound(prefix);
             it != m_vars.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it) {
            record(it->first, *it->second);
        }
    }
}

// A changed row requires at least one active sizing rule. A discarded soft contributes
// no support, and a disabled soft has already disappeared from m_softConstraints.
void VlRandomizer::appendSizeFallbacks(std::vector<std::string>& terms) const {
    const bool haveRows = m_priorRowSizes && !m_priorRowSizes->empty();
    if (!haveRows && m_scopeSizes.empty()) return;
    std::map<size_t, const std::string*> softTerms;
    for (const auto& soft : m_softConstraints) {
        if (soft.endVariable > soft.firstVariable)
            softTerms.emplace(soft.firstVariable,
                              soft.activeTerm.empty() ? &soft.term : &soft.activeTerm);
    }
    const auto append = [&](const SizeActivation& row, IData prior) {
        std::string alternatives;
        for (const auto& use : row.uses) {
            std::string guard = "(= #b1 " + use.second + ")";
            if (use.first != std::string::npos) {
                const auto it = softTerms.find(use.first);
                if (it == softTerms.end()) continue;
                guard = "(and " + guard + " (= #b1 " + *it->second + "))";
            }
            alternatives += " " + guard;
        }
        std::string allowed = "(= " + row.term + " (_ bv" + std::to_string(prior) + " 32))";
        if (!alternatives.empty()) allowed = "(or " + allowed + alternatives + ")";
        terms.push_back("(__Vbv " + allowed + ")");
    };
    for (const auto& entry : m_scopeSizes) {
        if (!entry.second.activation.term.empty())
            append(entry.second.activation, entry.second.prior);
    }
    if (!haveRows) return;
    for (const auto& entry : m_rowActivation) {
        const SizeActivation& row = entry.second;
        const auto size = m_rowSizes.find(row.term);
        if (row.required || (size != m_rowSizes.end() && size->second->required)) continue;
        const auto prior = m_priorRowSizes->find(entry.first);
        if (prior == m_priorRowSizes->end()) continue;
        append(row, prior->second);
    }
}

void VlRandomizer::clearConstraints() {
    m_quantifiedSize = false;
    m_membershipPredicates.clear();
    m_shapeSymbols.clear();
    m_shapeBindings.clear();
    for (const auto& name : m_objectFields) {
        const auto it = m_vars.find(name);
        if (it != m_vars.end()) {
            if (it->second->dimension()) clear_arr_table(name);
            m_vars.erase(it);
        }
        m_disabledVars.erase(name);
        m_varDomains.erase(name);
        m_randcMembers.erase(name);
    }
    m_objectFields.clear();
    m_objectFieldNames.clear();
    for (const auto& entry : m_rowSizes) m_vars.erase(entry.first);
    m_rowSizes.clear();
    m_rowNames.clear();
    m_rowActivation.clear();
    m_scopeSizes.clear();
    m_constraints.clear();
    m_constraintVarNames.clear();
    m_constraintVarEnds.clear();
    m_constraints_line.clear();
    m_solveBefore.clear();
    m_functionDefs.clear();
    m_legacyFunctionArgs.clear();
    m_hardOrder.clear();
    m_reads.clear();
    m_orderNames.clear();
    m_legacyHard.clear();
    m_softDisables.clear();
    m_rowOperands.clear();
    m_softConstraints.clear();
    m_distItems.clear();
    m_distChoices.clear();
    m_softVariables.clear();
    m_softVariableBegin = 0;
    m_uniqueArrays.clear();  // Re-registered by constraint setup
    // Keep m_vars for class member randomization
}

void VlRandomizer::clearAll() {
    clearConstraints();
    m_varDomains.clear();
    m_vars.clear();
    m_randcMembers.clear();
    m_randcUsedValues.clear();
    m_randcConstraintHash = 0;
}

void VlRandomizer::markRandc(const std::string& name) { m_randcMembers.emplace(name, nullptr); }

void VlRandomizer::markRandc(const std::string& name, std::set<std::string>& history) {
    m_randcMembers[name] = &history;
}

// Keep the function boundary visible after compiler inlining. A definition denotes the
// return value, while its actual arguments determine the implicit ordering (18.5.11).
std::string VlRandomizer::functionTerm(const std::string& result, unsigned width) {
    const std::string name = "__Vfunc_" + std::to_string(m_functionDefs.size());
    m_functionDefs.push_back("(define-fun " + name + " () (_ BitVec " + std::to_string(width)
                             + ") " + result + ")\n");
    return name;
}

std::string VlRandomizer::functionTerm(const std::string& result, unsigned width,
                                       std::initializer_list<std::string> inputs) {
    const std::string name = functionTerm(result, width);
    m_legacyFunctionArgs.emplace(name, inputs);
    return name;
}

// Older callers passed only SMT strings, including for the actual arguments of a call.
// Generated constraints now supply the resolved names and priorities directly.
void VlRandomizer::legacyVarLevels(const std::string& term, size_t depth, VarLevels& levelsr,
                                   bool activeOnly) const {
    const char* const delimiters = "() \t\n\r";
    for (size_t i = term.find_first_not_of(delimiters); i != std::string::npos;) {
        const size_t end = term.find_first_of(delimiters, i);
        const std::string token = term.substr(i, end - i);
        const size_t prev = i ? term.find_last_not_of(" \t\n\r", i - 1) : std::string::npos;
        const auto call = m_legacyFunctionArgs.find(token);
        if (prev != std::string::npos && term[prev] == '(') {
            // An operator (e.g. bvand) can also be an SV variable name. Indexed
            // operators and bit-vector literals group their parameters under "_".
            if (token == "_") {
                const size_t close = term.find(')', end);
                if (close == std::string::npos) break;
                i = term.find_first_not_of(delimiters, close + 1);
                continue;
            }
        } else if (call != m_legacyFunctionArgs.end()) {
            for (const auto& arg : call->second) {
                legacyVarLevels(arg, depth + 1, levelsr, activeOnly);
            }
        } else {
            const auto var = m_vars.find(token);
            if (!activeOnly || (var != m_vars.end() && !isFrozenVar(token, *var->second))) {
                if (levelsr.size() <= depth) levelsr.resize(depth + 1);
                levelsr[depth].insert(token);
            }
        }
        if (end == std::string::npos) break;
        i = term.find_first_not_of(delimiters, end);
    }
}

VlRandomizer::OrderRange VlRandomizer::takeOrder(OrderNames names) {
    const size_t begin = m_reads.size();
    for (const auto& read : names) m_reads.emplace_back(read.first, read.second);
    for (auto& read : m_orderNames) m_reads.push_back(std::move(read));
    m_orderNames.clear();
    return {begin, m_reads.size()};
}

size_t VlRandomizer::functionLayers(const UniqueReads& extra,
                                    std::vector<std::vector<std::string>>& layersr,
                                    std::map<std::string, size_t>& activePhaser) const {
    if (m_functionDefs.empty()) return 0;
    std::map<std::string, VarLevels> reads;
    std::map<std::string, std::set<std::string>> predecessors;
    std::set<std::string> inputs;
    const auto add = [&](VarLevels& levels, size_t depth, const std::string& name) {
        const auto var = m_vars.find(name);
        if (var == m_vars.end() || isFrozenVar(name, *var->second)) return;
        if (levels.size() <= depth) levels.resize(depth + 1);
        levels[depth].insert(name);
    };
    const auto copy = [&](VarLevels& to, OrderRange range) {
        for (size_t j = range.begin; j < range.end; ++j)
            add(to, m_reads[j].first, m_reads[j].second);
    };
    size_t begin = 0;
    for (size_t i = 0; i < m_constraints.size(); ++i) {
        const std::string& term = m_constraints[i];
        VarLevels& to = reads[term];
        if (i < m_hardOrder.size() && m_hardOrder[i].begin != std::string::npos) {
            copy(to, m_hardOrder[i]);
        } else if (m_legacyHard.count(i) || !m_legacyFunctionArgs.empty()) {
            legacyVarLevels(term, 0, to);
        } else {
            for (size_t j = begin; j < m_constraintVarEnds[i]; ++j)
                add(to, 0, m_constraintVarNames[j]);
        }
        begin = m_constraintVarEnds[i];
    }
    for (const SoftConstraint& soft : m_softConstraints) {
        VarLevels& to = reads[soft.term];
        if (soft.order.begin != std::string::npos) {
            copy(to, soft.order);
        } else if (soft.firstVariable == std::string::npos || !m_legacyFunctionArgs.empty()) {
            legacyVarLevels(soft.term, 0, to);
        } else {
            for (size_t pos = soft.firstVariable; pos < soft.endVariable;) {
                const std::string name{m_softVariables.data() + pos};
                add(to, 0, name);
                pos += name.size() + 1;
            }
        }
    }
    for (const auto& entry : extra) {
        for (const std::string* namep : entry.second) add(reads[entry.first], 0, *namep);
    }
    for (const auto& entry : reads) {
        const VarLevels& levels = entry.second;
        for (size_t d = 1; d < levels.size(); ++d) {
            for (const auto& arg : levels[d]) {
                inputs.insert(arg);
                predecessors.emplace(arg, std::set<std::string>{});
                for (size_t outer = 0; outer < d; ++outer) {
                    for (const auto& result : levels[outer]) {
                        // Both occurrences can use the same draw when only calls consume it.
                        // A direct result depending on itself is still a cycle.
                        if (outer && result == arg) continue;
                        predecessors[result].insert(arg);
                    }
                }
            }
        }
    }
    std::map<std::string, size_t> phase;
    while (!inputs.empty()) {
        std::vector<std::string> ready;
        for (const auto& input : inputs) {
            const auto& deps = predecessors.at(input);
            if (std::all_of(deps.begin(), deps.end(),
                            [&](const std::string& dep) { return phase.count(dep); })) {
                ready.push_back(input);
            }
        }
        if (ready.empty()) {
            VL_FATAL_MT("", 0, "randomize",
                        "Circular dependency in constraint function arguments");
            return 0;
        }
        for (const auto& name : ready) {
            inputs.erase(name);
            phase[name] = layersr.size();
        }
        layersr.push_back(std::move(ready));
    }
    // Only constraints involving the current or earlier variables are eligible.
    // A call itself becomes available in the phase after its last argument.
    for (const auto& entry : reads) {
        size_t first = 0;
        for (size_t d = 0; d < entry.second.size(); ++d) {
            for (const auto& name : entry.second[d]) {
                const auto it = phase.find(name);
                const size_t available
                    = it == phase.end() ? layersr.size() : it->second + (d != 0);
                first = std::max(first, available);
            }
        }
        activePhaser[entry.first] = first;
    }
    return layersr.size();
}

void VlRandomizer::solveBefore(const std::string& beforeName, const std::string& afterName) {
    m_solveBefore.emplace_back(beforeName, afterName);
}

bool VlRandomizer::buildSolveLayers(std::vector<std::vector<std::string>>& layersr) {
    std::map<std::string, std::set<std::string>> graph;
    std::map<std::string, int> inDegree;
    std::set<std::string> solveBeforeVars;

    for (const auto& pair : m_solveBefore) {
        const std::string& before = pair.first;
        const std::string& after = pair.second;
        // Only consider variables that are actually registered
        if (m_vars.find(before) == m_vars.end() || m_vars.find(after) == m_vars.end()) continue;
        graph[before].insert(after);
        solveBeforeVars.insert(before);
        solveBeforeVars.insert(after);
        if (inDegree.find(before) == inDegree.end()) inDegree[before] = 0;
        if (inDegree.find(after) == inDegree.end()) inDegree[after] = 0;
    }

    // "solve x before y": edge x -> y, in-degree of y increases
    for (const auto& entry : graph) {
        for (const auto& to : entry.second) { inDegree[to]++; }
    }

    std::set<std::string> remaining = solveBeforeVars;
    while (!remaining.empty()) {
        std::vector<std::string> currentLayer;
        for (const auto& var : remaining) {
            if (inDegree[var] == 0) currentLayer.push_back(var);
        }
        if (currentLayer.empty()) {
            VL_WARN_MT("", 0, "randomize", "Circular dependency in solve-before constraints");
            return false;
        }
        std::sort(currentLayer.begin(), currentLayer.end());
        for (const auto& var : currentLayer) {
            remaining.erase(var);
            if (graph.count(var)) {
                for (const auto& to : graph[var]) { inDegree[to]--; }
            }
        }
        layersr.push_back(std::move(currentLayer));
    }
    return true;
}

const char* VlRandomizer::phasedLogic() const {
    for (const auto& var : m_vars) {
        if (var.second->dimension() == 0) continue;
        if (!var.second->hasMatchingElements(m_arr_vars, var.second->name())) return "ALL";
    }
    return flatLogic();
}

bool VlRandomizer::nextPhased(VlRNG& rngr, VlSolverSession& sess,
                              const std::vector<std::string>& uniqueExprs,
                              const UniqueReads& extraOrder) VL_REQUIRES(sess.m_mutex) {
    // Solve layer by layer with ALL constraints, pinning earlier layers
    std::vector<std::vector<std::string>> layers;
    std::map<std::string, size_t> activePhase;
    const size_t functionPhases = functionLayers(extraOrder, layers, activePhase);
    if (!buildSolveLayers(layers)) return false;
    if (functionPhases && layers.size() == functionPhases) layers.emplace_back();

    // No layers means no solve_before pair survived
    if (layers.empty()) return nextFlat(rngr, sess, uniqueExprs);

    VlSolverTxn txn{sess};
    if (!txn.ok()) return false;
    // Retry once with independently selected randc cycles, as nextFlat does.
    bool exhausted = false;
    if (solvePhases(rngr, sess, layers, uniqueExprs, exhausted, functionPhases, activePhase,
                    nullptr)) {
        return true;
    }
    if (!exhausted) return false;
    sess.os() << "(reset)\n";
    std::set<std::string> restarted;
    return solvePhases(rngr, sess, layers, uniqueExprs, exhausted, functionPhases, activePhase,
                       &restarted);
}

bool VlRandomizer::solvePhases(VlRNG& rngr, VlSolverSession& sess,
                               const std::vector<std::vector<std::string>>& layers,
                               const std::vector<std::string>& uniqueExprs, bool& exhaustedr,
                               size_t functionPhases,
                               const std::map<std::string, size_t>& activePhase,
                               std::set<std::string>* restartp) VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    std::map<std::string, std::string> solvedValues;  // varName -> SMT value literal
    const char* const logicp = phasedLogic();

    for (size_t phase = 0; phase < layers.size(); phase++) {
        const bool isFinalPhase = (phase == layers.size() - 1);

        os << "(set-option :produce-models true)\n";
        if (solverSamples()) emitSolverSeed(os, rngr);
        os << "(set-logic " << logicp << ")\n";
        emitDefines(os);
        emitDeclares(os, false);

        for (const auto& entry : solvedValues) {
            os << "(assert (= " << entry.first << " " << entry.second << "))\n";
        }
        std::set<std::string> omit;
        if (phase < functionPhases) {
            for (const auto& entry : activePhase) {
                if (entry.second > phase) omit.insert(entry.first);
            }
        }
        const auto* const omitp = omit.empty() ? nullptr : &omit;
        emitAsserts(os, uniqueExprs, false, omitp);

        // Randc: exclude previously used values
        if (!emitRandcExclusions(sess, restartp)) return false;

        // Soft constraints participate in every phase, priority-ordered.
        relaxSoftConstraints(rngr, sess, omitp, isFinalPhase ? nullptr : &layers[phase],
                             &solvedValues);

        // Initial check-sat WITHOUT diversity (guaranteed sat if constraints are consistent)
        os << "(check-sat)\n";
        const VlSolverStatus status = sess.readStatus();
        if (status != VlSolverStatus::SAT) {
            // Only exhausted randc values are worth a retry; a lost solver is not
            if (status == VlSolverStatus::UNSAT) exhaustedr = hasRandcHistory();
            return false;
        }

        if (isFinalPhase) {
            if (!applyModel(sess)) return false;
            if (!solverSamples()) solveDiversityXor(rngr, sess);
            // Record solved randc values for future exclusion
            recordRandcValues(restartp);
        } else {
            if (!solvePhaseValues(sess, rngr, layers[phase], solvedValues)) return false;
            os << "(reset)\n";
        }
    }

    return true;
}

// Intermediate phase: extract this layer's values, then optionally try one diversity round
bool VlRandomizer::solvePhaseValues(VlSolverSession& sess, VlRNG& rngr,
                                    const std::vector<std::string>& layerVars,
                                    std::map<std::string, std::string>& solvedValuesr)
    VL_REQUIRES(sess.m_mutex) {
    std::iostream& os = sess.os();
    const auto emitGetValueCmd = [&]() {
        os << "(get-value (";
        for (const auto& varName : layerVars) {
            const auto it = m_vars.find(varName);
            if (it->second->dimension() > 0) {
                auto arrVarsp = std::make_shared<const ArrayInfoMap>(m_arr_vars);
                it->second->setArrayInfo(arrVarsp);
                // Enumerable arrays: query each element for a QF_ABV-safe pin.
                if (it->second->hasMatchingElements(m_arr_vars, it->second->name())) {
                    it->second->emitGetValue(os);
                    continue;
                }
            }
            os << varName << " ";
        }
        os << "))\n";
    };
    // Get baseline values (deterministic, always valid)
    emitGetValueCmd();
    if (!readPhaseValues(sess, solvedValuesr)) return false;
    if (solverSamples()) return true;

    // Try diversity: add random constraint, re-check. If sat, get
    // updated (more diverse) values. If unsat, keep baseline values.
    // Scoped to this layer's own vars -- see randomConstraint's comment.
    os << "(assert ";
    randomConstraint(os, rngr, _VL_SOLVER_HASH_LEN, &layerVars);
    os << ")\n";
    os << "(check-sat)\n";
    const VlSolverStatus status = sess.readStatus();
    if (status == VlSolverStatus::SAT) {
        emitGetValueCmd();
        (void)readPhaseValues(sess, solvedValuesr);
    } else if (status == VlSolverStatus::FAIL) {
        // Only the diversity commands can be unanswered, and the next phase starts with a
        // (reset), so get back in step here and keep the baseline values
        sess.resync();
    }
    return true;
}

bool VlRandomizer::readPhaseValues(VlSolverSession& sess,
                                   std::map<std::string, std::string>& solvedValuesr)
    VL_REQUIRES(sess.m_mutex) {
    std::string reply;
    if (!sess.readSExpr(reply)) return false;
    if (isSolverError(reply)) {
        warnSolverReply(reply);
        return false;
    }
    std::istringstream is{reply};
    return parsePhaseValues(is, solvedValuesr);
}

bool VlRandomizer::parsePhaseValues(std::istream& is,
                                    std::map<std::string, std::string>& solvedValuesr) {
    // Parse ((name value) ...): one paren-depth counter drives every match.
    char c = 0;
    is >> c;  // outer '('
    if (c != '(') return false;
    int depth = 1;
    std::string tokens[2];
    std::string cur;
    int fields = 0;
    const auto flush = [&]() {
        if (cur.empty()) return;
        if (fields < 2) tokens[fields] = cur;
        ++fields;
        cur.clear();
    };
    while (depth > 0 && is.get(c)) {
        if (c == '(') {
            ++depth;
            if (depth >= 3) cur += c;
        } else if (c == ')') {
            --depth;
            if (depth >= 2) {
                cur += c;
            } else if (depth == 1) {
                flush();
                if (fields == 2) solvedValuesr[tokens[0]] = tokens[1];
                fields = 0;
            }
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (depth >= 3) {
                cur += c;
            } else {
                flush();
            }
        } else {
            cur += c;
        }
    }
    return true;
}

#ifdef VL_DEBUG
void VlRandomizer::dump() const {
    for (const auto& var : m_vars) {
        VL_PRINTF("Variable (%d): %s\n", var.second->width(), var.second->name().c_str());
    }
    for (const std::string& c : m_constraints) VL_PRINTF("Constraint: %s\n", c.c_str());
}
#endif
