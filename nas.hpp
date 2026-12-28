#if !defined(INCLUDED_NAS_H)
#define INCLUDED_NAS_H

#include <format>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace nas {

#if defined(__unix__)
using ErrorNum = int;
#elif defined(_WIN32)
using ErrorNum = DWORD;
#endif

namespace platform_utils {
ErrorNum getLastError();
std::string getErrorMessage(ErrorNum error);
} // namespace platform_utils

struct Exception : std::exception {
  Exception(std::string message = "");
  std::string message;

  const char *what() const throw() override;

  std::string whatStr;
};

struct LogicalException : Exception {
  LogicalException(std::string message = "");
};

struct PlatformException : Exception {
  PlatformException(std::string message = "",
                    ErrorNum error = platform_utils::getLastError());
  std::string errorText;
  ErrorNum error;
};

namespace current_platform {
enum struct Platform { windows, linux, mac, posix, freebsd, unknown };

#if defined(_WIN32)
constexpr Platform platform = Platform::windows;

#elif defined(__APPLE__) && defined(__MACH__)
constexpr Platform platform = Platform::mac;

#elif defined(__linux__)
constexpr Platform platform = Platform::linux;

#elif defined(__FreeBSD__)
constexpr Platform platform = Platform::freebsd;

#elif defined(__unix__)
constexpr Platform platform = Platform::posix;

#else
constexpr Platform platform = Platform::unknown;
#endif

constexpr bool isWindows = platform == Platform::windows;
constexpr bool isMac = platform == Platform::mac;
constexpr bool isLinux = platform == Platform::linux;
constexpr bool isFreeBSD = platform == Platform::freebsd;
constexpr bool isPosix =
    isMac || isLinux || isFreeBSD || platform == Platform::posix;
constexpr bool isUnknown = platform == Platform::unknown;

}; // namespace current_platform

namespace logging {

enum struct Effect {
  bold = 0x01,
  dim = 0x02,
  italic = 0x03,
  underline = 0x04,
  strikethrough = 0x09,

  resetBoldDim = 0x16,
  resetItalic = 0x17,
  resetUnderline = 0x18,
  resetStrikethrough = 0x1D,
};
enum struct ForeGroundColor {
  black = 0x1E,
  red = 0x1F,
  green = 0x20,
  yellow = 0x21,
  blue = 0x22,
  magenta = 0x23,
  cyan = 0x24,
  white = 0x25,

  brightBlack = 0x5A,
  brightRed = 0x5B,
  brightGreen = 0x5C,
  brightYellow = 0x5D,
  brightBlue = 0x5E,
  brightMagenta = 0x5F,
  brightCyan = 0x60,
  brightWhite = 0x61,

  reset = 0x27
};
enum struct BackgroundColor {
  black = 0x28,
  red = 0x29,
  green = 0x2A,
  yellow = 0x2B,
  blue = 0x2C,
  magenta = 0x2D,
  cyan = 0x2E,
  white = 0x2F,

  brightBlack = 0x64,
  brightRed = 0x65,
  brightGreen = 0x66,
  brightYellow = 0x67,
  brightBlue = 0x68,
  brightMagenta = 0x69,
  brightCyan = 0x6A,
  brightWhite = 0x6B,

  reset = 0x31
};

/// Uses ANSI escape codes to style a piece of text
struct TextStyle {
  std::optional<ForeGroundColor> foreground;
  std::optional<BackgroundColor> backgoround;
  std::unordered_set<Effect> effects = {};

  std::string wrap(std::string text);
};

enum struct LogLevel {
  debug,
  info,
  warning,
  error,
};

struct Logger {
  static std::map<LogLevel, TextStyle> styles;
  static LogLevel defaultLogLevel;

  template <typename... Args>
  void log(LogLevel level, std::format_string<Args...> message,
           Args &&...args) const {
    if (level < defaultLogLevel) {
      return;
    }
    std::ostream &out = level > LogLevel::warning ? std::cerr : std::cout;
    std::println(out, "\r{} {}", _getLeading(level),
                 std::format(std::move(message), std::forward<Args>(args)...));
  }

  template <typename... Args>
  void debug(std::format_string<Args...> message, Args &&...args) const {
    log(LogLevel::debug, std::move(message), std::forward<Args>(args)...);
  }
  template <typename... Args>
  void info(std::format_string<Args...> message, Args &&...args) const {
    log(LogLevel::info, std::move(message), std::forward<Args>(args)...);
  }
  template <typename... Args>
  void warn(std::format_string<Args...> message, Args &&...args) const {
    log(LogLevel::warning, std::move(message), std::forward<Args>(args)...);
  }
  template <typename... Args>
  void error(std::format_string<Args...> message, Args &&...args) const {
    log(LogLevel::error, std::move(message), std::forward<Args>(args)...);
  }
  template <typename... Args>
  void raw(std::format_string<Args...> message, Args &&...args) const {
    std::println(std::count, std::move(message), std::forward<Args>(args)...);
  }
  template <typename... Args>
  void rawErr(std::format_string<Args...> message, Args &&...args) const {
    std::println(std::cerr, std::move(message), std::forward<Args>(args)...);
  }

private:
  std::string _getLeading(LogLevel level) const;
};

extern const Logger logger;

} // namespace logging

namespace process {
#if defined(__unix__)
using ProcHandle = pid_t;
using FileHandle = int;
#elif defined(_WIN32)
using ProcHandle = HANDLE;
using FileHandle = HANDLE;
#endif

#if defined(__unix__)
const FileHandle NAS_INVALID_FILE_HANDLE = -1;
#elif defined(_WIN32)
const FileHandle NAS_INVALID_FILE_HANDLE = INVALID_HANDLE_VALUE;
#endif

struct ProcessKilledException : Exception {
  ProcessKilledException(int signal);
};

/// contains handles related to a running child process
struct AsyncProperties {

  /// contains stdout and stderr handles
  struct AsyncDescriptors {
    FileHandle out = NAS_INVALID_FILE_HANDLE;
    FileHandle err = NAS_INVALID_FILE_HANDLE;
  };

  /// platform specific process handle
  ProcHandle proc;

  /// contains stdout and stderr handles, has value if redirect was enabled
  std::optional<AsyncDescriptors> descriptors;
};

/// tracks the state of a process, used for waiting
struct ProcessState {
  AsyncProperties properties;
  std::optional<int> exitStatus;
  std::string outAppend;
  std::string errAppend;

  bool isOutClosed();
  bool isErrClosed();

  void closeOut();
  void closeErr();
  void closeProc();

  bool isDrainedAndFinished();
};

/// contains the data from a finished process
struct ProcessResult {
  int exitStatus;

  /// stdout string, empty if redirect was disabled
  std::string out;
  /// stderr string, empty if redirect was disabled
  std::string err;
};

/// provided when running a child process
/// used as an alternative to named arguments which is not supported by C++
struct RunOptions {
  bool redirect = false;
  bool redirectIn = false;
  std::string in = "";
};

/// contains a vector of command strings
struct Command {
  Command();
  Command(std::initializer_list<std::string> items);
  Command(std::vector<std::string> items);
  std::vector<std::string> items = {};

  template <typename... Args>
    requires(std::convertible_to<Args, std::string> && ...)
  void append(Args &&...values);

  void append(std::initializer_list<std::string> values);
  void append(const std::vector<std::string> &items);
  void append(std::vector<std::string> &&items);

  /// get the command as a single string
  std::string join() const;

  /// run a command asynchronously
  AsyncProperties runAsync(RunOptions options = {});

  /// wait for the process to be finished and return the result
  ProcessResult wait(AsyncProperties properties, int delayMili = 10);

  /// run and wait for a process immediatly, then return the result
  /// synchronous
  ProcessResult run(RunOptions options = {});
};

/// updates the state of the process, used for waiting
void updateProcState(ProcessState &state);

/// try to get the exit status of a process, return `std::nullopt` if failed
/// waits for the process to be finished if `async` is false
std::optional<int> getExitStatus(ProcHandle proc, bool async = true);

/// wait for one or more processes
std::vector<ProcessResult> waitAll(std::vector<AsyncProperties> properties);

/// run and wait for one or more processes
std::vector<ProcessResult> runAll(std::vector<Command> commands,
                                  RunOptions options = {});

} // namespace process

} // namespace nas

namespace nas_common_stripped {
using namespace nas;
using namespace process;
using logging::logger;
} // namespace nas_common_stripped

template <class CharT> struct std::formatter<nas::process::Command, CharT> {
  template <typename FormatParseContext>
  constexpr auto parse(FormatParseContext &parseContext) {
    return parseContext.begin();
  }

  template <typename FormatContext>
  auto format(const nas::process::Command &command,
              FormatContext &formatContext) const {
    return std::format_to(formatContext.out(), "{}", command.join());
    ;
  }
};

#endif
