#include "nas.hpp"
#include <array>
#include <cassert>
#include <chrono>
#include <format>
#include <functional>
#include <optional>
#include <print>
#include <ranges>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#if defined(__unix__)
#include <aio.h>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace nas {
namespace _internals {
#if defined(__unix__)
using TrackerHandle = aiocb;
using BufferSize = size_t;
#elif defined(_WIN32)
using BufferSize = DWORD;
using TrackerHandle = OVERLAPPED;
#endif

BufferSize peekPipe(FileHandle pipe) {
  BufferSize bytesAvailable = 0;

#if defined(__unix__)
  if (ioctl(pipe, FIONREAD, &bytesAvailable) == -1) {
    throw PlatformException("peekPipe fd:");
  }
#elif defined(_WIN32)
  if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &bytesAvailable, nullptr)) {

    DWORD error = GetLastError();
    if (error == ERROR_BROKEN_PIPE) {
      return 0;
    }
    throw PlatformException("peekPipe", error);
  }
#endif
  return bytesAvailable;
}

namespace io {

enum struct AsyncStatus { inProgress, canceled, compeleted };

struct AsyncReadState {
  AsyncReadState(FileHandle file) : pipe(file) {}

  AsyncStatus status = AsyncStatus::inProgress;
  FileHandle pipe = PS_INVALID_FILE_HANDLE;
  TrackerHandle tracker;
  std::string buffer;
  BufferSize readSize = 0;
  bool initialized = false;

  void reset() {
    initialized = false;
    status = AsyncStatus::inProgress;
    readSize = 0;
  }

  void initialize() {
    assert(pipe != PS_INVALID_FILE_HANDLE && "pipe handle is invalid");
    readSize = peekPipe(pipe);
    if (readSize == 0) {
      initialized = true;
      status = AsyncStatus::compeleted;
      return;
    }
    buffer.resize(readSize);
#if defined(__unix__)
    tracker = aiocb{.aio_fildes = pipe,
                    .aio_reqprio = 0,
                    .aio_buf = buffer.data(),
                    .aio_nbytes = buffer.size(),
                    .aio_sigevent =
                        sigevent{
                            .sigev_notify = SIGEV_NONE,
                        },
                    .aio_offset = 0};
    if (aio_read(&tracker) == -1) throw PlatformException("aio_read");
#elif defined(_WIN32)
    FileHandle event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!event) {
      throw PlatformException("CreateEventA");
    }
    tracker = OVERLAPPED{.Offset = 0, .OffsetHigh = 0, .hEvent = event};
    if (!ReadFile(file, buffer.data(), readSize, nullptr, &tracker)) {
      DWORD error = GetLastError();
      if (error != ERROR_IO_PENDING) {
        throw PlatformException("ReadFile", error);
      }
    }
#endif
    initialized = true;
  }

  bool cancel() {
#if defined(__unix__)
    int result = aio_cancel(pipe, &tracker);
    switch (result) {
    case -1:
      throw PlatformException("aio_cancel");
    case AIO_NOTCANCELED:
      return false;
    case AIO_ALLDONE:
      status = AsyncStatus::compeleted;
    case AIO_CANCELED:
      status = AsyncStatus::canceled;
      return true;
    default:
      throw Exception("Unexpected result from aio_cancel");
    }
#elif defined(_WIN32)
    if (!CancelIo(file)) {
      throw PlatformException("CancelIo");
    }
    status = AsyncStatus::canceled;
    return true;
#endif
  }
  void update() {
    if (status == AsyncStatus::compeleted) return;
#if defined(__unix__)
    int result = aio_error(&tracker);

    switch (result) {
    case EINPROGRESS:
      status = AsyncStatus::inProgress;
      break;
    case ECANCELED:
      status = AsyncStatus::canceled;
      break;
    case 0: {
      status = AsyncStatus::compeleted;
      ssize_t bytesRead = aio_return(&tracker);
      if (bytesRead < 0) throw PlatformException();
      if (bytesRead > 0) {
        buffer.append(const_cast<const char *>(
                          static_cast<volatile char *>(tracker.aio_buf)),
                      static_cast<std::string::size_type>(bytesRead));
      }
      break;
    }
    default: {
      if (result > 0) {
        throw PlatformException("aio_error", result);
      }
      throw Exception("Unexpected result from aio_error");
    }
    }
#elif defined(_WIN32)
    DWORD bytesRead = 0;
    BOOL result = GetOverlappedResult(file, &tracker, &bytesRead, FALSE);
    if (result) {
      status = AsyncStatus::compeleted;
    } else {
      DWORD error = GetLastError();
      switch (error) {
      case ERROR_OPERATION_ABORTED:
        status = AsyncStatus::canceled;
      case ERROR_IO_INCOMPLETE:
        return;
      default:
        throw PlatformException("GetOverlappedResult", error);
      }
    }
#endif
  }

  bool isCompleted() { return status == AsyncStatus::compeleted; }
  bool isCanceled() { return status == AsyncStatus::canceled; }
  bool isInProgress() { return status == AsyncStatus::inProgress; }
};

} // namespace io

bool readEnd(FileHandle file, std::string &readStr) {
  if (file == PS_INVALID_FILE_HANDLE) return true;

  std::array<char, 4096> buffer;

  while (true) {
#if defined(_WIN32)
    DWORD bytesRead = 0;
    BOOL success =
        ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                 &bytesRead, nullptr);
    if (!success) {
      DWORD error = GetLastError();

      switch (error) {
      case ERROR_BROKEN_PIPE:
      case ERROR_HANDLE_EOF:
        return true;
      case ERROR_OPERATION_ABORTED:
        return false;
      case ERROR_MORE_DATA:
        readStr.append(buffer.data(), bytesRead);
        continue;
      default:
        throw Exception("Failed to read file");
      }
    }

    if (bytesRead == 0) return true;
    readStr.append(buffer.data(), bytesRead);
#elif defined(__unix__)
    ssize_t readSize = read(file, buffer.data(), sizeof(buffer));

    if (readSize > 0) {
      readStr.append(buffer.data(), static_cast<size_t>(readSize));
      continue;
    }

    if (readSize == 0) {
      return true;
    }

    if (errno == EINTR) continue;

    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      return false;
    }

    throw Exception("Failed to read buffer");
#endif
  }
}
void writeEnd(FileHandle file, std::string text) {
  if (file == PS_INVALID_FILE_HANDLE) return;
#if defined(_WIN32)
  DWORD written = 0;
  DWORD totalWritten = 0;
  size_t max = text.size();

  while (totalWritten < max) {
    BOOL success = WriteFile(file, text.data() + totalWritten,
                             max - totalWritten, &written, nullptr);
    if (!success) {
      throw Exception("Failed to write to file");
    }
    if (written == 0) {
      break;
    }
    totalWritten += written;
  }
#elif defined(__unix__)
  size_t totalWritten = 0;

  while (totalWritten < text.size()) {
    ssize_t written =
        write(file, text.data() + totalWritten, text.size() - totalWritten);

    if (written == -1) {
      if (errno == EINTR) continue;

      throw Exception("Failed to write to file");
    }

    if (written == 0) {
      throw Exception("Failed to write to file");
    }

    totalWritten += static_cast<size_t>(written);
  }
#endif
}

bool drainPipe(FileHandle pipeHandle, std::string &strAppend) {
  BufferSize bytesAvailble = peekPipe(pipeHandle);
  if (bytesAvailble == 0) {
    return false;
  }
  if (bytesAvailble > 0) {
    return readEnd(pipeHandle, strAppend);
  }
  return false;
}

void closeFile(FileHandle file) {
#if defined(_WIN32)
  if (!CloseHandle(file)) throw PlatformException("Failed to close file");
#elif defined(__unix__)
  if (close(file) < 0)
    throw PlatformException("Failed to close file " + std::to_string(file));
#endif
}

#if defined(__unix__)
namespace posix {
constexpr short DEFAULT_POLL_EVENTS = POLLIN | POLLHUP | POLLERR | POLLNVAL;
void updateFromPollEvents(ProcessState &state, short reventsOut,
                          short reventsErr) {
  for (short fdIndex = 0; fdIndex < 2; ++fdIndex) {
    bool isStdOut = fdIndex == 0;
    short resultEvents = isStdOut ? reventsOut : reventsErr;
    int fd = isStdOut ? state.properties.descriptors->out
                      : state.properties.descriptors->err;
    if ((resultEvents & POLLNVAL) != 0) {
      continue;
    }
    if ((resultEvents & POLLIN) != 0 || (resultEvents & POLLHUP) != 0) {
      bool isClosed =
          _internals::readEnd(fd, isStdOut ? state.outAppend : state.errAppend);
      if (isClosed && state.exitStatus.has_value()) {
        if (isStdOut) state.closeOut();
        else state.closeErr();
      }
    }
    if ((resultEvents & POLLERR) != 0) {
      throw Exception("Error in pipe");
    }
    if (!state.exitStatus.has_value()) {
      std::optional<int> exitStatus =
          getExitStatus(state.properties.proc, true);

      if (exitStatus.has_value()) {
        state.exitStatus = *exitStatus;
      }
    }
  }
}
} // namespace posix
#elif defined(_WIN32)
namespace windows {
void createNamedPipes(const std::string name, HANDLE &serverHandle,
                      HANDLE &clientHandle, bool inBound) {
  SECURITY_ATTRIBUTES parentAttr{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                 .lpSecurityDescriptor = nullptr,
                                 .bInheritHandle = FALSE};

  SECURITY_ATTRIBUTES childAttr{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                .lpSecurityDescriptor = nullptr,
                                .bInheritHandle = TRUE};
  serverHandle = CreateNamedPipeA(
      name.c_str(), inBound ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0,
      &parentAttr);

  if (serverHandle == INVALID_HANDLE_VALUE) {
    throw PlatformException("CreateNamedPipeA failed");
  }

  clientHandle =
      CreateFileA(name.c_str(), inBound ? GENERIC_WRITE : GENERIC_READ, 0,
                  &childAttr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);

  if (clientHandle == INVALID_HANDLE_VALUE) {
    throw PlatformException("CreateFileA failed");
  }
}

std::string genUUID() {
  UUID uuid;
  RPC_STATUS status = UuidCreate(&uuid);
  char *str;
  UuidToStringA(&uuid, (RPC_CSTR *)&str);
  std::string result(str);
  RpcStringFreeA((RPC_CSTR *)&str);
  return result;
}

std::string quoteCommandLineArguments(std::vector<std::string> arguments) {
  std::string result;
  for (size_t index = 0; index < arguments.size(); index++) {
    std::string arg = arguments[index];
    if (arg.empty()) continue;
    if (index > 0) result.push_back(' ');
    if (arg.find_first_of(" \t\n\v\"") == std::string::npos) {
      result.append(arg);
      continue;
    }
    result.push_back('\"');
    size_t backslashes = 0;
    for (size_t index = 0; index < arg.size(); index++) {
      if (arg[index] == '\\') {
        backslashes++;
      } else {
        if (arg[index] == '\"') {
          result.append(backslashes * 2 + 1, '\\');
        }
        backslashes = 0;
      }
      result.push_back(arg[index]);
    }
    result.push_back('\"');
  }
  return result;
}

void updateProcState(ProcessState &state) {
  AsyncProperties::AsyncDescriptors &decriptors =
      state.properties.descriptors.value();
  std::optional<int> exitStatus = getExitStatus(state.properties.proc);
  if (exitStatus.has_value()) {
    state.exitStatus = *exitStatus;
  }
  if (!state.isOutClosed() && drainPipe(decriptors.out, state.outAppend) &&
      state.exitStatus.has_value())
    state.closeOut();
  if (!state.isErrClosed() && drainPipe(decriptors.err, state.errAppend) &&
      state.exitStatus.has_value())
    state.closeErr();
}

} // namespace windows
#endif
} // namespace _internals

namespace platform_utils {
ErrorNum getLastError() {
#if defined(_WIN32)
  return GetLastError();
#elif defined(__unix__)
  return errno;
#endif
}

std::string getErrorMessage(ErrorNum error) {
#if defined(_WIN32)
  std::string errorString;
  if (error == 0) {
    return "";
  }

  LPSTR messageBuffer = nullptr;
  DWORD messageSize = FormatMessageA(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      NULL, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      (LPSTR)&messageBuffer, 0, NULL);

  if (messageSize == 0) return std::format("Unknown error: {}", error);

  errorString = std::string(messageBuffer, messageSize);
  LocalFree(messageBuffer);
  return errorString;
#elif defined(__unix__)
  if (error == 0) return "";

  return strerror(error);
#endif
}
} // namespace platform_utils

namespace logging {

std::string TextStyle::wrap(std::string text) {
  if (!backgoround && !foreground && effects.empty()) return text;
  std::string result;
  const std::string ansiPrefix = "\x1B[";
  result += ansiPrefix;
  std::vector<std::string> adding;
  for (const auto &effect : effects) {
    adding.push_back(std::to_string(std::to_underlying(effect)));
  }

  if (foreground)
    adding.push_back(std::to_string(std::to_underlying(*foreground)));
  if (backgoround)
    adding.push_back(std::to_string(std::to_underlying(*backgoround)));
  result +=
      (adding | std::views::join_with(';') | std::ranges::to<std::string>());

  result += "m";
  result += text + ansiPrefix + "0m";

  return result;
}

std::map<LogLevel, TextStyle> Logger::styles = {
    {LogLevel::debug,
     TextStyle{
         .foreground = ForeGroundColor::brightBlue,
     }},
    {LogLevel::info, TextStyle{.foreground = ForeGroundColor::brightCyan}},
    {LogLevel::warning, TextStyle{.foreground = ForeGroundColor::brightYellow}},
    {LogLevel::error, TextStyle{.foreground = ForeGroundColor::brightRed}},
};

LogLevel Logger::defaultLogLevel = LogLevel::info;

std::string Logger::_getLeading(LogLevel level) const {
  std::stringstream result;
  auto now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  result << std::put_time(std::localtime(&now), "%F %T");

  std::string_view logName;
  switch (level) {
  case LogLevel::debug:
    logName = "debug";
    break;
  case LogLevel::info:
    logName = "info";
    break;
  case LogLevel::warning:
    logName = "warning";
    break;
  case LogLevel::error:
    logName = "error";
    break;
  }

  result << " " << styles.at(level).wrap(std::format("[{}]", logName));
  return result.str();
}

extern const Logger logger = Logger();

} // namespace logging

// ******************
// Exception
// ******************
Exception::Exception(std::string message)
    : message(std::move(message)), whatStr(this->message) {};

PlatformException::PlatformException(std::string message, ErrorNum error)
    : Exception(std::move(message)), error(error) {
  errorText = platform_utils::getErrorMessage(this->error);
  whatStr = std::format("{}:\nerror num: {}\nerror text:\n{}", this->message,
                        this->error, errorText);
};

ProcessKilledException::ProcessKilledException(int signal)
    : Exception(std::format("Process killed with signal {}", signal)) {}

const char *Exception::what() const throw() { return whatStr.c_str(); }

// ******************
// Command
// ******************
Command::Command() {}
Command::Command(std::initializer_list<std::string> array) : array(array) {}
Command::Command(std::vector<std::string> array) : array(std::move(array)) {}

template <typename... Args>
  requires(std::constructible_from<std::string, Args &&> && ...)
void Command::append(Args &&...values) {
  (array.push_back(std::forward<Args>(values)), ...);
}

void Command::append(std::initializer_list<std::string> values) {
  array.insert(array.end(), values.begin(), values.end());
}

void Command::append(std::vector<std::string> &iterable) {
  array.insert(array.end(), iterable.begin(), iterable.end());
}

Command &Command::operator+=(const Command &other) {
  if (this == &other) {
    auto copy = array;
    array.insert(array.end(), copy.begin(), copy.end());
  } else {
    array.insert(array.end(), other.array.begin(), other.array.end());
  }

  return *this;
}

Command Command::operator+(const Command &other) {
  Command result = *this;
  result += other;
  return result;
}

std::string Command::join() {
  return array | std::views::join_with(' ') | std::ranges::to<std::string>();
}

AsyncProperties Command::runAsync(RunOptions options) {
#if defined(_WIN32)
  HANDLE childStdInRead = nullptr;
  HANDLE childStdInWrite = nullptr;

  HANDLE childStdOutRead = nullptr;
  HANDLE childStdOutWrite = nullptr;

  HANDLE childStdErrRead = nullptr;
  HANDLE childStdErrWrite = nullptr;

  if (options.redirectIn) {
    _internals::windows::createNamedPipes(
        std::format(R"(\\.\pipe\In-{}-{})", array[0],
                    _internals::windows::genUUID()),
        childStdInWrite, childStdInRead, false);
  }

  if (options.redirect) {
    _internals::windows::createNamedPipes(
        std::format(R"(\\.\pipe\Out-{}-{})", array[0],
                    _internals::windows::genUUID()),
        childStdOutRead, childStdOutWrite, true);
    _internals::windows::createNamedPipes(
        std::format(R"(\\.\pipe\Err-{}-{})", array[0],
                    _internals::windows::genUUID()),
        childStdErrRead, childStdErrWrite, true);
  }

  PROCESS_INFORMATION piProcInfo;
  ZeroMemory(&piProcInfo, sizeof(PROCESS_INFORMATION));
  STARTUPINFO siStartInfo;
  ZeroMemory(&siStartInfo, sizeof(STARTUPINFO));

  siStartInfo.cb = sizeof(STARTUPINFO);
  siStartInfo.hStdError =
      options.redirect ? childStdErrWrite : GetStdHandle(STD_ERROR_HANDLE);
  siStartInfo.hStdOutput =
      options.redirect ? childStdOutWrite : GetStdHandle(STD_OUTPUT_HANDLE);
  siStartInfo.hStdInput =
      options.redirectIn ? childStdInRead : GetStdHandle(STD_INPUT_HANDLE);
  siStartInfo.dwFlags |= STARTF_USESTDHANDLES;

  std::string quoted = _internals::windows::quoteCommandLineArguments(array);

  if (options.redirectIn) {
    _internals::writeEnd(childStdInWrite, options.in);
    CloseHandle(childStdInWrite);
  }
  BOOL bSuccess = CreateProcessA(NULL, quoted.data(), NULL, NULL, TRUE, 0, NULL,
                                 NULL, &siStartInfo, &piProcInfo);

  if (!bSuccess) {
    throw PlatformException("failed to create a child process");
  }

  CloseHandle(piProcInfo.hThread);
  if (options.redirectIn) CloseHandle(childStdInRead);
  if (options.redirect) {
    CloseHandle(childStdOutWrite);
    CloseHandle(childStdErrWrite);
  }

  return AsyncProperties{
      .proc = piProcInfo.hProcess,
      .descriptors =
          options.redirect
              ? AsyncProperties::AsyncDescriptors{.out = childStdOutRead,
                                                  .err = childStdErrRead}
              : std::optional<AsyncProperties::AsyncDescriptors>{}};
#elif defined(__unix__)
  int fdOut[2] = {PS_INVALID_FILE_HANDLE, PS_INVALID_FILE_HANDLE};
  int fdErr[2] = {PS_INVALID_FILE_HANDLE, PS_INVALID_FILE_HANDLE};
  int fdIn[2] = {PS_INVALID_FILE_HANDLE, PS_INVALID_FILE_HANDLE};
  int pid = 0;
  const bool redirect = options.redirect;
  const bool redirectIn = options.redirectIn;
  try {
    if (redirectIn)
      if (pipe(fdIn) == PS_INVALID_FILE_HANDLE)
        throw Exception("Failed to create stdin pipe");

    if (redirect && pipe(fdOut) == PS_INVALID_FILE_HANDLE) {
      if (redirectIn) {
        close(fdIn[0]);
        close(fdIn[1]);
      }
      throw Exception("Failed to create stdout pipe");
    }

    if (redirect && pipe(fdErr) == PS_INVALID_FILE_HANDLE) {
      close(fdIn[0]);
      close(fdIn[1]);

      throw Exception("Failed to create stderr pipe");
    }

    pid = fork();
    if (pid < 0) {
      if (redirectIn) {
        close(fdIn[0]);
        close(fdIn[1]);
      }
      if (redirect) {
        close(fdOut[0]);
        close(fdOut[1]);
        close(fdErr[0]);
        close(fdErr[1]);
      }
      throw Exception("Failed to fork child");
    }
    if (pid == 0) {
      if (redirectIn) {
        close(fdIn[1]);
      }
      if (redirect) {
        close(fdOut[0]);
        close(fdErr[0]);
      }
      std::vector<char *> args =
          array | std::views::transform([](const std::string &element) {
            return const_cast<char *>(element.data());
          }) |
          std::ranges::to<std::vector>();
      args.push_back(nullptr);
      if (redirectIn) {
        dup2(fdIn[0], STDIN_FILENO);
        close(fdIn[0]);
      }
      if (redirect) {
        dup2(fdOut[1], STDOUT_FILENO);
        close(fdOut[1]);
        dup2(fdErr[1], STDERR_FILENO);
        close(fdErr[1]);
      }
      int result = execvp(args[0], args.data());
      perror("execvp");
      exit(1);
    }
    if (redirectIn) {
      close(fdIn[0]);
      _internals::writeEnd(fdIn[1], options.in);
      close(fdIn[1]);
    }
    if (redirect) {
      close(fdOut[1]);
      close(fdErr[1]);
    }
  } catch (...) {
    if (redirectIn) {
      close(fdIn[0]);
      close(fdIn[1]);
    }
    if (redirect) {
      close(fdOut[0]);
      close(fdOut[1]);
      close(fdErr[0]);
      close(fdErr[1]);
    }
    throw;
  }
  return AsyncProperties{
      .proc = pid,
      .descriptors = redirect
                         ? AsyncProperties::AsyncDescriptors{.out = fdOut[0],
                                                             .err = fdErr[0]}
                         : std::optional<AsyncProperties::AsyncDescriptors>{}};
#endif
}

ProcessResult Command::wait(AsyncProperties properties) {
  ProcessState state = {.properties = properties};
#if defined(_WIN32)
  while (true) {
    _internals::windows::updateProcState(state);
    if (state.isDrainedAndFinished()) break;
  }
  CloseHandle(properties.proc);
#elif defined(__unix__)
  std::array<pollfd, 2> pollfds = {
      pollfd{.fd = properties.descriptors->out,
             .events = _internals::posix::DEFAULT_POLL_EVENTS},
      pollfd{.fd = properties.descriptors->err,
             .events = _internals::posix::DEFAULT_POLL_EVENTS}};
  while (true) {
    int result = poll(pollfds.data(), pollfds.size(), 10);
    if (result < 0) {
      switch (errno) {
      case EINTR: {
        continue;
      }
      default: {
        throw Exception("Failed to poll");
      }
      }
    }
    _internals::posix::updateFromPollEvents(state, pollfds[0].revents,
                                            pollfds[1].revents);
    if (state.isDrainedAndFinished()) break;
  }
#endif
  return {.exitStatus = state.exitStatus.value(),
          .out = std::move(state.outAppend),
          .err = std::move(state.errAppend)};
}

ProcessResult Command::run(RunOptions options) {
  return wait(runAsync(options));
};

// ******************
// ProcessState
// ******************

bool ProcessState::isOutClosed() {
  return properties.descriptors->out == PS_INVALID_FILE_HANDLE;
}
void ProcessState::closeOut() {
  _internals::closeFile(properties.descriptors->out);
  properties.descriptors->out = PS_INVALID_FILE_HANDLE;
}

void ProcessState::closeProc() {
  _internals::closeFile(properties.proc);
  properties.proc = PS_INVALID_FILE_HANDLE;
}

bool ProcessState::isErrClosed() {
  return properties.descriptors->err == PS_INVALID_FILE_HANDLE;
}
void ProcessState::closeErr() {
  _internals::closeFile(properties.descriptors->err);
  properties.descriptors->err = PS_INVALID_FILE_HANDLE;
}

bool ProcessState::isDrainedAndFinished() {
  return exitStatus.has_value() && (!properties.descriptors.has_value() ||
                                    (isOutClosed() && isErrClosed()));
}

// ******************
// Free Functions
// ******************

std::optional<int> getExitStatus(ProcHandle proc, bool async) {
#if defined(_WIN32)
  if (proc == PS_INVALID_FILE_HANDLE) {
    throw Exception("Invalid process handle");
  }

  DWORD result = WaitForSingleObject(proc, async ? 0 : INFINITE);

  switch (result) {
  case WAIT_FAILED:
    throw PlatformException("Failed to wait for process");

  case WAIT_TIMEOUT:
    return std::nullopt;

  case WAIT_OBJECT_0: {
    DWORD exitStatus;
    if (!GetExitCodeProcess(proc, &exitStatus))
      throw PlatformException("Failed to get process exit status");

    return static_cast<int>(exitStatus);
  }

  default:
    throw Exception("Unexpected result from WaitForSingleObject");
  }
#elif defined(__unix__)
  int waitStatus = 0;
  pid_t result = waitpid(proc, &waitStatus, async ? WNOHANG : 0);
  if (result < 0) {
    if (errno == EINTR || errno == ECHILD) return std::nullopt;
    throw Exception(
        std::format("Failed to wait for process, err : {}", strerror(errno)));
  }
  if (async && result == 0) {
    return std::nullopt;
  }
  if (WIFEXITED(waitStatus)) {
    return WEXITSTATUS(waitStatus);
  }
  if (WIFSIGNALED(waitStatus)) {
    throw(ProcessKilledException(WTERMSIG(waitStatus)));
  }
  return std::nullopt;
#endif
}

void pollProcStates(std::vector<ProcessState> &states, int timeout) {
#if defined(_WIN32)
  while (true) {
    bool finished = true;
    for (size_t index = 0; index < states.size(); ++index) {
      ProcessState &state = states[index];
      if (state.isDrainedAndFinished()) continue;
      finished = false;
      _internals::windows::updateProcState(state);
      if (state.isDrainedAndFinished()) {
        state.closeProc();
      }
    }
    if (finished) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(timeout));
  }
#elif defined(__unix__)
  if (states.empty()) return;
  std::vector<pollfd> pollfds;
  for (size_t index = 0; index < states.size(); ++index) {
    ProcessState &state = states[index];
    if ((state.exitStatus.has_value() && state.isOutClosed() &&
         state.isErrClosed()))
      continue;
    pollfds.push_back(
        {.fd = state.isOutClosed() ? -1 : state.properties.descriptors->out,
         .events = _internals::posix::DEFAULT_POLL_EVENTS});

    pollfds.push_back(
        {.fd = state.isErrClosed() ? -1 : state.properties.descriptors->err,
         .events = _internals::posix::DEFAULT_POLL_EVENTS});
  }
  while (true) {
    bool finished = true;
    int result = poll(pollfds.data(), pollfds.size(), timeout);
    if (result < 0) {
      if (errno == EINTR) continue;
      throw Exception("Failed to poll");
    }
    for (int procIndex = 0; procIndex < states.size(); ++procIndex) {
      ProcessState &state = states[procIndex];
      if (state.isDrainedAndFinished()) continue;
      finished = false;
      _internals::posix::updateFromPollEvents(
          state, pollfds[procIndex * 2].revents,
          pollfds[procIndex * 2 + 1].revents);
    }
    if (finished) break;
  }
#endif
}

void pollProcStatesAsyncRead(
    std::vector<ProcessState> &states, int timeout = 10,
    std::function<void(std::string log, bool isStdErr)> onLog = {}) {
  std::vector<std::optional<_internals::io::AsyncReadState>> readStates;
  for (auto &state : states) {
    if (state.properties.descriptors) {
      readStates.push_back({state.properties.descriptors->out});
      readStates.push_back({state.properties.descriptors->err});

    } else {
      readStates.push_back(std::nullopt);
      readStates.push_back(std::nullopt);
    }
  }
  while (true) {
    bool finished = true;
    for (size_t index = 0; index < states.size(); ++index) {
      ProcessState &state = states[index];
      if (!state.isDrainedAndFinished()) {
        finished = false;
        if (!state.exitStatus.has_value()) {
          state.exitStatus = getExitStatus(state.properties.proc);
        }
        if (state.properties.descriptors) {
          auto &outState = readStates[index * 2].value();
          auto &errState = readStates[index * 2 + 1].value();

          if (!state.isOutClosed()) {
            if (!outState.initialized) outState.initialize();
            outState.update();
            if (outState.isCanceled()) throw Exception("out read was canceled");
            if (outState.isCompleted()) {
              state.outAppend.append(outState.buffer, outState.readSize);
              if (onLog)
                onLog(std::string(outState.buffer, outState.readSize), false);
              if (state.exitStatus) state.closeOut();
              else outState.reset();
            }
          }
          if (!state.isErrClosed()) {
            if (!errState.initialized) errState.initialize();
            errState.update();
            if (errState.isCanceled()) throw Exception("err read was canceled");
            if (errState.isCompleted()) {
              state.errAppend.append(errState.buffer, errState.readSize);
              if (onLog)
                onLog(std::string(errState.buffer, errState.readSize), true);
              if (state.exitStatus) state.closeErr();
              else errState.reset();
            }
          }
        }
      }
    }
    if (finished) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(timeout));
  }
}

std::vector<ProcessResult> waitAll(std::vector<AsyncProperties> properties) {
  if (properties.empty()) return {};
  std::vector<ProcessState> processStates =
      properties |
      std::views::transform(
          [](AsyncProperties &procProperties) -> ProcessState {
            return ProcessState{.properties = procProperties};
          }) |
      std::ranges::to<std::vector>();
  pollProcStatesAsyncRead(processStates);
  std::vector<ProcessResult> results;
  for (size_t index = 0; index < processStates.size(); ++index) {
    ProcessState &state = processStates[index];
    results.push_back({.exitStatus = state.exitStatus.value(),
                       .out = std::move(state.outAppend),
                       .err = std::move(state.errAppend)});
  }
  return results;
}

std::vector<ProcessResult> runAll(std::vector<Command> commands,
                                  RunOptions options) {
  if (commands.empty()) return {};
  return waitAll(
      commands |
      std::views::transform([options](Command &commands) -> AsyncProperties {
        return commands.runAsync(std::move(options));
      }) |
      std::ranges::to<std::vector>());
}

} // namespace nas
