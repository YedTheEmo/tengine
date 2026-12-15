#include "tengine/CLI/Process/Process.h"

#include "Interrupt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#endif

namespace tengine::cli {
struct Process::Impl {
  ProcessResult Result;
  std::thread Reader;
  std::mutex Mutex;
  std::function<void(const std::string &)> OnOutput;
  Error ReadFailure;
  Error CloseFailure;
  std::atomic<bool> Exited{false};
  bool Done = true;
  bool Closed = false;
#ifdef _WIN32
  HANDLE Child = nullptr;
  HANDLE Pipe = nullptr;
  HANDLE Job = nullptr;
  bool JobAssigned = false;
#else
  pid_t Child = -1;
  int Pipe = -1;
  bool OwnGroup = true;
#endif
  void read() {
    try {
      std::array<char, 8192> Buffer;
      std::optional<std::chrono::steady_clock::time_point> DrainStarted;
      for (;;) {
        // Limit draining after exit; descendants may still hold the pipe open.
        if (Exited.load(std::memory_order_acquire)) {
          const auto Now = std::chrono::steady_clock::now();
          if (!DrainStarted)
            DrainStarted = Now;
          if (Now - *DrainStarted >= std::chrono::milliseconds(250))
            break;
        }
#ifdef _WIN32
        DWORD Available = 0;
        if (!PeekNamedPipe(Pipe, nullptr, 0, nullptr, &Available, nullptr)) {
          if (GetLastError() != ERROR_BROKEN_PIPE)
            throw std::runtime_error("process output read failed");
          break;
        }
        if (!Available) {
          if (DrainStarted)
            break;
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
          continue;
        }
        DWORD Count = 0;
        const auto Requested =
            std::min(Available, static_cast<DWORD>(Buffer.size()));
        if (!ReadFile(Pipe, Buffer.data(), Requested, &Count, nullptr)) {
          if (GetLastError() != ERROR_BROKEN_PIPE)
            throw std::runtime_error("process output read failed");
          break;
        }
#else
        pollfd Descriptor{Pipe, POLLIN, 0};
        const auto Ready = ::poll(&Descriptor, 1, DrainStarted ? 0 : 20);
        if (Ready < 0 && errno == EINTR)
          continue;
        if (Ready < 0 || (Descriptor.revents & POLLNVAL))
          throw std::runtime_error("process output polling failed");
        if (!Ready) {
          if (DrainStarted)
            break;
          continue;
        }
        auto Count = ::read(Pipe, Buffer.data(), Buffer.size());
        if (Count < 0 && errno == EINTR)
          continue;
        if (Count < 0)
          throw std::runtime_error("process output read failed");
#endif
        if (!Count)
          break;
        std::string Text(Buffer.data(), static_cast<size_t>(Count));
        if (OnOutput)
          OnOutput(Text);
        std::lock_guard Lock(Mutex);
        constexpr size_t Limit = 16 * 1024 * 1024;
        Result.Output.append(
            Text.data(), std::min(Text.size(), Limit - Result.Output.size()));
      }
    } catch (const std::exception &Exception) {
      std::lock_guard Lock(Mutex);
      ReadFailure = makeError(Exception.what());
    } catch (...) {
      std::lock_guard Lock(Mutex);
      ReadFailure = makeError("tengine: process output callback failed");
    }
  }
};

Process::Process(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Process::~Process() {
  try {
    close();
  } catch (...) {
    // TODO: ADD LOGGING
  }
}

Error Process::close() {
  if (State->Closed)
    return State->CloseFailure;
  if (State->Reader.joinable() &&
      State->Reader.get_id() == std::this_thread::get_id())
    return makeError(
        "tengine: process cannot be closed from its output callback");
  auto Record = [&](Error Failure) {
    if (!Failure)
      return;
    State->CloseFailure = State->CloseFailure
                              ? makeError(State->CloseFailure.toString() +
                                          "; " + Failure.toString())
                              : std::move(Failure);
  };
  if (!State->Done) {
    auto StopFailure = terminate();
    Record(StopFailure);
#ifdef _WIN32
    if (State->Child) {
      if (WaitForSingleObject(State->Child, StopFailure ? 0 : INFINITE) !=
          WAIT_OBJECT_0) {
        Record(makeError("tengine: cannot reap child process"));
      } else {
        DWORD Code = 0;
        if (!GetExitCodeProcess(State->Child, &Code))
          Record(makeError("tengine: cannot read child exit code"));
        State->Result.ExitCode = static_cast<int>(Code);
      }
    }
#else
    if (State->Child > 0) {
      int Status = 0;
      pid_t Result;
      do {
        Result = waitpid(State->Child, &Status, StopFailure ? WNOHANG : 0);
      } while (Result < 0 && errno == EINTR);
      if (Result < 0 && errno != ECHILD)
        Record(makeError("tengine: cannot reap child process"));
      if (!Result)
        Record(makeError("tengine: child process did not stop"));
      if (Result > 0)
        State->Result.ExitCode =
            WIFEXITED(Status) ? WEXITSTATUS(Status) : 128 + WTERMSIG(Status);
    }
#endif
    State->Done = true;
  }
  State->Exited.store(true, std::memory_order_release);
  if (State->Reader.joinable())
    State->Reader.join();
  {
    std::lock_guard Lock(State->Mutex);
    Record(State->ReadFailure);
  }
#ifdef _WIN32
  for (auto *Handle : {&State->Pipe, &State->Child, &State->Job}) {
    if (*Handle && !CloseHandle(*Handle))
      Record(makeError("tengine: cannot close process handle"));
    *Handle = nullptr;
  }
#else
  if (State->Pipe >= 0 && ::close(State->Pipe) < 0)
    Record(makeError("tengine: cannot close process output pipe"));
  State->Pipe = -1;
#endif
  State->Closed = true;
  return State->CloseFailure;
}

#ifdef _WIN32
namespace {
struct HandleCloser {
  void operator()(void *Handle) const {
    if (Handle && Handle != INVALID_HANDLE_VALUE)
      CloseHandle(Handle);
  }
};

struct AttributeCloser {
  void operator()(LPPROC_THREAD_ATTRIBUTE_LIST List) const {
    if (List)
      DeleteProcThreadAttributeList(List);
  }
};
} // namespace

static std::wstring wide(const std::string &ArgumentText) {
  if (ArgumentText.empty())
    return {};
  auto CharacterCount =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ArgumentText.data(),
                          static_cast<int>(ArgumentText.size()), nullptr, 0);
  if (!CharacterCount)
    throw std::runtime_error("invalid UTF-8 process argument");
  std::wstring WideText(CharacterCount, L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ArgumentText.data(),
                      static_cast<int>(ArgumentText.size()), WideText.data(),
                      CharacterCount);
  return WideText;
}

static std::wstring quote(const std::wstring &ArgumentText) {
  std::wstring WideText = L"\"";
  size_t BackslashCount = 0;
  for (wchar_t Character : ArgumentText) {
    if (Character == L'\\') {
      ++BackslashCount;
      continue;
    }
    WideText.append(Character == L'"' ? BackslashCount * 2 + 1 : BackslashCount,
                    L'\\');
    BackslashCount = 0;
    WideText += Character;
  }
  WideText.append(BackslashCount * 2, L'\\');
  return WideText + L'"';
}
#endif

Expected<std::unique_ptr<Process>>
Process::start(const ProcessOptions &Options) {
  try {
    if (Options.Program.empty())
      return makeError("tengine: process program is required");
    auto ProcessState = std::make_unique<Impl>();
    ProcessState->OnOutput = Options.OnOutput;
    auto ChildProcess =
        std::unique_ptr<Process>(new Process(std::move(ProcessState)));
    ChildProcess->State->Done = true;
#ifdef _WIN32
    HANDLE Write = nullptr;
    SECURITY_ATTRIBUTES Security{sizeof(Security), nullptr, TRUE};
    if (!CreatePipe(&ChildProcess->State->Pipe, &Write, &Security, 0))
      return makeError("tengine: cannot create process pipe");
    std::unique_ptr<void, HandleCloser> WriteOwner(Write);
    SetHandleInformation(ChildProcess->State->Pipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE Input =
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &Security, OPEN_EXISTING, 0, nullptr);
    if (Input == INVALID_HANDLE_VALUE)
      return makeError("tengine: cannot create child input handle");
    std::unique_ptr<void, HandleCloser> InputOwner(Input);
    std::unique_ptr<void, HandleCloser> ErrorOwner;
    HANDLE ErrorOutput = Write;
    if (Options.IO == ProcessIO::Inherit) {
      auto Duplicate = [](DWORD Stream) {
        HANDLE Result = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), GetStdHandle(Stream),
                             GetCurrentProcess(), &Result, 0, TRUE,
                             DUPLICATE_SAME_ACCESS))
          throw std::runtime_error("cannot inherit terminal handle");
        return Result;
      };
      WriteOwner.reset(Duplicate(STD_OUTPUT_HANDLE));
      InputOwner.reset(Duplicate(STD_INPUT_HANDLE));
      ErrorOwner.reset(Duplicate(STD_ERROR_HANDLE));
      Write = WriteOwner.get();
      Input = InputOwner.get();
      ErrorOutput = ErrorOwner.get();
      CloseHandle(ChildProcess->State->Pipe);
      ChildProcess->State->Pipe = nullptr;
    }
    STARTUPINFOEXW Startup{};
    Startup.StartupInfo.cb = sizeof(Startup);
    Startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    Startup.StartupInfo.hStdOutput = Write;
    Startup.StartupInfo.hStdError = ErrorOutput;
    Startup.StartupInfo.hStdInput = Input;
    SIZE_T Bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &Bytes);
    std::vector<std::byte> Attributes(Bytes);
    Startup.lpAttributeList =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Attributes.data());
    HANDLE Inherit[] = {Write, Input, ErrorOutput};
    const size_t InheritSize =
        Options.IO == ProcessIO::Inherit ? sizeof(Inherit) : 2 * sizeof(HANDLE);
    bool Ready = InitializeProcThreadAttributeList(Startup.lpAttributeList, 1,
                                                   0, &Bytes) != 0;
    std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST, AttributeCloser>
        AttributeOwner(Ready ? Startup.lpAttributeList : nullptr);
    if (!Ready || !UpdateProcThreadAttribute(Startup.lpAttributeList, 0,
                                             PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                             static_cast<void *>(Inherit),
                                             InheritSize, nullptr, nullptr)) {
      return makeError("tengine: cannot prepare process handle inheritance");
    }
    auto Program = Options.Program.wstring();
    if (!Options.Program.has_parent_path()) {
      std::vector<wchar_t> Found(32768);
      const auto Length =
          SearchPathW(nullptr, Program.c_str(), L".exe",
                      static_cast<DWORD>(Found.size()), Found.data(), nullptr);
      if (!Length || Length >= Found.size())
        return makeError("tengine: executable not found: " +
                         Options.Program.string());
      Program.assign(Found.data(), Length);
    }
    std::wstring Command = quote(Program);
    for (const auto &A : Options.Arguments)
      Command += L" " + quote(wide(A));
    const auto Directory = Options.WorkingDirectory.wstring();
    PROCESS_INFORMATION Info{};
    const bool Created =
        CreateProcessW(
            Program.c_str(), Command.data(), nullptr, nullptr, TRUE,
            (Options.IO == ProcessIO::Capture ? CREATE_NO_WINDOW : 0) |
                CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
            nullptr, Directory.empty() ? nullptr : Directory.c_str(),
            &Startup.StartupInfo, &Info) != 0;
    if (!Created)
      return makeError("tengine: cannot start process: " +
                       std::to_string(GetLastError()));
    ChildProcess->State->Child = Info.hProcess;
    ChildProcess->State->Done = false;
    if (Options.IO == ProcessIO::Capture) {
      ChildProcess->State->Job = CreateJobObjectW(nullptr, nullptr);
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
      Limits.BasicLimitInformation.LimitFlags =
          JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      if (!ChildProcess->State->Job ||
          !SetInformationJobObject(ChildProcess->State->Job,
                                   JobObjectExtendedLimitInformation, &Limits,
                                   sizeof(Limits)) ||
          !AssignProcessToJobObject(ChildProcess->State->Job, Info.hProcess)) {
        CloseHandle(Info.hThread);
        return makeError("tengine: cannot create owned process job");
      }
      ChildProcess->State->JobAssigned = true;
    }
    if (ResumeThread(Info.hThread) == static_cast<DWORD>(-1)) {
      CloseHandle(Info.hThread);
      return makeError("tengine: cannot resume process");
    }
    CloseHandle(Info.hThread);
#else
    int Pipes[2], Errors[2];
    if (::pipe(Pipes) != 0)
      return makeError("tengine: cannot create process pipe");
    if (::pipe(Errors) != 0) {
      ::close(Pipes[0]);
      ::close(Pipes[1]);
      return makeError("tengine: cannot create exec status pipe");
    }
    if (fcntl(Errors[1], F_SETFD, FD_CLOEXEC) < 0) {
      ::close(Pipes[0]);
      ::close(Pipes[1]);
      ::close(Errors[0]);
      ::close(Errors[1]);
      return makeError("tengine: cannot prepare exec status pipe");
    }
    std::string Program = Options.Program.string();
    std::string Directory = Options.WorkingDirectory.string();
    std::vector<std::string> Storage{Program};
    Storage.insert(Storage.end(), Options.Arguments.begin(),
                   Options.Arguments.end());
    std::vector<char *> Args;
    for (auto &A : Storage)
      Args.push_back(A.data());
    Args.push_back(nullptr);
    auto PID = ::fork();
    if (!PID) {
      ::close(Pipes[0]);
      ::close(Errors[0]);
      if (Options.IO == ProcessIO::Capture)
        setpgid(0, 0);
      int Error = 0;
      if ((!Directory.empty() && ::chdir(Directory.c_str()) != 0) ||
          (Options.IO == ProcessIO::Capture &&
           (dup2(Pipes[1], STDOUT_FILENO) < 0 ||
            dup2(Pipes[1], STDERR_FILENO) < 0)))
        Error = errno;
      ::close(Pipes[1]);
      if (!Error) {
        execvp(Program.c_str(), Args.data());
        Error = errno;
      }
      ::write(Errors[1], &Error, sizeof(Error));
      _exit(127);
    }
    ::close(Pipes[1]);
    ::close(Errors[1]);
    if (PID < 0) {
      ::close(Pipes[0]);
      ::close(Errors[0]);
      return makeError("tengine: cannot fork process");
    }
    ChildProcess->State->Child = PID;
    if (Options.IO == ProcessIO::Capture)
      ChildProcess->State->Pipe = Pipes[0];
    else
      ::close(Pipes[0]);
    ChildProcess->State->Done = false;
    ChildProcess->State->OwnGroup = Options.IO == ProcessIO::Capture;
    if (ChildProcess->State->OwnGroup)
      setpgid(PID, PID);
    int ExecError = 0;
    ssize_t Count;
    do {
      Count = ::read(Errors[0], &ExecError, sizeof(ExecError));
    } while (Count < 0 && errno == EINTR);
    ::close(Errors[0]);
    if (Count != 0)
      return makeError("tengine: cannot execute process: " +
                       std::string(std::strerror(ExecError)));
#endif
    ChildProcess->State->Done = false;

    // Drain output concurrently so a full pipe cannot block the child.
    if (Options.IO == ProcessIO::Capture)
      ChildProcess->State->Reader = std::thread(
          [ProcessState = ChildProcess->State.get()] { ProcessState->read(); });
    return ChildProcess;
  } catch (const std::exception &Exception) {
    return makeError(Exception.what());
  }
}

Expected<std::optional<ProcessResult>> Process::poll() {
  if (State->Closed)
    if (State->CloseFailure)
      return State->CloseFailure;
  if (State->Closed)
    return std::optional<ProcessResult>{State->Result};
  bool Broken = false;
  {
    std::lock_guard Lock(State->Mutex);
    Broken = static_cast<bool>(State->ReadFailure);
  }
  if (Broken && !State->Done)
    if (auto Failure = terminate())
      return Failure;
  if (!State->Done) {
#ifdef _WIN32
    const auto Status = WaitForSingleObject(State->Child, 0);
    if (Status == WAIT_TIMEOUT)
      return std::optional<ProcessResult>{};
    if (Status != WAIT_OBJECT_0)
      return makeError("tengine: cannot observe process");
    DWORD Code = 0;
    if (!GetExitCodeProcess(State->Child, &Code))
      return makeError("tengine: cannot read process exit code");
    State->Result.ExitCode = static_cast<int>(Code);
    if (State->Job) {
      CloseHandle(State->Job);
      State->Job = nullptr;
    }
#else
    int Status = 0;
    auto Result = waitpid(State->Child, &Status, WNOHANG);
    if (!Result || (Result < 0 && errno == EINTR))
      return std::optional<ProcessResult>{};
    if (Result < 0)
      return makeError("tengine: cannot observe process");
    State->Result.ExitCode =
        WIFEXITED(Status) ? WEXITSTATUS(Status) : 128 + WTERMSIG(Status);
    if (State->OwnGroup)
      kill(-State->Child, SIGKILL);
#endif
    State->Done = true;
    State->Exited.store(true, std::memory_order_release);
    if (State->Reader.joinable())
      State->Reader.join();
  }
  std::lock_guard Lock(State->Mutex);
  if (State->ReadFailure)
    return State->ReadFailure;
  return std::optional<ProcessResult>{State->Result};
}

Expected<ProcessResult> Process::wait() {
  for (;;) {
    auto Result = poll();
    if (!Result)
      return Result.takeError();
    if (*Result)
      return std::move(**Result);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

Error Process::terminate() {
  if (State->Done || State->Closed)
    return Error::success();
#ifdef _WIN32
  if ((!State->JobAssigned || !State->Job ||
       !TerminateJobObject(State->Job, 1)) &&
      !TerminateProcess(State->Child, 1)) {
    if (WaitForSingleObject(State->Child, 0) != WAIT_OBJECT_0)
      return makeError("tengine: cannot terminate child process");
  }
#else
  if (kill(State->OwnGroup ? -State->Child : State->Child, SIGKILL) != 0 &&
      errno != ESRCH)
    return makeError("tengine: cannot terminate child process");
#endif
  return Error::success();
}

Expected<ProcessResult> runProcess(const ProcessOptions &Options) {
  if (detail::interrupted())
    return makeError("tengine: interrupted");
  auto Started = Process::start(Options);
  if (!Started)
    return Started.takeError();
  auto Child = std::move(*Started);
  auto Finish = [&](Error Failure) {
    auto Cleanup = Child->close();
    if (!Failure)
      return Cleanup;
    if (Cleanup && Cleanup.toString() != Failure.toString())
      return makeError(Failure.toString() + "; " + Cleanup.toString());
    return Failure;
  };
  for (;;) {
    if (detail::interrupted())
      return Finish(makeError("tengine: interrupted"));
    auto Result = Child->poll();
    if (!Result)
      return Finish(Result.takeError());
    if (*Result) {
      if (auto Failure = Finish(Error::success()))
        return Failure;
      return std::move(**Result);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}
} // namespace tengine::cli
