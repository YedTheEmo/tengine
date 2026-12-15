#include "CLIInternal.h"

#include <atomic>
#include <csignal>
#include <iostream>
#include <thread>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace tengine::cli {
using namespace detail;

static std::atomic<bool> Interrupted{false};
static_assert(std::atomic<bool>::is_always_lock_free);
#ifdef _WIN32
static BOOL WINAPI interrupt(DWORD Type) {
  if (Type != CTRL_C_EVENT && Type != CTRL_BREAK_EVENT &&
      Type != CTRL_CLOSE_EVENT)
    return FALSE;
  Interrupted.store(true, std::memory_order_relaxed);
  return TRUE;
}
#else
static void interrupt(int) {
  Interrupted.store(true, std::memory_order_relaxed);
}

namespace {
using Handler = void (*)(int);
} // namespace

static Handler OldINT = SIG_DFL;
static Handler OldTERM = SIG_DFL;
#endif

bool detail::interrupted() {
  return Interrupted.load(std::memory_order_relaxed);
}

void detail::installInterruptHandler() {
  Interrupted.store(false, std::memory_order_relaxed);
#ifdef _WIN32
  SetConsoleCtrlHandler(interrupt, TRUE);
#else
  OldINT = std::signal(SIGINT, interrupt);
  OldTERM = std::signal(SIGTERM, interrupt);
#endif
}

void detail::removeInterruptHandler() {
#ifdef _WIN32
  SetConsoleCtrlHandler(interrupt, FALSE);
#else
  if (OldINT != SIG_ERR)
    std::signal(SIGINT, OldINT);
  if (OldTERM != SIG_ERR)
    std::signal(SIGTERM, OldTERM);
#endif
}

std::vector<FileStamp> snapshot(std::span<const fs::path> Paths) {
  std::vector<FileStamp> Result;
  for (const auto &Path : Paths) {
    std::error_code FileError;
    if (!fs::is_regular_file(Path, FileError) || FileError)
      continue;
    const auto Size = fs::file_size(Path, FileError);
    if (FileError)
      continue;
    const auto Modified = fs::last_write_time(Path, FileError);
    if (FileError)
      continue;
    Result.push_back({detail::absolute(Path), Size, Modified});
  }
  std::sort(Result.begin(), Result.end(),
            [](const auto &LeftStamp, const auto &RightStamp) {
              return LeftStamp.Path < RightStamp.Path;
            });
  return Result;
}

bool changed(std::span<const FileStamp> Before,
             std::span<const FileStamp> After) {
  if (Before.size() != After.size())
    return true;
  for (size_t I = 0; I < Before.size(); ++I)
    if (Before[I].Path != After[I].Path || Before[I].Size != After[I].Size ||
        Before[I].Modified != After[I].Modified)
      return true;
  return false;
}

std::vector<fs::path> detail::watchPaths(const Project &Project,
                                         const fs::path &Output) {
  std::set<fs::path> Paths;
  auto Add = [&](const fs::path &Path) {
    if (!within(Path, Output) && fs::is_regular_file(Path))
      Paths.insert(Path);
  };
  auto Tree = [&](const fs::path &Path) {
    if (!fs::is_directory(Path))
      return;
    fs::recursive_directory_iterator I(Path);
    fs::recursive_directory_iterator End;
    for (; I != End; ++I) {
      if (I->is_symlink() || within(I->path(), Output) ||
          I->path().filename() == ".git") {
        I.disable_recursion_pending();
        continue;
      }
      if (I->is_regular_file())
        Add(I->path());
    }
  };
  Add(Project.Directory / "game.toml");
  Tree(Project.Directory / "src");
  Tree(Project.AssetDirectory);
  if (fs::is_directory(Project.Directory)) {
    for (const auto &Entry : fs::directory_iterator(Project.Directory)) {
      const auto Extension = Entry.path().extension();
      if (Entry.is_regular_file() &&
          (Extension == ".h" || Extension == ".hpp" || Extension == ".hxx" ||
           Extension == ".cpp" || Extension == ".cc" || Extension == ".cxx"))
        Add(Entry.path());
    }
  }
  for (const auto &Source : Project.CppSources) {
    Add(Source);
    Tree(Source.parent_path() == Project.Directory
             ? Project.Directory / "include"
             : Source.parent_path());
  }
  Tree(Project.Directory / "include");
  for (const auto &Map : Project.Maps)
    Add(Map.Source);
  for (const auto &Story : Project.Stories)
    Tree(Story.SourceDirectory);
  for (const auto &Shader : Project.Shaders) {
    Add(Shader.Vertex);
    Add(Shader.Fragment);
    if (Shader.Vertex.parent_path() != Project.Directory)
      Tree(Shader.Vertex.parent_path());
    if (Shader.Fragment.parent_path() != Project.Directory)
      Tree(Shader.Fragment.parent_path());
  }
  return {Paths.begin(), Paths.end()};
}

static Expected<std::vector<FileStamp>> scanInputs(const Project &Project,
                                                   const fs::path &Output) {
  return guard([&]() -> Expected<std::vector<FileStamp>> {
    if (!fs::is_directory(Project.Directory))
      fail("watch project directory is unavailable: " +
           utf8(Project.Directory));
    auto Paths = watchPaths(Project, Output);
    std::vector<FileStamp> Stamps;
    for (const auto &Path : Paths)
      Stamps.push_back({detail::absolute(Path), fs::file_size(Path),
                        fs::last_write_time(Path)});
    return Stamps;
  });
}

int detail::watchProject(const Arguments &Args, const Project &Initial,
                         BuildResult Build) {
  Project CurrentProject = Initial;
  const auto Output = detail::absolute(Args.OutputDirectory, Initial.Directory);
  auto Baseline = take(scanInputs(CurrentProject, Output));
  auto Child = take(Process::start(launchOptions(Build, {Args.Fullscreen})));
  std::optional<std::chrono::steady_clock::time_point> Since;
  std::vector<FileStamp> Pending;
  std::string LastProblem;
  bool RetryDiscovery = false;
  auto Report = [&](const Error &Failure) {
    if (LastProblem != Failure.toString()) {
      LastProblem = Failure.toString();
      std::cerr << LastProblem
                << (Child ? "\ntengine: keeping current game\n"
                          : "\ntengine: game is not running\n");
    }
  };
  auto Sleep = [] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };
  while (!interrupted()) {
    if (Child) {
      auto Exit = take(Child->poll());
      if (Exit) {
        require(Child->close());
        return Exit->ExitCode;
      }
    }
    auto Scanned = scanInputs(CurrentProject, Output);
    if (!Scanned) {
      Report(Scanned.takeError());
      Since.reset();
      Sleep();
      continue;
    }
    auto Stamps = std::move(*Scanned);
    if (!changed(Baseline, Stamps) && !RetryDiscovery) {
      LastProblem.clear();
      Since.reset();
      Sleep();
      continue;
    }
    const auto Now = std::chrono::steady_clock::now();
    if (!Since || changed(Pending, Stamps)) {
      Pending = std::move(Stamps);
      Since = Now;
    }

    // Wait for file changes to settle before rebuilding.
    if (Now - *Since < std::chrono::milliseconds(150)) {
      Sleep();
      continue;
    }

    Since.reset();
    auto Discovered = discoverProject(Initial.Directory);
    if (!Discovered) {
      Report(Discovered.takeError());
      RetryDiscovery = true;
      Sleep();
      continue;
    }
    auto Before = scanInputs(*Discovered, Output);
    if (!Before) {
      Report(Before.takeError());
      RetryDiscovery = true;
      Sleep();
      continue;
    }
    RetryDiscovery = false;
    LastProblem.clear();
    std::cout << "tengine: rebuilding...\n" << std::flush;
    std::vector<FileStamp> After;
    bool InputsChanged = false;
    bool ChildStopped = false;
    std::optional<int> ChildExit;
    auto BeforePublish = [&]() -> Error {
      return guard([&]() -> Error {
        auto ScannedAfter = scanInputs(*Discovered, Output);
        if (!ScannedAfter) {
          RetryDiscovery = true;
          return ScannedAfter.takeError();
        }
        After = std::move(*ScannedAfter);
        InputsChanged = changed(*Before, After);
        if (InputsChanged)
          return makeError("tengine: inputs changed during rebuild");
        if (interrupted())
          return makeError("tengine: rebuild interrupted");
        if (Child) {
          auto Exit = take(Child->poll());
          if (Exit) {
            ChildExit = Exit->ExitCode;
            return makeError("tengine: game exited during rebuild");
          }
          require(Child->close());
          Child.reset();
          ChildStopped = true;
        }
        return Error::success();
      });
    };
    auto Result = buildProject(*Discovered,
                               {Args.OutputDirectory, Args.CppCompiler,
                                Args.ShaderCompiler, Args.Release},
                               BeforePublish);
    if (interrupted())
      break;
    if (ChildExit) {
      require(Child->close());
      return *ChildExit;
    }
    if (!Result) {
      CurrentProject = std::move(*Discovered);
      Baseline = std::move(*Before);
      if (ChildStopped) {
        auto Previous = Process::start(launchOptions(Build, {Args.Fullscreen}));
        if (Previous)
          Child = std::move(*Previous);
        else
          std::cerr << Previous.takeError().toString() << '\n';
      }
      auto Failure = Result.takeError();
      if (!InputsChanged)
        Report(Failure);
      continue;
    }

    CurrentProject = std::move(*Discovered);
    Build = std::move(*Result);
    Baseline = std::move(After);
    auto Next = Process::start(launchOptions(Build, {Args.Fullscreen}));
    if (!Next)
      std::cerr << Next.takeError().toString()
                << "\ntengine: fix the project to retry launch\n";
    else
      Child = std::move(*Next);
  }
  if (Child)
    require(Child->close());
  return 130;
}
} // namespace tengine::cli
