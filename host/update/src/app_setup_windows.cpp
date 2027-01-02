#include "app_setup.hpp"

#include <windows.h>
#include <sddl.h>

#include <array>
#include <thread>

#include "drivelink/update/error.hpp"
#include "files.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;
namespace {
// Names that host/gui/installer/drivelink.iss knows too.
constexpr const wchar_t *kWindowMutex = L"DriveLink.Window";
constexpr const wchar_t *kHandoffMutex = L"DriveLink.Handoff.";
constexpr const wchar_t *kSetupMutex = L"DriveLink.Setup.";
constexpr auto kPoll = std::chrono::milliseconds(50);

class Handle
{
  public:
    explicit Handle(void *handle = nullptr) : m_handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    ~Handle() { close(); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    explicit operator bool() const { return m_handle != nullptr; }
    void *get() const { return m_handle; }
    void close()
    {
        if (m_handle) {
            CloseHandle(m_handle);
            m_handle = nullptr;
        }
    }
    // Windows closes it when the program has ended, and not before.
    void keepUntilTheEnd() { m_handle = nullptr; }

  private:
    void *m_handle;
};

bool mutexExists(const std::wstring &name)
{
    const Handle mutex(OpenMutexW(SYNCHRONIZE, FALSE, name.c_str()));
    return mutex || GetLastError() == ERROR_ACCESS_DENIED; // one of an administrator's setup may not let us in
}

// A mutex that every account of this PC can see: the setup may run as another one, whose password was typed into the
// administrator prompt. By default Windows lets only this account and administrators in.
void *namedMutex(const std::wstring &name)
{
    SECURITY_ATTRIBUTES access{sizeof access, nullptr, FALSE};
    constexpr const wchar_t *kAccess = L"D:(A;;GA;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00100000;;;AU)"; // the last is SYNCHRONIZE
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kAccess, SDDL_REVISION_1, &access.lpSecurityDescriptor, nullptr)) {
        return nullptr;
    }
    const auto mutex = CreateMutexW(&access, FALSE, name.c_str());
    LocalFree(access.lpSecurityDescriptor);
    return mutex;
}

std::wstring quoted(const fs::path &path) { return L"\"" + path.wstring() + L"\""; }
} // namespace

AppRun runSetup(const SetupCall &call, const CancelCheck &cancelled)
{
    const auto &[expected, setup_file] = call.files.at(0);
    if (setup_file.extension() != ".exe") {
        throw UpdateError(Code::Setup, "the setup " + shown(setup_file) + " needs a name that ends with .exe"); // as pathOf() in cache.cpp
    }
    // Others may read it, and nobody can write, replace, rename or delete it, nor move its folder. An all-users setup
    // starts again as administrator from this path, so the file must still be the one that was checked.
    Handle file(CreateFileW(setup_file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                            nullptr));
    if (!file) {
        throw UpdateError(Code::Setup, "can't open the setup " + shown(setup_file));
    }
    if (call.check && !isFile(setup_file, expected.size, expected.sha256, cancelled)) {
        throw UpdateError(Code::WrongFile, expected.name + " isn't in the cache: download it again");
    }

    const auto id = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    Handle handoff(namedMutex(kHandoffMutex + id));
    if (!handoff) {
        throw UpdateError(Code::Setup, "Windows refused a name for the update");
    }
    std::wstring command = quoted(setup_file) + L" /SILENT /NORESTART /HANDOFF=" + id + L" /LOG=" + quoted(call.log) +
                           (call.all_users ? L" /ALLUSERS" : L" /CURRENTUSER");
    command += call.back ? L" /GOBACK=1" : L"";
    command += call.start_app ? L" /STARTAPP=1" : L"";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    // Its folder must not be the program's, which the setup may have to change.
    const auto folder = call.log.parent_path();
    if (!CreateProcessW(setup_file.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup,
                        &process)) {
        throw UpdateError(Code::Setup, "Windows didn't start the setup (error " + std::to_string(GetLastError()) + ")");
    }
    const Handle setup(process.hProcess);
    Handle(process.hThread).close();
    const auto running = kSetupMutex + id;
    while (!mutexExists(running)) {
        if (WaitForSingleObject(setup.get(), 0) == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(setup.get(), &code);
            throw UpdateError(Code::Setup, "The setup ended before it changed anything (exit code " + std::to_string(code) +
                                               "). Was the administrator prompt declined?");
        }
        // No cancelling from here on. If this program ends now, the setup finds no handoff and ends too.
        std::this_thread::sleep_for(kPoll);
    }
    handoff.keepUntilTheEnd();
    file.keepUntilTheEnd();
    return {};
}

std::vector<std::string> neededBy(const fs::path & /*package*/) { return {}; }

std::optional<AptSource> aptSource() { return std::nullopt; }

void setAptSource(Channel /*channel*/, const Source & /*source*/, const CancelCheck & /*cancelled*/)
{
    throw UpdateError(Code::Setup, "only Ubuntu has apt");
}

std::optional<System> appSystem() { return System{"windows", "", "amd64"}; }

fs::path ownProgram()
{
    std::array<wchar_t, 32768> name{};
    const auto length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    return length == 0 || length == name.size() ? fs::path() : fs::path(name.data());
}

std::optional<AppCopy> ownAppCopy()
{
    const auto program = ownProgram();
    return program.empty() ? std::nullopt : readAppCopy(program.parent_path());
}

AppWindowMark::AppWindowMark() : m_mutex(namedMutex(kWindowMutex)) {}

AppWindowMark::~AppWindowMark()
{
    if (m_mutex) {
        CloseHandle(m_mutex);
    }
}

bool AppWindowMark::othersOpen()
{
    if (m_mutex) {
        CloseHandle(m_mutex);
    }
    const bool others = anyOpen();
    m_mutex = namedMutex(kWindowMutex);
    return others;
}

bool AppWindowMark::anyOpen() { return mutexExists(kWindowMutex); }
} // namespace drivelink::update
