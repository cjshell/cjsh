/*
  signal_handler.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "signal_handler.h"

#include <fcntl.h>
#include <poll.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "error_out.h"
#include "exec.h"
#include "interpreter_error.h"
#include "isocline.h"
#include "job_control.h"
#include "numeric_utils.h"
#include "pipeline_status_utils.h"
#include "read_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "trap_command.h"

// separate asynchronous signal receipt from shell work at execution safe points.
// foreground waiters can dispatch traps without surrendering child wait statuses;
// shutdown coordination stays live until cjsh.cpp has released shell resources.

// restore the caller's exact mask on scope exit, including signals that were
// already blocked. a failed block operation must not trigger a later restoration.
SignalMask::SignalMask(int signum) : active(false) {
    sigset_t mask{};
    sigemptyset(&mask);
    sigaddset(&mask, signum);
    if (sigprocmask(SIG_BLOCK, &mask, &old_mask) == 0) {
        active = true;
    }
}

SignalMask::SignalMask(const std::vector<int>& signals) : active(false) {
    if (signals.empty()) {
        return;
    }
    sigset_t mask{};
    sigemptyset(&mask);
    for (int sig : signals) {
        sigaddset(&mask, sig);
    }
    if (sigprocmask(SIG_BLOCK, &mask, &old_mask) == 0) {
        active = true;
    }
}

SignalMask::~SignalMask() {
    if (active) {
        (void)sigprocmask(SIG_SETMASK, &old_mask, nullptr);
    }
}

std::atomic<SignalHandler*> SignalHandler::s_instance(nullptr);

SignalHandler* SignalHandler::instance() {
    return s_instance.load(std::memory_order_acquire);
}

// these flags coalesce receipt rather than counting deliveries. direct flags also
// keep work visible when a consumer clears the shared pending hint but leaves a
// specific action, such as child reaping, for its owning waiter.
namespace {
volatile sig_atomic_t substitution_owner = 0;

bool reset_stop_signal(int signum) {
    if (signum != SIGTSTP && signum != SIGTTIN && signum != SIGTTOU) {
        return false;
    }
    const auto* jobs = config::dialect_profile(config::session_dialect()).jobs;
    return jobs && jobs->reset_stop_signals;
}

bool uses_posix_signal_defaults() {
    return config::dialect_policy(config::session_dialect()).execution.posix_signal_defaults;
}
}  // namespace

volatile sig_atomic_t SignalHandler::s_substitution_pid = 0;

volatile sig_atomic_t SignalHandler::s_sigint_received = 0;
volatile sig_atomic_t SignalHandler::s_startup_interrupt_received = 0;
volatile sig_atomic_t SignalHandler::s_sigchld_received = 0;
volatile sig_atomic_t SignalHandler::s_sigchld_trap = 0;
volatile sig_atomic_t SignalHandler::s_sighup_received = 0;
volatile sig_atomic_t SignalHandler::s_sigterm_received = 0;
volatile sig_atomic_t SignalHandler::s_sigquit_received = 0;
volatile sig_atomic_t SignalHandler::s_sigtstp_received = 0;
volatile sig_atomic_t SignalHandler::s_sigusr1_received = 0;
volatile sig_atomic_t SignalHandler::s_sigusr2_received = 0;
volatile sig_atomic_t SignalHandler::s_sigabrt_received = 0;
volatile sig_atomic_t SignalHandler::s_sigalrm_received = 0;
volatile sig_atomic_t SignalHandler::s_sigwinch_received = 0;
volatile sig_atomic_t SignalHandler::s_sigpipe_received = 0;
volatile sig_atomic_t SignalHandler::s_sigttin_received = 0;
volatile sig_atomic_t SignalHandler::s_sigttou_received = 0;
volatile sig_atomic_t SignalHandler::s_sigcont_received = 0;

std::atomic<bool> SignalHandler::s_signal_pending(false);
pid_t SignalHandler::s_main_pid = 0;
pid_t SignalHandler::s_handler_pid = 0;
volatile sig_atomic_t SignalHandler::s_termination_signal = 0;
volatile sig_atomic_t SignalHandler::s_shutting_down = 0;
bool SignalHandler::s_executing_trap = false;
std::atomic<int> SignalHandler::s_foreground_waits{0};
// The trapped signals that arrived while the shell waited for a foreground command.
// Only normal execution on the main thread reads and writes this list.
static std::vector<int> g_deferred_traps;
// The signals whose trap actions run now. The last entry is the inner action.
static std::vector<int> g_running_traps;
static int g_trap_holds = 0;
std::unordered_map<int, struct sigaction> SignalHandler::s_inherited_actions;
volatile sig_atomic_t SignalHandler::s_observed_signals[NSIG] = {};
volatile sig_atomic_t SignalHandler::s_other_received[NSIG] = {};
std::unordered_map<int, SignalState> SignalHandler::s_signal_states;
bool SignalHandler::s_child_policy_cache_valid = false;
std::array<bool, NSIG> SignalHandler::s_child_ignored_cache = {};
std::array<bool, NSIG> SignalHandler::s_signal_modified = {};
#if defined(__APPLE__) || defined(__linux__)
sigset_t SignalHandler::s_child_default_signals{};
#endif

// share platform-supported names and capabilities with trap and job builtins.
// pseudo-traps are added separately; they are not operating-system signals.
const std::vector<SignalInfo>& SignalHandler::signal_table() {
    static const std::vector<SignalInfo> kSignalTable = {
#ifdef SIGHUP
        {SIGHUP, "SIGHUP", "Terminal hung up", true},
#endif
#ifdef SIGINT
        {SIGINT, "SIGINT", "Interrupt (Ctrl+C)", true},
#endif
#ifdef SIGQUIT
        {SIGQUIT, "SIGQUIT", "Quit with core dump (Ctrl+\\)", true},
#endif
#ifdef SIGILL
        {SIGILL, "SIGILL", "Illegal instruction", true},
#endif
#ifdef SIGTRAP
        {SIGTRAP, "SIGTRAP", "Trace/breakpoint trap", true},
#endif
#ifdef SIGABRT
        {SIGABRT, "SIGABRT", "Abort", true},
#endif
#ifdef SIGBUS
        {SIGBUS, "SIGBUS", "Bus error (misaligned address)", true},
#endif
#ifdef SIGFPE
        {SIGFPE, "SIGFPE", "Floating point exception", true},
#endif
#ifdef SIGKILL
        {SIGKILL, "SIGKILL", "Kill (cannot be caught or ignored)", false},
#endif
#ifdef SIGUSR1
        {SIGUSR1, "SIGUSR1", "User-defined signal 1", true},
#endif
#ifdef SIGUSR2
        {SIGUSR2, "SIGUSR2", "User-defined signal 2", true},
#endif
#ifdef SIGSEGV
        {SIGSEGV, "SIGSEGV", "Segmentation violation", true},
#endif
#ifdef SIGPIPE
        {SIGPIPE, "SIGPIPE", "Broken pipe", true},
#endif
#ifdef SIGALRM
        {SIGALRM, "SIGALRM", "Alarm clock", true},
#endif
#ifdef SIGTERM
        {SIGTERM, "SIGTERM", "Termination", true},
#endif
#ifdef SIGCHLD
        {SIGCHLD, "SIGCHLD", "Child status changed", true},
#endif
#ifdef SIGCONT
        {SIGCONT, "SIGCONT", "Continue executing if stopped", true},
#endif
#ifdef SIGSTOP
        {SIGSTOP, "SIGSTOP", "Stop executing (cannot be caught or ignored)", false},
#endif
#ifdef SIGTSTP
        {SIGTSTP, "SIGTSTP", "Terminal stop (Ctrl+Z)", true},
#endif
#ifdef SIGTTIN
        {SIGTTIN, "SIGTTIN", "Background process trying to read from TTY", true},
#endif
#ifdef SIGTTOU
        {SIGTTOU, "SIGTTOU", "Background process trying to write to TTY", true},
#endif
#ifdef SIGURG
        {SIGURG, "SIGURG", "Urgent condition on socket", true},
#endif
#ifdef SIGXCPU
        {SIGXCPU, "SIGXCPU", "CPU time limit exceeded", true},
#endif
#ifdef SIGXFSZ
        {SIGXFSZ, "SIGXFSZ", "File size limit exceeded", true},
#endif
#ifdef SIGVTALRM
        {SIGVTALRM, "SIGVTALRM", "Virtual timer expired", true},
#endif
#ifdef SIGPROF
        {SIGPROF, "SIGPROF", "Profiling timer expired", true},
#endif
#ifdef SIGWINCH
        {SIGWINCH, "SIGWINCH", "Window size change", true},
#endif
#ifdef SIGIO
        {SIGIO, "SIGIO", "I/O now possible", true},
#endif
#ifdef SIGPWR
        {SIGPWR, "SIGPWR", "Power failure restart", true},
#endif
#ifdef SIGSYS
        {SIGSYS, "SIGSYS", "Bad system call", true},
#endif
#ifdef SIGINFO
        {SIGINFO, "SIGINFO", "Information request", true},
#endif
#ifdef SIGEMT
        {SIGEMT, "SIGEMT", "Emulator trap", true},
#endif
#ifdef SIGSTKFLT
        {SIGSTKFLT, "SIGSTKFLT", "Stack fault", true},
#endif
    };

    return kSignalTable;
}

const std::vector<SignalInfo>& SignalHandler::available_signals() {
    return signal_table();
}

SignalHandler::SignalHandler() {
    // children can receive signals before exec resets their handlers. record
    // the owning shell now, before any fork, so those signals keep child defaults.
    s_main_pid = getpid();
    s_handler_pid = s_main_pid;
    s_startup_interrupt_received = 0;
    s_inherited_actions.clear();
    s_signal_states.clear();
    s_signal_modified.fill(false);
    invalidate_child_policy_cache();
    for (auto& observed : s_observed_signals) {
        observed = 0;
    }
    // Record inherited ignores before the shell installs its own handlers.
    for (const auto& info : signal_table()) {
        if (info.can_trap) {
            remember_disposition(info.signal);
        }
    }
    rebuild_child_policy_cache();
    signal_unblock_all();
    s_instance.store(this);
}

bool SignalHandler::remember_disposition(int signum) {
    struct sigaction action{};
    if (sigaction(signum, nullptr, &action) != 0) {
        return false;
    }
    s_inherited_actions.emplace(signum, action);
    if (action.sa_handler != SIG_DFL && action.sa_handler != SIG_IGN) {
        mark_signal_modified(signum);
    }
    invalidate_child_policy_cache();
    return true;
}

void SignalHandler::invalidate_child_policy_cache() {
    s_child_policy_cache_valid = false;
}

void SignalHandler::mark_signal_modified(int signum) {
    if (signum > 0 && signum < NSIG) {
        s_signal_modified[static_cast<size_t>(signum)] = true;
    }
}

void SignalHandler::rebuild_child_policy_cache() {
    s_child_ignored_cache.fill(false);
#if defined(__APPLE__) || defined(__linux__)
    (void)sigemptyset(&s_child_default_signals);
#endif
    for (const auto& [signum, inherited] : s_inherited_actions) {
        const auto state_it = s_signal_states.find(signum);
        // Children use the default CHLD action unless the parent already ignored it at startup.
        const auto disposition = state_it != s_signal_states.end() ? state_it->second.disposition
                                                                   : SignalDisposition::DEFAULT;
        const bool reset =
            reset_stop_signal(signum) && shell &&
            (shell->monitors_job_signals() || disposition == SignalDisposition::TRAPPED);
        const bool ignored = (inherited.sa_handler == SIG_IGN && !reset) ||
                             (signum != SIGCHLD && disposition == SignalDisposition::IGNORE);
        s_child_ignored_cache[static_cast<size_t>(signum)] = ignored;
#if defined(__APPLE__) || defined(__linux__)
        if (!ignored) {
            (void)sigaddset(&s_child_default_signals, signum);
        }
#endif
    }
    s_child_policy_cache_valid = true;
}

bool SignalHandler::inherited_ignored(int signum) {
    auto it = s_inherited_actions.find(signum);
    return it != s_inherited_actions.end() && it->second.sa_handler == SIG_IGN;
}

// children retain inherited and user-requested ignores, but not shell-only SYSTEM
// dispositions such as ignoring SIGPIPE while a builtin writes to a closed pipe.
bool SignalHandler::child_ignored(int signum) {
    if (signum > 0 && signum < NSIG) {
        if (!s_child_policy_cache_valid) {
            rebuild_child_policy_cache();
        }
        return s_child_ignored_cache[static_cast<size_t>(signum)];
    }
    auto it = s_signal_states.find(signum);
    return inherited_ignored(signum) ||
           (it != s_signal_states.end() && it->second.disposition == SignalDisposition::IGNORE);
}

#if defined(__APPLE__) || defined(__linux__)
sigset_t SignalHandler::child_default_signals() {
    if (!s_child_policy_cache_valid) {
        rebuild_child_policy_cache();
    }
    return s_child_default_signals;
}
#endif

// prepare a child or exec replacement without carrying shell handlers or blocked
// launch signals into the new program. preserve ignores selected by child policy.
void reset_child_signals() {
    if (!SignalHandler::s_child_policy_cache_valid) {
        SignalHandler::rebuild_child_policy_cache();
    }
    for (const auto& entry : SignalHandler::s_inherited_actions) {
        const int signum = entry.first;
        if (SignalHandler::s_signal_modified[static_cast<size_t>(signum)]) {
            (void)signal(signum, SignalHandler::child_ignored(signum) ? SIG_IGN : SIG_DFL);
        }
    }
    sigset_t set{};
    sigemptyset(&set);
    (void)sigprocmask(SIG_SETMASK, &set, nullptr);
}

// exec runs in the shell process, so save dispositions and the mask before using
// child policy. successful exec never returns; failure unwinds this guard instead.
ExecSignalGuard::ExecSignalGuard() {
    (void)sigprocmask(SIG_SETMASK, nullptr, &mask);
    for (const auto& entry : SignalHandler::s_inherited_actions) {
        struct sigaction action{};
        if (sigaction(entry.first, nullptr, &action) == 0) {
            actions.emplace_back(entry.first, action);
        }
    }
    reset_child_signals();
}

ExecSignalGuard::~ExecSignalGuard() {
    for (const auto& [signum, action] : actions) {
        (void)sigaction(signum, &action, nullptr);
    }
    (void)sigprocmask(SIG_SETMASK, &mask, nullptr);
}

int SignalHandler::termination_signal() {
    return s_termination_signal;
}

// cjsh.cpp blocks terminating signals around the transition into shutdown. later
// untrapped termination is recorded without scheduling another cleanup sequence.
void SignalHandler::begin_shutdown() {
    s_shutting_down = 1;
}

bool SignalHandler::shutting_down() {
    return s_shutting_down != 0;
}

void SignalHandler::finish_shutdown() {
    // cleanup is complete. signals arriving after this point can take their
    // default action directly, without touching shell objects during teardown.
    for (int signum : {SIGHUP, SIGTERM}) {
        if (!child_ignored(signum) && !is_signal_observed(signum)) {
            (void)signal(signum, SIG_DFL);
        }
    }
    const int signum = s_termination_signal;
    if (signum == 0) {
        return;
    }
    // re-raise after cleanup so the parent can observe signal death rather than
    // only a numeric exit code. _exit is the fallback if delivery does not end us.
    (void)fflush(nullptr);
    terminate_by_signal(signum);
}

void SignalHandler::terminate_by_signal(int signum) {
    (void)signal(signum, SIG_DFL);
    sigset_t mask{};
    sigemptyset(&mask);
    sigaddset(&mask, signum);
    (void)sigprocmask(SIG_UNBLOCK, &mask, nullptr);
    (void)kill(getpid(), signum);
    _exit(128 + signum);
}

bool SignalHandler::has_direct_pending_signal() {
    return s_sigint_received != 0 || s_sigchld_received != 0 || s_sigchld_trap != 0 ||
           s_sighup_received != 0 || s_sigterm_received != 0 || s_sigttin_received != 0 ||
           s_sigttou_received != 0 || s_sigquit_received != 0 || s_sigtstp_received != 0 ||
           s_sigusr1_received != 0 || s_sigusr2_received != 0 || s_sigabrt_received != 0 ||
           s_sigalrm_received != 0 || s_sigcont_received != 0 || s_sigwinch_received != 0 ||
           s_sigpipe_received != 0;
}

bool SignalHandler::has_pending_termination_signal() {
    return s_sighup_received != 0 || s_sigterm_received != 0 ||
           (s_sigint_received != 0 && sigint_ends_shell());
}

bool SignalHandler::sigint_ends_shell() {
    return !config::interactive_mode && !is_signal_observed(SIGINT);
}

TrapHold::TrapHold() {
    ++g_trap_holds;
}

TrapHold::~TrapHold() {
    --g_trap_holds;
}

ForegroundWait::ForegroundWait() {
    (void)SignalHandler::s_foreground_waits.fetch_add(1);
}

ForegroundWait::~ForegroundWait() {
    (void)SignalHandler::s_foreground_waits.fetch_sub(1);
}

void ForegroundWait::child_finished(int status) {
    SignalHandler::note_child_ended();
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT && shell &&
        shell->is_job_control_enabled() && !SignalHandler::child_ignored(SIGINT)) {
        const auto* jobs = config::dialect_profile(config::session_dialect()).jobs;
        if (jobs && jobs->trap_foreground_interrupt) {
            SignalHandler::s_sigint_received = 1;
            SignalHandler::s_signal_pending.store(true, std::memory_order_release);
        }
    }
    if (SignalHandler::s_sigint_received == 0 || !SignalHandler::sigint_ends_shell()) {
        return;
    }
    SignalHandler::s_sigint_received = 0;
    if (uses_posix_signal_defaults() || (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT)) {
        if (SignalHandler::s_termination_signal == 0) {
            SignalHandler::s_termination_signal = SIGINT;
        }
        cjsh_env::request_exit();
    }
}

// an untrapped hangup or termination ends the shell. a waiter stops for it, but
// keeps waiting after a trapped signal so the child's output and status stay whole.
int SignalHandler::pending_exit_signal() {
    if (s_sighup_received != 0 && !is_signal_observed(SIGHUP)) {
        return SIGHUP;
    }
    return s_sigterm_received != 0 && !is_signal_observed(SIGTERM) ? SIGTERM : 0;
}

bool SignalHandler::input_must_stop() {
    return pending_exit_signal() != 0 || (startup_interrupted() && !executing_trap()) ||
           (s_sigint_received != 0 && !is_signal_observed(SIGINT));
}

pid_t SignalHandler::wait_for_foreground_child(pid_t target, int* status, int options) {
    pid_t waited = -1;
    int wait_error = EINTR;
    {
        // A signal between a check and a blocking waitpid would wait for the child to end.
        // Block the signals, and let pselect unblock them atomically.
        const SignalMask mask({SIGCHLD, SIGHUP, SIGTERM});
        // Without a handler, SIGCHLD does not end pselect. Some forked shells have none.
        struct sigaction child_action{};
        (void)sigaction(SIGCHLD, nullptr, &child_action);
        const bool needs_handler =
            child_action.sa_handler == SIG_DFL || child_action.sa_handler == SIG_IGN;
        if (needs_handler) {
            struct sigaction wake{};
            wake.sa_handler = [](int) {};
            (void)sigaction(SIGCHLD, &wake, nullptr);
        }
        if (pending_exit_signal() == 0) {
            waited = waitpid(target, status, options | WNOHANG);
            if (waited == 0) {
                (void)pselect(0, nullptr, nullptr, nullptr, nullptr, mask.previous_mask());
                waited = waitpid(target, status, options | WNOHANG);
            }
            if (waited < 0) {
                wait_error = errno;
            } else if (waited == 0) {
                waited = -1;
            }
        }
        if (needs_handler) {
            (void)sigaction(SIGCHLD, &child_action, nullptr);
        }
    }
    errno = wait_error;
    return waited;
}

bool SignalHandler::take_pending_sigint() {
    if (s_sigint_received == 0) {
        return false;
    }

    s_sigint_received = 0;
    return true;
}

SignalHandler::~SignalHandler() {
    restore_original_handlers();
    s_instance.store(nullptr);
}

int SignalHandler::name_to_signal(const std::string& name) {
    std::string search_name = name;
    for (char& c : search_name) {
        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    }

    if (search_name.size() > 3 && search_name.compare(0, 3, "SIG") == 0) {
        search_name = search_name.substr(3);
    }

    for (const auto& signal : signal_table()) {
        std::string signal_name = signal.name;
        if (signal_name.size() > 3 && signal_name.substr(0, 3) == "SIG") {
            signal_name = signal_name.substr(3);
        }

        if (signal_name == search_name) {
            return signal.signal;
        }
    }

    int signal_number = 0;
    return numeric_utils::parse_int_strict(name, signal_number) ? signal_number : -1;
}

// reserve internal ids for shell events before validating real signal names.
// these pseudo-traps never pass through sigaction or the asynchronous handler.
int SignalHandler::parse_trap_signal_token(const std::string& token) {
    std::string search_name = token;
    for (char& c : search_name) {
        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    }

    if (search_name == "EXIT" || token == "0") {
        return 0;
    }
    if (search_name == "ERR") {
        return -2;
    }
    if (search_name == "DEBUG") {
        return -3;
    }
    if (search_name == "RETURN") {
        return -4;
    }

    // A number can have leading zeros: 00 is EXIT and 07 is signal 7.
    const bool numeric = !token.empty() && std::all_of(token.begin(), token.end(), [](char c) {
        return std::isdigit(static_cast<unsigned char>(c)) != 0;
    });
    int signal = name_to_signal(search_name);
    if (signal == 0 && numeric) {
        return 0;
    }
    if (signal <= 0) {
        return -1;
    }
    if (!is_valid_signal(signal)) {
        return -1;
    }
    return signal;
}

std::string SignalHandler::signal_to_name(int signum, bool strip_sig_prefix) {
    for (const auto& signal : signal_table()) {
        if (signal.signal != signum || signal.name == nullptr) {
            continue;
        }

        std::string name(signal.name);
        if (strip_sig_prefix && name.rfind("SIG", 0) == 0) {
            return name.substr(3);
        }
        return name;
    }

    return std::to_string(signum);
}

std::vector<std::pair<int, std::string>> SignalHandler::trap_signal_names() {
    std::vector<std::pair<int, std::string>> names;
    const auto& table = signal_table();
    names.reserve(table.size() + 4);
    for (const auto& signal : table) {
        if (signal.name == nullptr) {
            continue;
        }
        (void)names.emplace_back(signal.signal, signal_to_name(signal.signal, true));
    }

    (void)names.emplace_back(0, "EXIT");
    (void)names.emplace_back(-2, "ERR");
    (void)names.emplace_back(-3, "DEBUG");
    (void)names.emplace_back(-4, "RETURN");
    return names;
}

bool SignalHandler::is_valid_signal(int signum) {
    if (signum <= 0) {
        return false;
    }
    const auto& table = signal_table();
    return std::any_of(table.begin(), table.end(),
                       [signum](const auto& signal_info) { return signal_info.signal == signum; });
}

bool SignalHandler::is_forked_child() {
    pid_t current_pid = getpid();
    if (s_main_pid == 0) {
        s_main_pid = current_pid;
        s_handler_pid = current_pid;
        return false;
    }
    return current_pid != s_main_pid;
}

void SignalHandler::enter_subshell() {
    const pid_t pid = getpid();
    if (s_handler_pid == pid) {
        return;
    }
    sigset_t all_signals{};
    sigset_t previous_mask{};
    (void)sigfillset(&all_signals);
    const bool blocked = sigprocmask(SIG_BLOCK, &all_signals, &previous_mask) == 0;

    s_signal_pending.store(false, std::memory_order_relaxed);
    g_deferred_traps.clear();
    s_sigint_received = 0;
    s_startup_interrupt_received = 0;
    s_sigchld_received = 0;
    s_sigchld_trap = 0;
    s_sighup_received = 0;
    s_sigterm_received = 0;
    s_sigquit_received = 0;
    s_sigtstp_received = 0;
    s_sigusr1_received = 0;
    s_sigusr2_received = 0;
    s_sigabrt_received = 0;
    s_sigalrm_received = 0;
    s_sigwinch_received = 0;
    s_sigpipe_received = 0;
    s_sigttin_received = 0;
    s_sigttou_received = 0;
    s_sigcont_received = 0;
    for (auto& received : s_other_received) {
        received = 0;
    }
    s_termination_signal = 0;
    s_shutting_down = 0;
    s_executing_trap = false;
    g_running_traps.clear();

    for (auto& [signum, state] : s_signal_states) {
        if (state.disposition == SignalDisposition::TRAPPED) {
            unobserve_signal(signum);
            if (reset_stop_signal(signum) && inherited_ignored(signum)) {
                // The child drops the handler that replaced an inherited ignore.
                s_inherited_actions.at(signum).sa_handler = SIG_DFL;
            }
            if (!child_ignored(signum)) {
                struct sigaction current{};
                if (sigaction(signum, nullptr, &current) == 0 && current.sa_handler != SIG_IGN) {
                    struct sigaction dfl{};
                    dfl.sa_handler = SIG_DFL;
                    sigemptyset(&dfl.sa_mask);
                    (void)sigaction(signum, &dfl, nullptr);
                }
            }
            state.disposition = SignalDisposition::DEFAULT;
        }
    }
    // A subshell does not keep the signals that an interactive shell ignores for itself.
    if (config::interactive_mode) {
        for (const int signum : {SIGQUIT, SIGTERM, SIGPIPE}) {
            struct sigaction current{};
            if (child_ignored(signum) || sigaction(signum, nullptr, &current) != 0 ||
                current.sa_handler != SIG_IGN) {
                continue;
            }
            struct sigaction dfl{};
            dfl.sa_handler = SIG_DFL;
            sigemptyset(&dfl.sa_mask);
            if (sigaction(signum, &dfl, nullptr) == 0) {
                s_signal_states[signum].disposition = SignalDisposition::DEFAULT;
            }
        }
    }
    for (auto& observed : s_observed_signals) {
        observed = 0;
    }

    s_handler_pid = pid;
    invalidate_child_policy_cache();
    if (blocked) {
        (void)sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
    }
}

void SignalHandler::signal_unblock_all() {
    sigset_t iset{};
    sigemptyset(&iset);
    (void)sigprocmask(SIG_SETMASK, &iset, nullptr);
}

// Some interactive shells can replace a disposition that the parent set to SIG_IGN.
void SignalHandler::set_signal_disposition(int signum, SignalDisposition disp) {
    // The runtime can install handlers for real-time signals that have no static name.
    if (signum <= 0 || signum >= NSIG) {
        return;
    }
    if (!is_valid_signal(signum)) {
#if defined(SIGRTMIN) && defined(SIGRTMAX)
        if (signum < SIGRTMIN || signum > SIGRTMAX) {
            return;
        }
        // Real-time signals have no static entry. Save each one before its first change.
        if (s_inherited_actions.count(signum) == 0 && !remember_disposition(signum)) {
            return;
        }
#else
        return;
#endif
    }

    if (signum == SIGKILL || signum == SIGSTOP) {
        return;
    }
    const auto& policy = config::dialect_policy(config::session_dialect()).execution;
    const bool monitored_stop = reset_stop_signal(signum) && shell && shell->monitors_job_signals();
    const bool override_stop =
        monitored_stop || (reset_stop_signal(signum) && disp == SignalDisposition::IGNORE);
    if (inherited_ignored(signum) &&
        (!config::interactive_mode || policy.preserve_ignored_signals) && !override_stop) {
        if (reset_stop_signal(signum) && disp == SignalDisposition::DEFAULT) {
            restore_signal_disposition(signum, s_inherited_actions.at(signum));
        }
        return;
    }

    SignalState& state = s_signal_states[signum];
    // The shell needs its SIGCHLD handler to wait for child processes. A script
    // that ignores or resets CHLD does not change the handler.
    if (signum == SIGCHLD && disp != SignalDisposition::TRAPPED) {
        install_signal_handler(signum, nullptr, true, true);
        state.disposition = disp == SignalDisposition::IGNORE ? SignalDisposition::IGNORE
                                                              : SignalDisposition::SYSTEM;
        invalidate_child_policy_cache();
        unobserve_signal(signum);
        return;
    }
    struct sigaction sa{};
    sigemptyset(&sa.sa_mask);

    switch (disp) {
        case SignalDisposition::DEFAULT: {
            if (config::interactive_mode && !policy.preserve_ignored_signals) {
                auto inherited_it = s_inherited_actions.find(signum);
                if (inherited_it != s_inherited_actions.end() &&
                    inherited_it->second.sa_handler == SIG_IGN) {
                    inherited_it->second.sa_handler = SIG_DFL;
                }
            }
            // Only the interactive shell itself has this protection. A subshell has none.
            const bool interactive_shell = config::interactive_mode && !is_forked_child();
            const bool interactive_job_control =
                interactive_shell && shell != nullptr && shell->is_job_control_enabled();
            const bool shell_system_ignore =
                monitored_stop ||
                (interactive_shell &&
                 (signum == SIGQUIT || signum == SIGTERM ||
                  (interactive_job_control &&
                   (signum == SIGTSTP || signum == SIGTTIN || signum == SIGTTOU))));
            if (interactive_shell && signum == SIGINT) {
                install_signal_handler(signum, nullptr, false, true);
                state.disposition = SignalDisposition::SYSTEM;
                invalidate_child_policy_cache();
                observe_signal(signum);
            } else if (shell_system_ignore) {
                sa.sa_handler = SIG_IGN;
                sa.sa_flags = 0;
                if (sigaction(signum, &sa, nullptr) == 0) {
                    state.disposition = SignalDisposition::SYSTEM;
                    mark_signal_modified(signum);
                    invalidate_child_policy_cache();
                    unobserve_signal(signum);
                }
            } else {
                sa.sa_handler = SIG_DFL;
                sa.sa_flags = 0;
                if (sigaction(signum, &sa, nullptr) == 0) {
                    state.disposition = SignalDisposition::DEFAULT;
                    mark_signal_modified(signum);
                    invalidate_child_policy_cache();
                    unobserve_signal(signum);
                }
            }
            break;
        }

        case SignalDisposition::IGNORE: {
            sa.sa_handler = SIG_IGN;
            sa.sa_flags = 0;
            if (sigaction(signum, &sa, nullptr) == 0) {
                state.disposition = SignalDisposition::IGNORE;
                mark_signal_modified(signum);
                invalidate_child_policy_cache();
                unobserve_signal(signum);
            }
            break;
        }

        case SignalDisposition::TRAPPED: {
            if (config::interactive_mode && !policy.preserve_ignored_signals) {
                auto inherited_it = s_inherited_actions.find(signum);
                if (inherited_it != s_inherited_actions.end() &&
                    inherited_it->second.sa_handler == SIG_IGN) {
                    inherited_it->second.sa_handler = SIG_DFL;
                }
            }
            install_signal_handler(signum, nullptr, signum == SIGCHLD,
                                   config::interactive_mode || monitored_stop);
            state.disposition = SignalDisposition::TRAPPED;
            invalidate_child_policy_cache();
            observe_signal(signum);

            break;
        }

        default:
            break;
    }
}

void SignalHandler::ignore_signal(int signum, bool inherited) {
    set_signal_disposition(signum, SignalDisposition::IGNORE);
    if (inherited && s_inherited_actions.count(signum)) {
        s_inherited_actions.at(signum).sa_handler = SIG_IGN;
        invalidate_child_policy_cache();
    }
}

void SignalHandler::monitor_changed(bool enabled) {
    if (!reset_stop_signal(SIGTSTP)) {
        return;
    }
    invalidate_child_policy_cache();
    for (const int number : {SIGTSTP, SIGTTIN, SIGTTOU}) {
        mark_signal_modified(number);
        if (!enabled || !inherited_ignored(number)) {
            continue;
        }
        if (number == SIGTTIN && !trap_manager_has_trap(number)) {
            // The terminal handshake resets SIGTTIN even after monitor mode ends.
            s_inherited_actions.at(number).sa_handler = SIG_DFL;
        } else if (trap_manager_has_trap(number) &&
                   s_signal_states[number].disposition != SignalDisposition::IGNORE) {
            set_signal_disposition(number, SignalDisposition::TRAPPED);
        }
    }
}

void SignalHandler::restore_signal_disposition(int signum, const struct sigaction& action) {
    if (sigaction(signum, &action, nullptr) != 0) {
        return;
    }
    auto& state = s_signal_states[signum];
    state.disposition = action.sa_handler == SIG_IGN   ? SignalDisposition::SYSTEM
                        : action.sa_handler == SIG_DFL ? SignalDisposition::DEFAULT
                                                       : SignalDisposition::SYSTEM;
    mark_signal_modified(signum);
    invalidate_child_policy_cache();
    unobserve_signal(signum);
}

void SignalHandler::install_signal_handler(int signum, struct sigaction* old_action, bool restart,
                                           bool override_ignored) {
    if (!override_ignored && inherited_ignored(signum)) {
        if (old_action) {
            (void)sigaction(signum, nullptr, old_action);
        }
        return;
    }
    struct sigaction sa{};
    sa.sa_handler = signal_entry;
    sigemptyset(&sa.sa_mask);
    sigfillset(&sa.sa_mask);

    sa.sa_flags = 0;

    // exit-causing and trapped signals must interrupt waitpid/read loops so deferred
    // dispatch can promptly reach managed jobs and wait can return. SIGCHLD and
    // cosmetic signals remain restartable.
    if (restart && signum != SIGINT && signum != SIGHUP && signum != SIGTERM) {
        sa.sa_flags |= SA_RESTART;
    }

    if (sigaction(signum, &sa, old_action) == 0) {
        mark_signal_modified(signum);
    }
}

// evaluate traps only from normal execution. restore the interrupted command's status
// rather than exposing the trap's result.
void SignalHandler::process_trapped_signal(int signum) {
    if (!trap_manager_has_trap(signum)) {
        return;
    }
    // A signal that arrives while a trap action runs starts its action in that action, as in Bash.
    // As in Bash, WINCH and CHLD do not start their action again in that action.
    if ((signum == SIGWINCH || signum == SIGCHLD) &&
        std::find(g_running_traps.begin(), g_running_traps.end(), signum) !=
            g_running_traps.end()) {
        return;
    }
    // The action runs after the foreground command completes. It then sees that status.
    if (s_foreground_waits.load() != 0 || g_trap_holds != 0) {
        if (std::find(g_deferred_traps.begin(), g_deferred_traps.end(), signum) ==
            g_deferred_traps.end()) {
            g_deferred_traps.push_back(signum);
        }
        return;
    }
    // Bash crashes when the actions nest without end.
    if (cjsh_env::stack_nearly_exhausted()) {
        throw InterpreterError("trap: maximum nesting depth exceeded",
                               InterpreterError::Kind::Nesting);
    }
    const int saved_status =
        numeric_utils::parse_exit_status_or(cjsh_env::get_shell_variable_value("?"), 0);
    {
        struct RunningTrap {
            explicit RunningTrap(int signum) {
                g_running_traps.push_back(signum);
                s_executing_trap = true;
            }
            ~RunningTrap() {
                g_running_traps.pop_back();
                s_executing_trap = !g_running_traps.empty();
            }
            RunningTrap(const RunningTrap&) = delete;
            RunningTrap& operator=(const RunningTrap&) = delete;
        } running(signum);
        // The trap consumes the foreground interrupt even if its action resets the trap.
        if (signum == SIGINT && shell && shell->executor) {
            const auto* jobs = config::dialect_profile(config::session_dialect()).jobs;
            if (jobs && jobs->trap_foreground_interrupt) {
                shell->executor->clear_foreground_interrupt();
            }
        }
        trap_manager_execute_trap(signum);
    }
    if (signum == SIGCHLD) {
        // As in Bash, the child processes of the action do not start the action again.
        s_sigchld_trap = 0;
    }
    if (!trap_manager_consume_interrupt()) {
        pipeline_status_utils::set_last_status_env(saved_status);
    }
}

bool SignalHandler::child_trap_pending() {
    const auto holds = [](const std::vector<int>& signals) {
        return std::find(signals.begin(), signals.end(), SIGCHLD) != signals.end();
    };
    return !holds(g_running_traps) &&
           ((s_sigchld_trap != 0 && is_signal_observed(SIGCHLD)) || holds(g_deferred_traps));
}

void SignalHandler::note_child_ended() {
    if (is_signal_observed(SIGCHLD)) {
        s_sigchld_trap = 1;
        s_signal_pending.store(true, std::memory_order_release);
    }
}

void SignalHandler::run_pending_child_trap() {
    if (!child_trap_pending()) {
        return;
    }
    s_sigchld_trap = 0;
    g_deferred_traps.erase(std::remove(g_deferred_traps.begin(), g_deferred_traps.end(), SIGCHLD),
                           g_deferred_traps.end());
    process_trapped_signal(SIGCHLD);
}

void SignalHandler::note_startup_interrupt() {
    // keep cancellation after a waiter or builtin consumes the pending SIGINT.
    // foreground children have their own process group, so their wait status can
    // be the only evidence of Ctrl-C available to the shell.
    if (config::interactive_mode && cjsh_env::startup_active() && !is_forked_child()) {
        s_startup_interrupt_received = 1;
    }
}

bool SignalHandler::startup_interrupted() {
    return s_startup_interrupt_received != 0 && cjsh_env::startup_active() && !is_forked_child();
}

void SignalHandler::prepare_substitution_child() {
    SignalMask mask({SIGHUP, SIGTERM});
    enter_subshell();
    trap_manager_enter_subshell(TrapSubshell::Substitution);
    // The parent owns the jobs that existed before the fork.
    shell->executor->abandon_all_child_processes();
    s_substitution_pid = getpid();
    if (substitution_owner == 0) {
        substitution_owner = s_substitution_pid;
    }
    s_sighup_received = 0;
    s_sigterm_received = 0;
    for (const int signum : {SIGHUP, SIGTERM, SIGINT, SIGQUIT}) {
        if (!child_ignored(signum)) {
            unobserve_signal(signum);
            install_signal_handler(signum, nullptr);
        }
    }
}

bool SignalHandler::owns_substitution_group() {
    return substitution_owner != 0 && substitution_owner == getpid() &&
           getpgrp() != substitution_owner;
}

bool SignalHandler::has_controlling_terminal() {
    const int tty = open("/dev/tty", O_RDONLY | O_NOCTTY | O_CLOEXEC);
    if (tty < 0) {
        return false;
    }
    (void)close(tty);
    return true;
}

pid_t SignalHandler::fork_substitution_member(bool background) {
    JobManager::instance().prepare_job_slot();
    read_command_flush_buffer();
    reserve_script_input();
    if (!owns_substitution_group()) {
        return fork();
    }
    // Keep foreground commands with other readers of the controlling terminal.
    if (!background && has_controlling_terminal()) {
        return fork();
    }
    const pid_t original_group = getpgrp();
    SignalMask mask({SIGINT, SIGQUIT, SIGHUP, SIGTERM});
    if (exec_utils::set_process_group(0, 0) < 0) {
        return -1;
    }
    const pid_t pid = fork();
    const int fork_error = errno;
    if (pid != 0 && exec_utils::set_process_group(0, original_group) < 0 &&
        exec_utils::is_capture_child()) {
        // The original group vanished while its shell was exiting, so nothing reads the capture.
        // A process substitution of "exec" outlives its shell, and continues in its own group.
        (void)kill(-substitution_owner, SIGKILL);
        _exit(128 + SIGHUP);
    }
    errno = fork_error;
    return pid;
}

void SignalHandler::prepare_nested_substitution_child() {
    if (s_substitution_pid != 0 && s_substitution_pid != getpid()) {
        prepare_substitution_child();
    }
}

namespace {

// The input call that waits now, and the check that ends it.
sigjmp_buf* volatile g_input_call = nullptr;
InputWait::Stop volatile g_input_stop = nullptr;

template <typename Call>
auto wait_for_input_call(InputWait::Stop stop, const sigset_t& mask, Call call) {
    sigjmp_buf interrupted;
    if (sigsetjmp(interrupted, 0) != 0) {
        // The jump leaves the handler with all signals blocked.
        (void)pthread_sigmask(SIG_SETMASK, &mask, nullptr);
        errno = EINTR;
        return decltype(call()){-1};
    }
    g_input_stop = stop;
    g_input_call = &interrupted;
    // From here, the handler ends the call. The check finds a signal that came earlier.
    if (stop()) {
        g_input_call = nullptr;
        errno = EINTR;
        return decltype(call()){-1};
    }
    const auto result = call();
    g_input_call = nullptr;
    return result;
}

}  // namespace

InputWait::InputWait(Stop stop) : stop_(stop) {
    (void)pthread_sigmask(SIG_SETMASK, nullptr, &mask_);
}

ssize_t InputWait::read(int fd, void* buffer, size_t size) const {
    return wait_for_input_call(stop_, mask_, [&] { return ::read(fd, buffer, size); });
}

int InputWait::poll(struct pollfd* input, int timeout_ms) const {
    return wait_for_input_call(stop_, mask_, [&] { return ::poll(input, 1, timeout_ms); });
}

void SignalHandler::signal_entry(int signum) {
    signal_handler(signum);
#ifndef __EMSCRIPTEN__
    // Only the system call of the input wait is active here, so the jump skips no cleanup.
    // In WebAssembly, a signal arrives only while the call waits, and the call then returns.
    sigjmp_buf* const call = g_input_call;
    if (call != nullptr && g_input_stop()) {
        g_input_call = nullptr;
        siglongjmp(*call, 1);
    }
#endif
}

// asynchronous entry point: do not add allocation, ordinary diagnostics, or trap
// evaluation here. record work and wake readline where needed; child defaults and
// immediate non-interactive interrupt/quit exits are handled directly below.
void SignalHandler::signal_handler(int signum) {
    // the interrupted code may read errno after this handler returns.
    struct ErrnoGuard {
        int saved = errno;
        ~ErrnoGuard() {
            errno = saved;
        }
    } errno_guard;
    if ((signum == SIGINT || signum == SIGQUIT || signum == SIGCONT || signum == SIGTSTP) &&
        owns_substitution_group()) {
        (void)kill(-substitution_owner, signum);
    }
    // a child still carrying this handler must not mutate the parent's copied
    // shell state. restore the signal's default action and deliver it again,
    // unless this subshell explicitly trapped the signal.
    const bool handled_in_subshell = (getpid() == s_handler_pid) && is_signal_observed(signum);
    if (is_forked_child() && !handled_in_subshell &&
        ((signum != SIGHUP && signum != SIGTERM) || getpid() != s_substitution_pid)) {
        struct sigaction sa{};
        sa.sa_handler = SIG_DFL;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        (void)sigaction(signum, &sa, nullptr);
        (void)raise(signum);
        return;
    }

    bool is_observed = is_signal_observed(signum);
    if (signum == SIGTERM && !is_observed && config::interactive_mode &&
        uses_posix_signal_defaults() && !is_forked_child()) {
        return;
    }
    if ((signum == SIGHUP || signum == SIGTERM) && shutting_down()) {
        if (!is_observed && s_termination_signal == 0) {
            s_termination_signal = signum;
        }
        return;
    }
    bool should_mark_pending = is_observed;

    switch (signum) {
        case SIGINT: {
            // record only. a non-interactive shell decides at a safe point (D6).
            s_sigint_received = 1;
            note_startup_interrupt();
            ic_notify_readline();
            should_mark_pending = true;
            break;
        }

        case SIGCHLD: {
            s_sigchld_received = 1;
            if (is_observed) {
                s_sigchld_trap = 1;
            }
            ic_notify_readline();
            should_mark_pending = true;
            break;
        }

        case SIGHUP: {
            s_sighup_received = 1;
            ic_notify_readline();
            should_mark_pending = true;
            break;
        }

        case SIGTERM: {
            s_sigterm_received = 1;
            // dispatch traps and cleanup outside the asynchronous handler.
            ic_notify_readline();
            should_mark_pending = true;
            break;
        }

        case SIGQUIT: {
            s_sigquit_received = 1;
            should_mark_pending = true;

            if ((!is_observed) && (!config::interactive_mode)) {
                _exit(128 + SIGQUIT);
            }

            break;
        }

        case SIGTSTP: {
            s_sigtstp_received = 1;
            should_mark_pending = true;
            break;
        }

#ifdef SIGUSR1
        case SIGUSR1: {
            s_sigusr1_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGUSR2
        case SIGUSR2: {
            s_sigusr2_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGABRT
        case SIGABRT: {
            s_sigabrt_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGCONT
        case SIGCONT: {
            s_sigcont_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGALRM
        case SIGALRM: {
            s_sigalrm_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGWINCH
        case SIGWINCH: {
            s_sigwinch_received = 1;
            should_mark_pending = true;
            // this is currently disabled as this lets isocline know about terminal resizing, which
            // is currently broken.

            break;
        }
#endif

#ifdef SIGPIPE
        case SIGPIPE: {
            if (!is_observed) {
                return;
            }
            s_sigpipe_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGTTIN
        case SIGTTIN: {
            s_sigttin_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

#ifdef SIGTTOU
        case SIGTTOU: {
            s_sigttou_received = 1;
            should_mark_pending = true;
            break;
        }
#endif

        default: {
            // signals without their own flag, such as SIGURG, reach a trap only from here.
            if (is_observed) {
                s_other_received[signum] = 1;
            }
            break;
        }
    }

    if (should_mark_pending) {
        s_signal_pending.store(true, std::memory_order_release);
    }
}

static struct sigaction ignore_signal_action() {
    struct sigaction action{};
    action.sa_handler = SIG_IGN;
    sigfillset(&action.sa_mask);
    return action;
}

// install shell process policy after its foreground startup handshake. ignored
// tty signals allow terminal handoff; child setup later restores child policy.
void SignalHandler::setup_signal_handlers() {
    if (config::interactive_mode) {
        const struct sigaction sa = ignore_signal_action();
        // POSIX gives an interactive shell no protection from SIGPIPE.
        if (!config::is_posix_mode()) {
            (void)sigaction(SIGPIPE, &sa, nullptr);
            mark_signal_modified(SIGPIPE);
            s_signal_states[SIGPIPE].disposition = SignalDisposition::SYSTEM;
        }
        (void)sigaction(SIGTTOU, &sa, nullptr);
        mark_signal_modified(SIGTTOU);
        (void)sigaction(SIGTTIN, &sa, nullptr);
        mark_signal_modified(SIGTTIN);
    }

    install_signal_handler(SIGCHLD, nullptr);
    install_signal_handler(SIGINT, nullptr);
    install_signal_handler(SIGHUP, nullptr);
    install_signal_handler(SIGTERM, nullptr);

    s_signal_states[SIGCHLD].disposition = SignalDisposition::SYSTEM;
    s_signal_states[SIGHUP].disposition = SignalDisposition::SYSTEM;
    s_signal_states[SIGTERM].disposition = SignalDisposition::SYSTEM;

    s_signal_states[SIGINT].disposition = SignalDisposition::SYSTEM;
    invalidate_child_policy_cache();
}

// interactive shells survive terminal quit/stop keys themselves; foreground jobs
// receive those keys under their own dispositions after terminal handoff.
void SignalHandler::setup_interactive_handlers() {
    const struct sigaction sa = ignore_signal_action();

    (void)sigaction(SIGQUIT, &sa, nullptr);
    mark_signal_modified(SIGQUIT);
    (void)sigaction(SIGTSTP, &sa, nullptr);
    mark_signal_modified(SIGTSTP);

#ifdef SIGWINCH

    install_signal_handler(SIGWINCH, nullptr);
    s_signal_states[SIGWINCH].disposition = SignalDisposition::SYSTEM;
#endif
    invalidate_child_policy_cache();
}

// normal destruction can restore inherited policy, but shutdown deliberately
// leaves termination handling under finish_shutdown's control until cleanup ends.
void SignalHandler::restore_original_handlers() {
    if (shutting_down()) {
        return;
    }
    for (const auto& [signum, action] : s_inherited_actions) {
        (void)sigaction(signum, &action, nullptr);
    }
    s_signal_modified.fill(true);
    invalidate_child_policy_cache();
}

// one wait status must update both execution-side and user-facing job state.
// limit broad reaping per call so a burst of children does not monopolize dispatch.
void SignalHandler::reap_pending_children(Exec* executor, bool managed_jobs_only) {
    if (executor == nullptr || s_sigchld_received == 0) {
        return;
    }
    s_sigchld_received = 0;
    if (managed_jobs_only) {
        // prompt workers own their captured children. the editor must only poll shell jobs.
        JobManager::instance().update_job_statuses();
        return;
    }
    constexpr int max_reap_iterations = 100;
    for (int count = 0; count < max_reap_iterations;) {
        int status = 0;
        const pid_t pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
        if (pid < 0 && errno == EINTR) {
            continue;
        }
        if (pid <= 0) {
            return;
        }
        ++count;
        JobManager::instance().handle_child_status(pid, status, executor);
    }
    // leave work pending after a burst; never consume a status beyond the batch limit.
    s_sigchld_received = 1;
    s_signal_pending.store(true, std::memory_order_release);
}

// consume pending work at a shell safe point. reap_children=false lets a blocking
// foreground waiter remain the sole consumer of its children's wait statuses;
// the unconsumed SIGCHLD flag keeps that work visible for a later reaper.
SignalProcessingResult SignalHandler::process_pending_signals(Exec* executor, bool reap_children) {
    bool should_process = s_signal_pending.exchange(false, std::memory_order_acq_rel);
    const bool run_deferred =
        !g_deferred_traps.empty() && s_foreground_waits.load() == 0 && g_trap_holds == 0;
    if (!should_process && !has_direct_pending_signal() && !run_deferred) {
        return {};
    }

    SignalProcessingResult result{};
    // The trap actions of this call. Bash runs them in signal number order.
    std::vector<int> trapped;
    if (run_deferred) {
        trapped = std::exchange(g_deferred_traps, {});
    }
    const auto note_trapped = [&](volatile sig_atomic_t& received, int signum) {
        if (received != 0) {
            received = 0;
            if (is_signal_observed(signum)) {
                trapped.push_back(signum);
            }
        }
    };

    bool sigint_received = false;
    // A waiter can defer an interrupt until the interpreter can abandon the command.
    if (s_sigint_received != 0 &&
        (s_foreground_waits.load() == 0 || is_signal_observed(SIGINT) ||
         (config::interactive_mode &&
          !config::dialect_policy().execution.defer_foreground_interrupt))) {
        s_sigint_received = 0;
        sigint_received = true;

        bool is_observed = is_signal_observed(SIGINT);
        result.sigint = !is_observed;
        if (sigint_ends_shell()) {
            if (s_termination_signal == 0) {
                s_termination_signal = SIGINT;
            }
            cjsh_env::request_exit();
        }

        if (!is_observed && (executor != nullptr)) {
            auto jobs = executor->get_jobs();
            for (const auto& job_pair : jobs) {
                const auto& job = job_pair.second;
                if (!job->background && !job->completed() && !job->stopped()) {
                    if (kill(-job->pgid, SIGINT) < 0) {
                        print_error_errno({ErrorType::RUNTIME_ERROR,
                                           "signal",
                                           "kill SIGINT in process_pending_signals",
                                           {}});
                    }
                    break;
                }
            }
        }

        (void)fflush(stdout);
    }

    if (reap_children) {
        reap_pending_children(executor);
    }
    // The CHLD action runs one time for the child processes that ended before this check.
    note_trapped(s_sigchld_trap, SIGCHLD);

    // a trap handles the signal without automatically exiting. untrapped hangup
    // or termination selects the first shutdown cause and requests orderly exit.
    const auto dispatch_termination = [&](volatile sig_atomic_t& received, int signum,
                                          bool& terminating) {
        if (received == 0) {
            return;
        }
        received = 0;
        if (is_signal_observed(signum)) {
            trapped.push_back(signum);
        } else {
            terminating = true;
            if (executor != nullptr && s_substitution_pid == getpid()) {
                executor->terminate_all_child_process(signum);
            }
            if (s_termination_signal == 0) {
                s_termination_signal = signum;
            }
            cjsh_env::request_exit();
        }
    };
    dispatch_termination(s_sighup_received, SIGHUP, result.sighup);
    dispatch_termination(s_sigterm_received, SIGTERM, result.sigterm);

    note_trapped(s_sigquit_received, SIGQUIT);
    note_trapped(s_sigtstp_received, SIGTSTP);
#ifdef SIGUSR1
    note_trapped(s_sigusr1_received, SIGUSR1);
#endif
#ifdef SIGUSR2
    note_trapped(s_sigusr2_received, SIGUSR2);
#endif
#ifdef SIGABRT
    note_trapped(s_sigabrt_received, SIGABRT);
#endif
#ifdef SIGCONT
    note_trapped(s_sigcont_received, SIGCONT);
#endif
#ifdef SIGALRM
    note_trapped(s_sigalrm_received, SIGALRM);
#endif
#ifdef SIGWINCH
    if (s_sigwinch_received != 0) {
        (void)cjsh_env::update_terminal_dimensions();
    }
    note_trapped(s_sigwinch_received, SIGWINCH);
#endif
#ifdef SIGPIPE
    note_trapped(s_sigpipe_received, SIGPIPE);
#endif
#ifdef SIGTTIN
    note_trapped(s_sigttin_received, SIGTTIN);
#endif
#ifdef SIGTTOU
    note_trapped(s_sigttou_received, SIGTTOU);
#endif
    for (int signum = 1; signum < NSIG; ++signum) {
        note_trapped(s_other_received[signum], signum);
    }
    if (sigint_received && is_signal_observed(SIGINT)) {
        trapped.push_back(SIGINT);
    }

    std::sort(trapped.begin(), trapped.end());
    trapped.erase(std::unique(trapped.begin(), trapped.end()), trapped.end());
    for (const int signum : trapped) {
        process_trapped_signal(signum);
        // CHLD does not interrupt the wait builtin. That builtin reads child_trap_pending().
        if (signum != SIGCHLD) {
            result.trapped_signals.push_back(signum);
        }
    }

    if (has_direct_pending_signal() || !g_deferred_traps.empty()) {
        s_signal_pending.store(true, std::memory_order_release);
    }

    return result;
}

void SignalHandler::observe_signal(int signum) {
    if (signum > 0 && signum < NSIG) {
        s_observed_signals[signum] = 1;
    }
}

void SignalHandler::unobserve_signal(int signum) {
    if (signum > 0 && signum < NSIG) {
        s_observed_signals[signum] = 0;
    }
}

bool SignalHandler::is_signal_observed(int signum) {
    // this lookup also runs in the asynchronous handler: no container traversal.
    return signum > 0 && signum < NSIG && s_observed_signals[signum] != 0;
}
