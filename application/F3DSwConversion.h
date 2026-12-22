#ifndef F3DSwConversion_h
#define F3DSwConversion_h

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef ERROR
#undef ERROR
#endif
#endif

namespace F3DSw
{
constexpr std::string_view ConversionStatusPrefix = "swconversion\x1f";

bool IsSolidWorks(const std::filesystem::path& path);
std::string SanitizeStatusField(std::string text);
std::string ParseProgressStage(const std::string& rawLine);
std::string EncodeStatus(const std::string& name, const std::string& stage);
std::vector<std::filesystem::path> BuildConvertCommand(
  const std::filesystem::path& source, const std::string& mode = "");
std::filesystem::path RunConversionSync(
  const std::filesystem::path& source, const std::string& mode = "");

// Asynchronous conversion subprocess. Owned by the main thread; a monitor thread drains the
// pipes, reaps the child and exposes thread-safe progress and results.
class ConversionTask
{
public:
  explicit ConversionTask(std::vector<std::filesystem::path> command);
  ~ConversionTask();

  ConversionTask(const ConversionTask&) = delete;
  ConversionTask& operator=(const ConversionTask&) = delete;

  bool Start();
  void Cancel();
  void Shutdown();

  bool IsFinished() const { return this->Finished.load(std::memory_order_acquire); }
  bool WasCancelled() const { return this->Cancelled.load(std::memory_order_acquire); }

  int GetExitCode() const
  {
    const std::scoped_lock lock(this->Mutex);
    return this->ExitCode;
  }

  std::string GetStdOut() const
  {
    const std::scoped_lock lock(this->Mutex);
    return this->StdOut;
  }

  std::string GetLatestStatus() const
  {
    const std::scoped_lock lock(this->Mutex);
    return this->LatestStatus;
  }

private:
  void ProcessStderrLine(std::string line);
  void FinishCapture(int exitCode);
#ifdef _WIN32
  void MonitorWindows();
#else
  void MonitorPosix(int outFd, int errFd);
#endif

  std::vector<std::filesystem::path> Command;
  mutable std::mutex Mutex;
  std::string StdOut;
  std::string LatestStatus;
  int ExitCode = -1;
  std::atomic<bool> Finished{ false };
  std::atomic<bool> Cancelled{ false };
  std::thread MonitorThread;
#ifdef _WIN32
  HANDLE ProcessHandle = nullptr;
  HANDLE JobHandle = nullptr;
  HANDLE OutHandle = nullptr;
  HANDLE ErrHandle = nullptr;
#else
  std::mutex ReapMutex;
  int Pid = -1;
#endif
};
}

#endif
