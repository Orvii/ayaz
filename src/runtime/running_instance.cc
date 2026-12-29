#include "runtime/running_instance.h"

#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

#include "runtime/launcher.h"
#include "runtime/single_instance_lock.h"

#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC (1U << 2)
#endif

namespace mocktail {
namespace runtime {
namespace {

std::string ReadProcFile(const std::string& path, bool* read) {
  std::ifstream input(path, std::ios::binary);
  std::ostringstream text;
  text << input.rdbuf();
  if (read != nullptr) {
    *read = input.is_open() && !input.bad();
  }
  return text.str();
}

std::string ReadProcLocks() { return ReadProcFile("/proc/locks", nullptr); }

// Runs between fork and exec, so it makes only the system call. A report that
// cannot be written leaves the parent reading a successful start.
void ReportStartError(int pipe, int error_number) {
  while (write(pipe, &error_number, sizeof(error_number)) < 0 &&
         errno == EINTR) {
  }
}

// Every entry of a NUL-separated list, empty ones included.
std::vector<std::string> SplitNulList(std::string_view list) {
  std::vector<std::string> entries;
  std::size_t start = 0;
  while (start < list.size()) {
    const std::size_t end = list.find('\0', start);
    const std::size_t stop = end == std::string_view::npos ? list.size() : end;
    entries.emplace_back(list.substr(start, stop - start));
    start = stop + 1;
  }
  return entries;
}

}  // namespace

std::vector<std::string> ParseProcArguments(std::string_view cmdline) {
  const std::vector<std::string> entries = SplitNulList(cmdline);
  std::vector<std::string> arguments;
  for (std::size_t index = 0; index < entries.size(); ++index) {
    const std::string& entry = entries[index];
    if (entry.empty()) {
      continue;
    }
    const bool takes_link =
        entry == "--launch-uri" || entry == "--launch-request-json";
    if (takes_link &&
        (index + 1 >= entries.size() || entries[index + 1].empty())) {
      continue;
    }
    arguments.push_back(entry);
  }
  return arguments;
}

std::vector<std::string> ParseProcEnvironment(std::string_view variables) {
  std::vector<std::string> entries;
  for (std::string& entry : SplitNulList(variables)) {
    if (!entry.empty()) {
      entries.push_back(std::move(entry));
    }
  }
  return entries;
}

std::optional<LaunchCommand> ReadLaunchCommand(pid_t pid) {
  if (pid <= 0) {
    return std::nullopt;
  }
  const std::string directory = "/proc/" + std::to_string(pid);
  bool read_arguments = false;
  bool read_environment = false;
  const std::string cmdline =
      ReadProcFile(directory + "/cmdline", &read_arguments);
  const std::string variables =
      ReadProcFile(directory + "/environ", &read_environment);
  std::error_code cwd_error;
  std::filesystem::path working_directory =
      std::filesystem::read_symlink(directory + "/cwd", cwd_error);
  if (!read_arguments || !read_environment || cmdline.empty() || cwd_error) {
    return std::nullopt;
  }
  return LaunchCommand{ParseProcArguments(cmdline),
                       ParseProcEnvironment(variables),
                       std::move(working_directory)};
}

bool CanRestartFromSettings(const Environment& environment) {
  return !environment.HasNonEmpty("FLATPAK_ID");
}

std::optional<pid_t> FindFlockHolder(std::string_view proc_locks,
                                     dev_t device, ino_t inode) {
  std::istringstream lines{std::string(proc_locks)};
  std::string line;
  while (std::getline(lines, line)) {
    // "<n>: FLOCK  ADVISORY  WRITE <pid> <major>:<minor>:<inode> <start> <end>"
    // with the numbers of the device in hex. Waiters have "->" after "<n>:".
    std::istringstream fields(line);
    std::string index, type, advisory, mode, pid_text, file;
    fields >> index >> type >> advisory >> mode >> pid_text >> file;
    if (type != "FLOCK" || mode != "WRITE") {
      continue;
    }
    unsigned int major_number = 0;
    unsigned int minor_number = 0;
    unsigned long long inode_number = 0;
    long pid = -1;
    if (std::sscanf(file.c_str(), "%x:%x:%llu", &major_number, &minor_number,
                    &inode_number) != 3 ||
        std::sscanf(pid_text.c_str(), "%ld", &pid) != 1 || pid < 0) {
      continue;
    }
    if (makedev(major_number, minor_number) == device &&
        inode_number == inode) {
      return static_cast<pid_t>(pid);
    }
  }
  return std::nullopt;
}

RunningInstance FindRunningInstance(const std::filesystem::path& lock_file) {
  struct stat status{};
  if (stat(lock_file.c_str(), &status) != 0) {
    return {};
  }
  const std::optional<pid_t> holder =
      FindFlockHolder(ReadProcLocks(), status.st_dev, status.st_ino);
  if (!holder.has_value()) {
    return {};
  }
  return {true, *holder};
}

namespace {

constexpr char kUnreachableError[] =
    "Ayaz is running where the settings window cannot reach it";

bool StopInstance(const std::filesystem::path& lock_file,
                  const RunningInstance& instance,
                  std::chrono::milliseconds timeout, std::string* error) {
  if (!instance.running) {
    return true;
  }
  if (instance.pid <= 0) {
    *error = kUnreachableError;
    return false;
  }
  if (kill(instance.pid, SIGTERM) != 0 && errno != ESRCH) {
    *error = "cannot close Ayaz: " + std::string(std::strerror(errno));
    return false;
  }
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (FindRunningInstance(lock_file).running) {
    if (std::chrono::steady_clock::now() >= deadline) {
      *error = "Ayaz did not close within " +
               std::to_string(timeout.count() / 1000) +
               " seconds. If it closes later, start it again";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return true;
}

void EnterFolderIfItExists(const std::string& folder) {
  if (!folder.empty() && chdir(folder.c_str()) != 0) {
    return;
  }
}

struct ExecArguments {
  ExecArguments(const std::filesystem::path& program,
                const LaunchCommand& command)
      : path(program.string()),
        argument_text(command.arguments),
        environment_text(command.environment) {
    if (argument_text.empty()) {
      argument_text.push_back(path);
    }
    for (std::string& argument : argument_text) {
      arguments.push_back(argument.data());
    }
    arguments.push_back(nullptr);
    for (std::string& variable : environment_text) {
      environment.push_back(variable.data());
    }
    environment.push_back(nullptr);
    envp = environment_text.empty() ? environ : environment.data();
  }
  ExecArguments(const ExecArguments&) = delete;
  ExecArguments& operator=(const ExecArguments&) = delete;
  std::string path;
  std::vector<std::string> argument_text;
  std::vector<std::string> environment_text;
  std::vector<char*> arguments;
  std::vector<char*> environment;
  char* const* envp = nullptr;
};

}

bool StopRunningInstance(const std::filesystem::path& lock_file,
                         std::chrono::milliseconds timeout,
                         std::string* error) {
  return StopInstance(lock_file, FindRunningInstance(lock_file), timeout,
                      error);
}

bool StartDetached(const std::filesystem::path& program, std::string* error,
                   const LaunchCommand& command) {
  const auto fail = [&](int error_number) {
    *error = "cannot start " + program.string() + ": " +
             std::strerror(error_number);
    return false;
  };
  // Built before fork: the caller may have other threads, so the child must
  // not allocate.
  ExecArguments exec(program, command);
  const std::string working_directory = command.working_directory.string();
  // The grandchild reports a failed exec through this pipe. A successful exec
  // closes it, so the parent reads nothing.
  int report[2];
  if (pipe2(report, O_CLOEXEC) != 0) {
    return fail(errno);
  }
  const pid_t child = fork();
  if (child < 0) {
    const int fork_error = errno;
    close(report[0]);
    close(report[1]);
    return fail(fork_error);
  }
  if (child == 0) {
    close(report[0]);
    setsid();
    const pid_t grandchild = fork();
    if (grandchild == 0) {
      // Ignored signals and the signal mask survive exec. A window started
      // as a shell's background job ignores SIGINT and SIGQUIT.
      struct sigaction default_action {};
      default_action.sa_handler = SIG_DFL;
      for (int signal_number = 1; signal_number < NSIG; ++signal_number) {
        sigaction(signal_number, &default_action, nullptr);
      }
      sigset_t none;
      sigemptyset(&none);
      sigprocmask(SIG_SETMASK, &none, nullptr);
      EnterFolderIfItExists(working_directory);
      execve(exec.path.c_str(), exec.arguments.data(), exec.envp);
      ReportStartError(report[1], errno);
      _exit(127);
    }
    if (grandchild < 0) {
      ReportStartError(report[1], errno);
    }
    _exit(0);
  }
  close(report[1]);
  while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
  }
  int start_error = 0;
  ssize_t length = -1;
  do {
    length = read(report[0], &start_error, sizeof(start_error));
  } while (length < 0 && errno == EINTR);
  close(report[0]);
  return length == static_cast<ssize_t>(sizeof(start_error))
             ? fail(start_error)
             : true;
}

bool RestartRunningInstance(const std::filesystem::path& lock_file,
                            const std::filesystem::path& program,
                            std::chrono::milliseconds timeout,
                            std::string* error) {
  const RunningInstance instance = FindRunningInstance(lock_file);
  if (instance.running && instance.pid <= 0) {
    *error = kUnreachableError;
    return false;
  }
  const std::optional<LaunchCommand> command =
      instance.running ? ReadLaunchCommand(instance.pid) : std::nullopt;
  if (instance.running && !command.has_value()) {
    *error = "cannot read how Ayaz was started, so it was left running";
    return false;
  }
  LaunchCommand restart = command.value_or(LaunchCommand{});
  nightcap::launcher::AddSkipLauncher(&restart.environment, environ);
  if (!StopInstance(lock_file, instance, timeout, error)) return false;
  SingleInstanceLock::Acquire(lock_file).WriteState(kNightcapInstanceRestarting);
  return StartDetached(program, error, restart);
}

namespace {
std::atomic<int> g_vulkan_restart_socket{-1};

#if defined(SYS_pidfd_open) && defined(SYS_close_range)
int PollRetry(pollfd* fds, nfds_t count, int timeout) {
  int result;
  do { result = poll(fds, count, timeout); } while (result < 0 && errno == EINTR);
  return result;
}

// The fork-only session logger can retain instance/data locks briefly after
// the game exits. Do not race it or create/modify any lock files here.
bool WaitForRestartLocks(const std::vector<std::filesystem::path>& locks) {
  for (int attempt = 0; attempt < 50; ++attempt) {
    bool available = true;
    for (const auto& lock : locks) {
      const int fd = open(lock.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
      if (fd < 0) return false;
      struct stat info {};
      if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        close(fd);
        return false;
      }
      const int result = flock(fd, LOCK_EX | LOCK_NB);
      const int error = errno;
      close(fd);
      if (result != 0) {
        if (error != EWOULDBLOCK && error != EAGAIN && error != EINTR) return false;
        available = false;
        break;
      }
    }
    if (available) return true;
    const timespec delay{0, 100'000'000};
    nanosleep(&delay, nullptr);
  }
  return false;
}

// Forked before the guest starts. Use only syscalls/async-signal-safe calls;
// close every inherited GPU, lock and helper fd before reporting readiness.
[[noreturn]] void WatchForVulkanRestart(
    int socket, int parent_fd, const ExecArguments& exec,
    const std::vector<std::filesystem::path>& locks) {
  if (dup2(socket, 3) != 3 || dup2(parent_fd, 4) != 4 ||
      syscall(SYS_close_range, 5U, ~0U, 0U) != 0) _exit(1);
  if (setsid() < 0) _exit(1);
  struct sigaction action {};
  action.sa_handler = SIG_DFL;
  for (int i = 1; i < NSIG; ++i) sigaction(i, &action, nullptr);
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, nullptr);
  const int input = open("/dev/null", O_RDONLY);
  if (input < 0 || dup2(input, STDIN_FILENO) != STDIN_FILENO) _exit(1);
  if (input != STDIN_FILENO) close(input);
  const char ready = 'R';
  if (send(3, &ready, 1, MSG_NOSIGNAL) != 1) _exit(1);
  pollfd fds[] = {{3, POLLIN, 0}, {4, POLLIN, 0}};
  if (PollRetry(fds, 2, -1) <= 0 || !(fds[0].revents & POLLIN)) _exit(0);
  char request = 0;
  if (recv(3, &request, 1, MSG_DONTWAIT) != 1 || request != 'H') _exit(0);
  // A wedged kernel can prevent even process exit. Never launch a second
  // instance until the pidfd confirms the old process is gone.
  pollfd parent{4, POLLIN, 0};
  if (PollRetry(&parent, 1, 15000) <= 0 || !(parent.revents & POLLIN)) _exit(1);
  close(3);
  close(4);
  if (!WaitForRestartLocks(locks)) {
    constexpr char failure[] =
        "  [vulkan] recovery skipped: instance or data lock is still held\n";
    (void)write(STDERR_FILENO, failure, sizeof(failure) - 1);
    _exit(1);
  }
  execve(exec.path.c_str(), exec.arguments.data(), exec.envp);
  constexpr char failure[] =
      "  [vulkan] process recovery could not restart Ayaz\n";
  (void)write(STDERR_FILENO, failure, sizeof(failure) - 1);
  _exit(127);
}
#endif
}  // namespace

bool ArmVulkanHangRestart(const std::filesystem::path& program,
                          LaunchCommand command,
                          const std::vector<std::filesystem::path>& locks) {
#if defined(SYS_pidfd_open) && defined(SYS_close_range)
  if (VulkanHangRestartArmed() || command.arguments.empty() ||
      command.environment.empty()) return false;
  const std::string prefix = std::string(kVulkanHangRestartedVariable) + '=';
  if (std::any_of(command.environment.begin(), command.environment.end(),
                  [&](const auto& entry) { return entry.rfind(prefix, 0) == 0; })) {
    return false;
  }
  command.environment.push_back(prefix + "1");
  nightcap::launcher::AddSkipLauncher(&command.environment, nullptr);
  ExecArguments exec(program, command);
  const int parent_fd = static_cast<int>(syscall(SYS_pidfd_open, getpid(), 0));
  if (parent_fd < 0) return false;
  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
    close(parent_fd);
    return false;
  }
  // Reserve fd 3 and 4 in the helper without accidentally overwriting either
  // source or any standard stream (even if the caller closed a standard fd).
  const int child_socket = fcntl(sockets[1], F_DUPFD_CLOEXEC, 5);
  const int child_parent = fcntl(parent_fd, F_DUPFD_CLOEXEC, 5);
  close(parent_fd);
  close(sockets[1]);
  if (sockets[0] < 3 || child_socket < 0 || child_parent < 0) {
    if (child_socket >= 0) close(child_socket);
    if (child_parent >= 0) close(child_parent);
    close(sockets[0]);
    return false;
  }
  const pid_t child = fork();
  if (child == 0) WatchForVulkanRestart(child_socket, child_parent, exec, locks);
  close(child_socket);
  close(child_parent);
  pollfd ready_fd{sockets[0], POLLIN, 0};
  char ready = 0;
  if (child < 0 || PollRetry(&ready_fd, 1, 1000) <= 0 ||
      recv(sockets[0], &ready, 1, MSG_DONTWAIT) != 1 || ready != 'R') {
    close(sockets[0]);
    if (child > 0) (void)waitpid(child, nullptr, WNOHANG);
    return false;
  }
  g_vulkan_restart_socket.store(sockets[0], std::memory_order_release);
  return true;
#else
  (void)program;
  (void)command;
  (void)locks;
  return false;
#endif
}

bool VulkanHangRestartArmed() {
  return g_vulkan_restart_socket.load(std::memory_order_acquire) >= 0;
}

void DisarmVulkanHangRestart() {
  // Only the thread that claims the descriptor may close or use it.
  const int socket = g_vulkan_restart_socket.exchange(-1, std::memory_order_acq_rel);
  if (socket >= 0) close(socket);
}

void RequestVulkanHangRestart() {
  const int socket = g_vulkan_restart_socket.exchange(-1, std::memory_order_acq_rel);
  const char request = 'H';
  if (socket >= 0 && send(socket, &request, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1) {
    // Exit the entire process, not the render thread. No guest or Vulkan
    // destructors may run concurrently with the blocked driver call.
    std::_Exit(EXIT_FAILURE);
  }
  if (socket >= 0) close(socket);
}

bool AddLocalProxy(const std::optional<NetworkProxyConfig>& proxy,
                   std::vector<std::string>* environment) {
  if (!proxy || proxy->scheme != "http" || !proxy->username.empty() ||
      (proxy->host != "127.0.0.1" && proxy->host != "localhost")) {
    return false;
  }
  // The whole address is compared, with the host as a number.
  const std::string url = "http://127.0.0.1:" + std::to_string(proxy->port);
  for (const char* name :
       {"HTTPS_PROXY=", "https_proxy=", "ALL_PROXY=", "all_proxy="}) {
    if (std::find(environment->begin(), environment->end(), name + url) !=
        environment->end()) {
      return false;
    }
  }
  const std::string marker = std::string(kNightcapProxyAddedVariable) + "=";
  environment->erase(
      std::remove_if(environment->begin(), environment->end(),
                     [&](const std::string& variable) {
                       return variable.rfind("HTTPS_PROXY=", 0) == 0 ||
                              variable.rfind(marker, 0) == 0;
                     }),
      environment->end());
  environment->push_back("HTTPS_PROXY=" + url);
  environment->push_back(marker + "1");
  return true;
}

bool ReplaceProcess(const std::filesystem::path& program,
                    const LaunchCommand& command, std::string* error) {
  ExecArguments exec(program, command);
  std::vector<int> unignored;
  struct sigaction default_action {};
  default_action.sa_handler = SIG_DFL;
  for (int signal_number = 1; signal_number < NSIG; ++signal_number) {
    struct sigaction current {};
    if (sigaction(signal_number, nullptr, &current) == 0 &&
        current.sa_handler == SIG_IGN &&
        sigaction(signal_number, &default_action, nullptr) == 0) {
      unignored.push_back(signal_number);
    }
  }
  sigset_t none;
  sigset_t saved_mask;
  sigemptyset(&none);
  pthread_sigmask(SIG_SETMASK, &none, &saved_mask);
  (void)syscall(SYS_close_range, 3, ~0U, CLOSE_RANGE_CLOEXEC);
  EnterFolderIfItExists(command.working_directory.string());
  execve(exec.path.c_str(), exec.arguments.data(), exec.envp);
  const int exec_error = errno;
  pthread_sigmask(SIG_SETMASK, &saved_mask, nullptr);
  struct sigaction ignore_action {};
  ignore_action.sa_handler = SIG_IGN;
  for (const int signal_number : unignored) {
    sigaction(signal_number, &ignore_action, nullptr);
  }
  *error = "cannot start " + exec.path + ": " + std::strerror(exec_error);
  return false;
}

}  // namespace runtime
}  // namespace mocktail
