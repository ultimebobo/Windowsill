#include "TestSupport.h"
#include "core/ProcessLifetime.h"
#include <Windows.h>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace
{
using test::Require;
constexpr unsigned lateReleaseExitCode = 91;
bool hostAlive = true;
unsigned releases = 0;
struct RetainedView
{
    ~RetainedView()
    {
        if (!hostAlive)
        {
            std::_Exit(lateReleaseExitCode);
        }
        ++releases;
    }
};
struct SceneFixture
{
    std::vector<RetainedView> views;
};
SceneFixture& UnsafeStatic()
{
    static SceneFixture scene;
    return scene;
}
void TearDownHost()
{
    hostAlive = false;
}
DWORD RunChild(const wchar_t* mode)
{
    wchar_t executable[32768]{};
    Require(GetModuleFileNameW(nullptr, executable, 32768) != 0, "Cannot locate lifetime fixture");
    std::wstring command = L"\"" + std::wstring(executable) + L"\" " + mode;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    Require(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                           nullptr, &startup, &child),
            "Cannot start lifetime fixture");
    CloseHandle(child.hThread);
    const auto waited = WaitForSingleObject(child.hProcess, 5000);
    if (waited != WAIT_OBJECT_0)
    {
        TerminateProcess(child.hProcess, 92);
        CloseHandle(child.hProcess);
        throw std::runtime_error("Lifetime fixture stalled at process shutdown");
    }
    DWORD exitCode{};
    const bool readExitCode = GetExitCodeProcess(child.hProcess, &exitCode);
    CloseHandle(child.hProcess);
    Require(readExitCode, "Could not read lifetime fixture exit code");
    return exitCode;
}
int PrepareChild(const std::wstring& mode)
{
    auto& scene = mode == L"unsafe" ? UnsafeStatic() : ws::ProcessLifetime<SceneFixture>();
    scene.views.resize(1);
    // The engine/driver shuts down before plugin static destructors, as in the crash dumps.
    std::atexit(TearDownHost);
    return 0;
}
void CheckHostTeardown()
{
    Require(RunChild(L"unsafe") == lateReleaseExitCode,
            "Old static teardown did not reproduce a late release");
    Require(RunChild(L"safe") == 0, "Process-lifetime scene released resources after host teardown");
}
void CheckConcurrentSingleton()
{
    std::vector<SceneFixture*> instances(16);
    std::vector<std::jthread> callers;
    for (auto& instance : instances)
    {
        callers.emplace_back([&instance] { instance = &ws::ProcessLifetime<SceneFixture>(); });
    }
    callers.clear();
    for (auto* instance : instances)
    {
        Require(instance == instances.front(), "Concurrent callers received different scene instances");
    }
}
void CheckGameplayReset()
{
    auto& scene = ws::ProcessLifetime<SceneFixture>();
    const auto beforeReset = releases;
    scene.views.resize(3);
    scene.views.clear();
    Require(releases == beforeReset + 3, "Gameplay reset stopped releasing retained resources");
}
} // namespace
int wmain(int argc, wchar_t** argv)
{
    if (argc == 2)
    {
        return PrepareChild(argv[1]);
    }
    return test::Run({{"host teardown", CheckHostTeardown},
                      {"concurrent singleton", CheckConcurrentSingleton},
                      {"gameplay resource reset", CheckGameplayReset}});
}
