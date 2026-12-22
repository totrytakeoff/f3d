#include "F3DSwConversion.h"

#include "F3DSystemTools.h"

#include "utils.h"

#include <vtksys/Process.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#else
#include <fcntl.h>
#endif

namespace fs = std::filesystem;

namespace
{
std::mutex SwStderrMutex;

std::string TrimWhitespace(std::string text)
{
  const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
  auto first = std::find_if(text.begin(), text.end(), notSpace);
  auto last = std::find_if(text.rbegin(), text.rend(), notSpace).base();
  if (first >= last)
  {
    return {};
  }
  return std::string(first, last);
}

void WriteSwStderrLine(const std::string& line)
{
  const std::scoped_lock lock(SwStderrMutex);
  std::cerr << line << '\n';
  std::cerr.flush();
}

#ifdef _WIN32
std::wstring QuoteWindowsArgument(const std::wstring& argument)
{
  if (argument.empty())
  {
    return L"\"\"";
  }
  if (argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
  {
    return argument;
  }
  std::wstring result = L"\"";
  size_t backslashes = 0;
  for (const wchar_t c : argument)
  {
    if (c == L'\\')
    {
      ++backslashes;
    }
    else if (c == L'"')
    {
      result.append(backslashes * 2 + 1, L'\\');
      result.push_back(L'"');
      backslashes = 0;
    }
    else
    {
      result.append(backslashes, L'\\');
      backslashes = 0;
      result.push_back(c);
    }
  }
  result.append(backslashes * 2, L'\\');
  result.push_back(L'"');
  return result;
}
#endif
}

namespace F3DSw
{
bool IsSolidWorks(const fs::path& path)
{
  auto ext = path.extension().string();
  std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return std::tolower(c); });
  return ext == ".sldprt" || ext == ".sldasm";
}

std::string SanitizeStatusField(std::string text)
{
  for (char& c : text)
  {
    const unsigned char value = static_cast<unsigned char>(c);
    if (value < 0x20 || value == 0x7f)
    {
      c = ' ';
    }
  }
  text = TrimWhitespace(std::move(text));
  constexpr size_t MaxBytes = 180;
  if (text.size() > MaxBytes)
  {
    size_t cut = MaxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
    {
      --cut;
    }
    text.resize(cut);
    text = TrimWhitespace(std::move(text));
  }
  return text;
}

std::string ParseProgressStage(const std::string& rawLine)
{
  std::string line = rawLine;
  if (!line.empty() && line.back() == '\r')
  {
    line.pop_back();
  }
  line = TrimWhitespace(std::move(line));
  if (line.empty())
  {
    return {};
  }
  constexpr std::string_view swView = "swview：";
  constexpr std::string_view swConvert = "sw_convert：";
  if (line.starts_with("swview：正在原生转换"))
  {
    return "正在原生转换";
  }
  std::string stage;
  if (line.starts_with(swConvert))
  {
    stage = TrimWhitespace(line.substr(swConvert.size()));
    if (stage.starts_with("模式=") || stage.find("警告") != std::string::npos ||
      stage.find("跳过") != std::string::npos || stage.find("特征快照") != std::string::npos)
    {
      return {};
    }
    return SanitizeStatusField(std::move(stage));
  }
  if (line.starts_with(swView))
  {
    return SanitizeStatusField(line.substr(swView.size()));
  }
  return {};
}

std::string EncodeStatus(const std::string& name, const std::string& stage)
{
  return std::string(ConversionStatusPrefix) + name + '\x1f' + stage;
}

std::vector<fs::path> BuildConvertCommand(const fs::path& source, const std::string& mode)
{
  const auto input = fs::absolute(source);
#ifdef _WIN32
  const auto root = F3DSystemTools::GetApplicationPath().parent_path().parent_path();
  return { root / "python" / "python.exe", "-X", "utf8", "-B",
    root / "share" / "f3d-clip" / "f3d_clip_win.py", "--convert-only", input };
#else
  const auto launcher = f3d::utils::getEnv("F3D_CLIP_SWVIEW").value_or("/usr/bin/swview");
  std::vector<fs::path> command = { fs::path(launcher), "--convert-only", input };
  if (mode == "auto" || mode == "brep")
  {
    command.emplace_back("--mode=" + mode);
  }
  return command;
#endif
}

// Only the importer sees the display cache. Keep the CAD path for reload, state and file watching.
fs::path RunConversionSync(const fs::path& source, const std::string& mode)
{
  const auto command = BuildConvertCommand(source, mode);
  std::vector<std::string> args;
  args.reserve(command.size());
  for (const auto& argument : command)
  {
    args.push_back(argument.string());
  }
  std::vector<const char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& argument : args)
  {
    argv.push_back(argument.c_str());
  }
  argv.push_back(nullptr);

  std::unique_ptr<vtksysProcess, decltype(&vtksysProcess_Delete)> process(
    vtksysProcess_New(), vtksysProcess_Delete);
  auto* proc = process.get();
  if (!proc || !vtksysProcess_SetCommand(proc, argv.data()))
  {
    return {};
  }
  vtksysProcess_SetOption(proc, vtksysProcess_Option_HideWindow, 1);
  vtksysProcess_Execute(proc);
  std::string output;
  char* data = nullptr;
  int count = 0;
  while (int channel = vtksysProcess_WaitForData(proc, &data, &count, nullptr))
  {
    if (channel == vtksysProcess_Pipe_STDOUT)
    {
      output.append(data, count);
    }
    else
    {
      std::cerr.write(data, count);
    }
  }
  vtksysProcess_WaitForExit(proc, nullptr);
  if (vtksysProcess_GetState(proc) == vtksysProcess_State_Exited &&
    vtksysProcess_GetExitValue(proc) == 0 && !output.empty() && fs::is_regular_file(output))
  {
    return fs::path(output);
  }
  return {};
}

ConversionTask::ConversionTask(std::vector<fs::path> command)
  : Command(std::move(command))
{
}

ConversionTask::~ConversionTask()
{
  this->Shutdown();
}

void ConversionTask::ProcessStderrLine(std::string line)
{
  if (!line.empty() && line.back() == '\r')
  {
    line.pop_back();
  }
  WriteSwStderrLine(line);
  std::string stage = ParseProgressStage(line);
  if (!stage.empty())
  {
    const std::scoped_lock lock(this->Mutex);
    this->LatestStatus = std::move(stage);
  }
}

void ConversionTask::FinishCapture(int exitCode)
{
  {
    const std::scoped_lock lock(this->Mutex);
    this->ExitCode = exitCode;
  }
  this->Finished.store(true, std::memory_order_release);
}

#ifndef _WIN32
bool ConversionTask::Start()
{
  if (this->Command.empty())
  {
    return false;
  }

  std::vector<std::string> args;
  args.reserve(this->Command.size());
  for (const auto& argument : this->Command)
  {
    args.push_back(argument.string());
  }
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& argument : args)
  {
    argv.push_back(argument.data());
  }
  argv.push_back(nullptr);

  int outPipe[2] = { -1, -1 };
  int errPipe[2] = { -1, -1 };
  const auto closeAll = [&]()
  {
    for (const int fd : { outPipe[0], outPipe[1], errPipe[0], errPipe[1] })
    {
      if (fd >= 0)
      {
        close(fd);
      }
    }
    outPipe[0] = outPipe[1] = errPipe[0] = errPipe[1] = -1;
  };
  if (pipe(outPipe) != 0)
  {
    return false;
  }
  if (pipe(errPipe) != 0)
  {
    closeAll();
    return false;
  }
  bool flagsOk = true;
  for (const int fd : { outPipe[0], outPipe[1], errPipe[0], errPipe[1] })
  {
    const int current = fcntl(fd, F_GETFD);
    if (current < 0 || fcntl(fd, F_SETFD, current | FD_CLOEXEC) != 0)
    {
      flagsOk = false;
    }
  }
  if (!flagsOk)
  {
    closeAll();
    return false;
  }

  // Establish the child's process group in posix_spawn before exec, so cancellation can target
  // the entire conversion subtree and never a recycled pid.
  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attributes;
  bool actionsInit = false;
  bool attrInit = false;
  int spawnError = posix_spawn_file_actions_init(&actions);
  if (spawnError == 0)
  {
    actionsInit = true;
  }
  if (spawnError == 0)
  {
    spawnError = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  }
  if (spawnError == 0)
  {
    spawnError = posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDOUT_FILENO);
  }
  if (spawnError == 0)
  {
    spawnError = posix_spawn_file_actions_adddup2(&actions, errPipe[1], STDERR_FILENO);
  }
  for (const int fd : { outPipe[0], outPipe[1], errPipe[0], errPipe[1] })
  {
    if (spawnError == 0 && fd > STDERR_FILENO)
    {
      spawnError = posix_spawn_file_actions_addclose(&actions, fd);
    }
  }
  if (spawnError == 0)
  {
    spawnError = posix_spawnattr_init(&attributes);
    if (spawnError == 0)
    {
      attrInit = true;
      sigset_t emptyMask;
      sigemptyset(&emptyMask);
      spawnError = posix_spawnattr_setsigmask(&attributes, &emptyMask);
      if (spawnError == 0)
      {
        spawnError = posix_spawnattr_setpgroup(&attributes, 0);
      }
      if (spawnError == 0)
      {
        spawnError =
          posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK);
      }
    }
  }

  pid_t pid = -1;
  if (spawnError == 0)
  {
    spawnError = posix_spawn(&pid, argv[0], &actions, &attributes, argv.data(), environ);
  }
  if (attrInit)
  {
    posix_spawnattr_destroy(&attributes);
  }
  if (actionsInit)
  {
    posix_spawn_file_actions_destroy(&actions);
  }
  close(outPipe[1]);
  close(errPipe[1]);
  outPipe[1] = -1;
  errPipe[1] = -1;
  if (spawnError != 0 || pid <= 0)
  {
    closeAll();
    return false;
  }

  const int outRead = outPipe[0];
  const int errRead = errPipe[0];
  {
    const std::scoped_lock lock(this->ReapMutex);
    this->Pid = static_cast<int>(pid);
  }
  try
  {
    this->MonitorThread =
      std::thread([this, outRead, errRead]() { this->MonitorPosix(outRead, errRead); });
  }
  catch (...)
  {
    {
      const std::scoped_lock lock(this->ReapMutex);
      kill(-static_cast<int>(pid), SIGKILL);
      int status = 0;
      pid_t reaped;
      do
      {
        reaped = waitpid(pid, &status, 0);
      } while (reaped < 0 && errno == EINTR);
      this->Pid = -1;
    }
    close(outRead);
    close(errRead);
    return false;
  }
  return true;
}

void ConversionTask::MonitorPosix(int outFd, int errFd)
{
  int pid = -1;
  {
    const std::scoped_lock lock(this->ReapMutex);
    pid = this->Pid;
  }
  std::string stdoutText;
  std::string pending;
  bool outOpen = true;
  bool errOpen = true;
  char buffer[4096];
  while (outOpen || errOpen)
  {
    struct pollfd fds[2] = {};
    int count = 0;
    if (outOpen)
    {
      fds[count].fd = outFd;
      fds[count].events = POLLIN;
      ++count;
    }
    if (errOpen)
    {
      fds[count].fd = errFd;
      fds[count].events = POLLIN;
      ++count;
    }
    const int ready = poll(fds, static_cast<nfds_t>(count), 200);
    if (ready < 0)
    {
      if (errno == EINTR)
      {
        continue;
      }
      break;
    }
    for (int i = 0; i < count; ++i)
    {
      if (fds[i].revents == 0)
      {
        continue;
      }
      const bool isOut = fds[i].fd == outFd;
      bool& open = isOut ? outOpen : errOpen;
      const ssize_t got = read(fds[i].fd, buffer, sizeof(buffer));
      if (got > 0)
      {
        if (isOut)
        {
          stdoutText.append(buffer, static_cast<size_t>(got));
        }
        else
        {
          pending.append(buffer, static_cast<size_t>(got));
          size_t newline = std::string::npos;
          while ((newline = pending.find('\n')) != std::string::npos)
          {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            this->ProcessStderrLine(std::move(line));
          }
        }
      }
      else if (got < 0 && errno == EINTR)
      {
        continue;
      }
      else if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      {
        continue;
      }
      else
      {
        open = false;
      }
    }
  }
  close(outFd);
  close(errFd);
  if (!pending.empty())
  {
    this->ProcessStderrLine(std::move(pending));
  }

  // Reaping and group signaling share ReapMutex so Cancel can never signal a recycled pid.
  int status = 0;
  int exitCode = -1;
  if (pid > 0)
  {
    while (true)
    {
      {
        const std::scoped_lock lock(this->ReapMutex);
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid || (result < 0 && errno != EINTR))
        {
          this->Pid = -1;
          if (result == pid)
          {
            if (WIFEXITED(status))
            {
              exitCode = WEXITSTATUS(status);
            }
            else if (WIFSIGNALED(status))
            {
              exitCode = 128 + WTERMSIG(status);
            }
          }
          break;
        }
      }
      // Release ReapMutex before sleeping so Cancel is never blocked by a running child.
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  {
    const std::scoped_lock lock(this->Mutex);
    this->StdOut = std::move(stdoutText);
  }
  this->FinishCapture(exitCode);
}

void ConversionTask::Cancel()
{
  if (this->Finished.load(std::memory_order_acquire))
  {
    return;
  }
  this->Cancelled.store(true, std::memory_order_release);
  const std::scoped_lock lock(this->ReapMutex);
  if (this->Pid > 0)
  {
    // posix_spawn put the child in its own process group whose id is its pid.
    kill(-this->Pid, SIGKILL);
  }
}

void ConversionTask::Shutdown()
{
  this->Cancel();
  if (this->MonitorThread.joinable())
  {
    this->MonitorThread.join();
  }
}
#else
bool ConversionTask::Start()
{
  if (this->Command.empty())
  {
    return false;
  }

  SECURITY_ATTRIBUTES attributes{};
  attributes.nLength = sizeof(attributes);
  attributes.bInheritHandle = TRUE;

  HANDLE outRead = nullptr;
  HANDLE outWrite = nullptr;
  HANDLE errRead = nullptr;
  HANDLE errWrite = nullptr;
  HANDLE nul = nullptr;
  const auto closeHandles = [&]()
  {
    for (HANDLE* handle : { &outRead, &outWrite, &errRead, &errWrite, &nul })
    {
      if (*handle && *handle != INVALID_HANDLE_VALUE)
      {
        CloseHandle(*handle);
      }
      *handle = nullptr;
    }
  };
  if (!CreatePipe(&outRead, &outWrite, &attributes, 0))
  {
    closeHandles();
    return false;
  }
  if (!SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0))
  {
    closeHandles();
    return false;
  }
  if (!CreatePipe(&errRead, &errWrite, &attributes, 0))
  {
    closeHandles();
    return false;
  }
  if (!SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0))
  {
    closeHandles();
    return false;
  }
  nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (nul == INVALID_HANDLE_VALUE)
  {
    nul = nullptr;
    closeHandles();
    return false;
  }

  std::wstring commandLine;
  for (size_t i = 0; i < this->Command.size(); ++i)
  {
    if (i > 0)
    {
      commandLine.push_back(L' ');
    }
    commandLine += QuoteWindowsArgument(this->Command[i].wstring());
  }
  std::vector<wchar_t> commandBuffer(commandLine.begin(), commandLine.end());
  commandBuffer.push_back(L'\0');

  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  startup.wShowWindow = SW_HIDE;
  startup.hStdInput = nul;
  startup.hStdOutput = outWrite;
  startup.hStdError = errWrite;

  PROCESS_INFORMATION process{};
  const DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP;
  const BOOL created = CreateProcessW(nullptr, commandBuffer.data(), nullptr, nullptr, TRUE, flags,
    nullptr, nullptr, &startup, &process);
  CloseHandle(outWrite);
  outWrite = nullptr;
  CloseHandle(errWrite);
  errWrite = nullptr;
  CloseHandle(nul);
  nul = nullptr;
  if (!created)
  {
    closeHandles();
    return false;
  }

  const auto failStartup = [&]()
  {
    TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, INFINITE);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    closeHandles();
    return false;
  };

  // A Job Object kills the converter and its f3d-step-tess descendants together.
  const HANDLE job = CreateJobObjectW(nullptr, nullptr);
  if (!job)
  {
    return failStartup();
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!SetInformationJobObject(
        job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
    !AssignProcessToJobObject(job, process.hProcess))
  {
    CloseHandle(job);
    return failStartup();
  }
  if (ResumeThread(process.hThread) == static_cast<DWORD>(-1))
  {
    CloseHandle(job);
    return failStartup();
  }
  CloseHandle(process.hThread);

  this->JobHandle = job;
  this->ProcessHandle = process.hProcess;
  this->OutHandle = outRead;
  this->ErrHandle = errRead;
  outRead = errRead = nullptr;

  try
  {
    this->MonitorThread = std::thread([this]() { this->MonitorWindows(); });
  }
  catch (...)
  {
    TerminateJobObject(this->JobHandle, 1);
    TerminateProcess(this->ProcessHandle, 1);
    WaitForSingleObject(this->ProcessHandle, INFINITE);
    this->Shutdown();
    return false;
  }
  return true;
}

void ConversionTask::MonitorWindows()
{
  std::string stdoutText;
  std::string pending;
  bool outOpen = this->OutHandle != nullptr;
  bool errOpen = this->ErrHandle != nullptr;
  bool processDone = false;
  char buffer[4096];
  while (!processDone || outOpen || errOpen)
  {
    bool didWork = false;
    const auto drain = [&](HANDLE handle, bool& open, bool isOut)
    {
      if (!open)
      {
        return;
      }
      while (true)
      {
        DWORD available = 0;
        if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr))
        {
          open = false;
          didWork = true;
          return;
        }
        if (available == 0)
        {
          return;
        }
        DWORD count = 0;
        const DWORD wanted = std::min<DWORD>(available, static_cast<DWORD>(sizeof(buffer)));
        if (!ReadFile(handle, buffer, wanted, &count, nullptr) || count == 0)
        {
          open = false;
          didWork = true;
          return;
        }
        didWork = true;
        if (isOut)
        {
          stdoutText.append(buffer, count);
        }
        else
        {
          pending.append(buffer, count);
          size_t newline = std::string::npos;
          while ((newline = pending.find('\n')) != std::string::npos)
          {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            this->ProcessStderrLine(std::move(line));
          }
        }
      }
    };
    drain(this->OutHandle, outOpen, true);
    drain(this->ErrHandle, errOpen, false);
    if (!processDone && WaitForSingleObject(this->ProcessHandle, 0) == WAIT_OBJECT_0)
    {
      processDone = true;
      didWork = true;
    }
    if ((!processDone || outOpen || errOpen) && !didWork)
    {
      Sleep(5);
    }
  }
  if (!pending.empty())
  {
    this->ProcessStderrLine(std::move(pending));
  }
  {
    const std::scoped_lock lock(this->Mutex);
    this->StdOut = std::move(stdoutText);
  }
  DWORD exitCode = 1;
  GetExitCodeProcess(this->ProcessHandle, &exitCode);
  this->FinishCapture(static_cast<int>(exitCode));
}

void ConversionTask::Cancel()
{
  if (this->Finished.load(std::memory_order_acquire))
  {
    return;
  }
  this->Cancelled.store(true, std::memory_order_release);
  if (this->JobHandle)
  {
    if (!TerminateJobObject(this->JobHandle, 1) && this->ProcessHandle)
    {
      TerminateProcess(this->ProcessHandle, 1);
    }
  }
  else if (this->ProcessHandle)
  {
    TerminateProcess(this->ProcessHandle, 1);
  }
}

void ConversionTask::Shutdown()
{
  this->Cancel();
  if (this->MonitorThread.joinable())
  {
    this->MonitorThread.join();
  }
  for (HANDLE* handle :
    { &this->ProcessHandle, &this->JobHandle, &this->OutHandle, &this->ErrHandle })
  {
    if (*handle)
    {
      CloseHandle(*handle);
      *handle = nullptr;
    }
  }
}
#endif
}
