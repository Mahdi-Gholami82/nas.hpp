#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace nas {

#if defined(__unix__)
using ErrorNum = int;
using ProcHandle = pid_t;
using FileHandle = int;
#elif defined(_WIN32)
using ErrorNum = DWORD;
using ProcHandle = HANDLE;
using FileHandle = HANDLE;
#endif

#if defined(__unix__)
const FileHandle PS_INVALID_FILE_HANDLE = -1;
#elif defined(_WIN32)
const FileHandle PS_INVALID_FILE_HANDLE = INVALID_HANDLE_VALUE;
#endif

namespace CurrentPlatform {
enum struct Platform { windows, linux, mac, posix };

#if defined(_WIN32)
constexpr Platform platform = Platform::windows;

#elif defined(__APPLE__) && defined(__MACH__)
constexpr Platform platform = Platform::mac;

#elif defined(__linux__)
constexpr Platform platform = Platform::linux;

#elif defined(__unix__)
constexpr Platform platform = Platform::posix;

#else
#error Unsupported platform
#endif

constexpr bool isWindows = platform == Platform::windows;
constexpr bool isMac = platform == Platform::mac;
constexpr bool isLinux = platform == Platform::linux;
constexpr bool isPosix = isMac || isLinux || platform == Platform::posix;

}; // namespace CurrentPlatform

namespace platform_utils {
ErrorNum getLastError();
std::string getErrorMessage(ErrorNum error);
void closeFile(FileHandle file);
} // namespace platform_utils

struct Exception : std::exception {
  Exception(std::string message = "");
  std::string message;

  const char *what() const throw() override;

  std::string whatStr;
};

struct PlatformException : Exception {
  PlatformException(std::string message,
                    ErrorNum error = platform_utils::getLastError());
  std::string errorText;
  ErrorNum error;
};

struct ProcessKilledException : Exception {
  ProcessKilledException(int signal);
};

struct AsyncProperties {
  struct AsyncDescriptors {
    FileHandle out;
    FileHandle err;
  };

  ProcHandle proc;
  std::optional<AsyncDescriptors> decriptors;
};

struct ProcessResult {
  int exitStatus;
  std::string out;
  std::string err;
};

struct RunOptions {
  bool redirect = false;
  bool redirectIn = false;
  std::string in = "";
};

struct Command {
  Command();
  Command(std::initializer_list<std::string> array);
  Command(std::vector<std::string> array);
  std::vector<std::string> array = {};

  template <typename... Args>
    requires(std::constructible_from<std::string, Args &&> && ...)
  void append(Args &&...values);

  void append(std::initializer_list<std::string> values);
  void append(std::vector<std::string> &iterable);

  Command &operator+=(const Command &other);

  Command operator+(const Command &other);

  std::string join();

  AsyncProperties runAsync(RunOptions options = {});

  ProcessResult wait(AsyncProperties properties);

  ProcessResult run(RunOptions options = {});
};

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

void waitAll();

std::optional<int> getExitStatus(ProcHandle proc, bool async = true);

void pollProcStates(std::vector<std::optional<ProcessState>> &states,
                    int timeout = 10, bool nullExcept = true);

std::vector<ProcessResult> waitAll(std::vector<AsyncProperties> properties);

std::vector<ProcessResult> runAll(std::vector<Command> commands,
                                  RunOptions options = RunOptions{
                                      .redirect = true,
                                  });

} // namespace nas
