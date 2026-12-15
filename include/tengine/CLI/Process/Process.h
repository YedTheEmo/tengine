//==--------------------- Process.h - Child processes ----------------------==//
//
// Start child processes, capture output, and manage their lifetime.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_PROCESS_PROCESS_H
#define TENGINE_CLI_PROCESS_PROCESS_H

#include "tengine/Support/Error.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tengine::cli {
enum class ProcessIO { Capture, Inherit };

struct ProcessOptions {
  std::filesystem::path Program;
  std::vector<std::string> Arguments;
  std::filesystem::path WorkingDirectory;
  std::function<void(const std::string &)> OnOutput;
  ProcessIO IO = ProcessIO::Capture;
};

struct ProcessResult {
  int ExitCode = 0;
  std::string Output;
};

Expected<ProcessResult> runProcess(const ProcessOptions &Options);

class Process {
public:
  static Expected<std::unique_ptr<Process>>
  start(const ProcessOptions &Options);
  ~Process();
  Process(const Process &) = delete;
  Process &operator=(const Process &) = delete;
  Expected<std::optional<ProcessResult>> poll();
  Expected<ProcessResult> wait();
  Error terminate();
  Error close();

private:
  struct Impl;
  explicit Process(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::cli

#endif // TENGINE_CLI_PROCESS_PROCESS_H
