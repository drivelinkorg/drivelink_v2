#include "dfu_driver.hpp"

#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <shellapi.h>

#include <array>
#include <cwchar>
#include <memory>
#include <thread>

#include "app_setup.hpp"
#include "drivelink/update/dfu.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/kept_plan.hpp"

// What Device Manager does for "Let me pick from a list": it assigns the driver "WinUsb Device" of Windows' own winusb.inf. No
// package and no certificate of ours (distribution/trials.md, T-6).
namespace drivelink::update {
namespace {
constexpr GUID kUsbDeviceClass{0x88bae032, 0x5a81, 0x49f0, {0xbc, 0x3d, 0xa4, 0xff, 0x13, 0x82, 0x16, 0xd6}};
constexpr wchar_t kUsbDeviceClassText[] = L"{88bae032-5a81-49f0-bc3d-a4ff138216d6}";
// By which a program finds the board's interface: a random one of DriveLink's.
constexpr wchar_t kInterface[] = L"{5D2F0C7B-93A4-4E0E-8C57-2B6E1F4A9D31}\0"; // a list, with an empty text at the end
constexpr std::wstring_view kBoards = L"USB\\VID_0483&PID_DF11\\";
constexpr wchar_t kWinUsbId[] = L"USB\\MS_COMP_WINUSB";
constexpr auto kAnswer = std::chrono::minutes(3); // for the administrator prompt and the installation
constexpr auto kAppear = std::chrono::seconds(15); // until a board that got its driver is there again

[[noreturn]] void fail(const std::string &what, DWORD code = GetLastError())
{
    throw UpdateError(Code::Driver, what + " (Windows error " + std::to_string(code) + ")");
}

struct DestroyList
{
    using pointer = HDEVINFO;
    void operator()(HDEVINFO list) const { SetupDiDestroyDeviceInfoList(list); }
};
using DeviceList = std::unique_ptr<void, DestroyList>;

DeviceList connectedUsbDevices()
{
    const auto list = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (list == INVALID_HANDLE_VALUE) {
        fail("the USB devices can't be listed");
    }
    return DeviceList(list);
}

// The serial in an instance ID. Windows puts an `&` into an ID that it made up.
std::string serialIn(std::wstring_view id)
{
    std::string serial;
    for (const auto c : id.substr(kBoards.size())) {
        if (c > 0x7E || c == L'&') {
            return {};
        }
        serial += static_cast<char>(c >= L'a' && c <= L'z' ? c - L'a' + L'A' : c);
    }
    return serial;
}

// Calls `each` with the boards in their loader and their serials, until it returns true.
template <typename Each> bool eachBoard(HDEVINFO list, const Each &each)
{
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof device;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(list, i, &device); ++i) {
        std::array<wchar_t, MAX_DEVICE_ID_LEN> id{};
        if (SetupDiGetDeviceInstanceIdW(list, &device, id.data(), static_cast<DWORD>(id.size()), nullptr) &&
            _wcsnicmp(id.data(), kBoards.data(), kBoards.size()) == 0 && each(device, serialIn(id.data()))) {
            return true;
        }
    }
    return false;
}

// WinUSB is there and runs. ST's driver of 2012 isn't WinUSB, and a blocked driver doesn't run.
bool works(HDEVINFO list, SP_DEVINFO_DATA &device)
{
    std::array<wchar_t, 64> service{};
    if (!SetupDiGetDeviceRegistryPropertyW(list, &device, SPDRP_SERVICE, nullptr, reinterpret_cast<BYTE *>(service.data()),
                                           sizeof service - sizeof(wchar_t), nullptr) ||
        _wcsicmp(service.data(), L"WINUSB") != 0) {
        return false;
    }
    ULONG status = 0;
    ULONG problem = 0;
    return CM_Get_DevNode_Status(&status, &problem, device.DevInst, 0) == CR_SUCCESS && (status & DN_STARTED) != 0;
}

// Windows' own driver for WinUSB, by its ID: its name is translated. In Unicode, because DiInstallDevice takes nothing else.
bool findWinUsb(HDEVINFO list, SP_DEVINFO_DATA *device, SP_DRVINFO_DATA_W &found)
{
    SP_DEVINSTALL_PARAMS_W params{};
    params.cbSize = sizeof params;
    if (!SetupDiGetDeviceInstallParamsW(list, device, &params)) {
        return false;
    }
    std::array<wchar_t, MAX_PATH> windows{};
    const auto length = GetSystemWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
    const auto inf = std::wstring(windows.data(), length) + L"\\INF\\winusb.inf";
    if (length == 0 || inf.size() >= std::size(params.DriverPath)) {
        return false;
    }
    std::wcscpy(params.DriverPath, inf.c_str());
    params.Flags |= DI_ENUMSINGLEINF;
    params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (!SetupDiSetDeviceInstallParamsW(list, device, &params) || !SetupDiBuildDriverInfoList(list, device, SPDIT_CLASSDRIVER)) {
        return false;
    }
    SP_DRVINFO_DATA_W driver{};
    driver.cbSize = sizeof driver;
    for (DWORD i = 0; SetupDiEnumDriverInfoW(list, device, SPDIT_CLASSDRIVER, i, &driver); ++i) {
        // Its texts lie behind the structure: the ID, and then a list of others.
        alignas(SP_DRVINFO_DETAIL_DATA_W) std::array<std::byte, 8192> room{};
        auto *const detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W *>(room.data());
        detail->cbSize = sizeof *detail;
        if (!SetupDiGetDriverInfoDetailW(list, device, &driver, detail, static_cast<DWORD>(room.size()), nullptr)) {
            continue;
        }
        for (const wchar_t *id = detail->HardwareID; *id != 0; id += std::wcslen(id) + 1) {
            if (_wcsicmp(id, kWinUsbId) == 0) {
                found = driver;
                return true;
            }
        }
    }
    return false;
}

// MinGW's import library doesn't have DiInstallDevice. Only Windows' own folder is searched, because this runs as the administrator.
using InstallDevice = BOOL(WINAPI *)(HWND, HDEVINFO, SP_DEVINFO_DATA *, SP_DRVINFO_DATA_W *, DWORD, BOOL *);
InstallDevice installDevice()
{
    static const auto library = LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto function = library ? GetProcAddress(library, "DiInstallDevice") : nullptr;
    if (!function) {
        fail("Windows' driver installation can't be used");
    }
    return reinterpret_cast<InstallDevice>(reinterpret_cast<void *>(function));
}

void assign(HDEVINFO list, SP_DEVINFO_DATA &device)
{
    if (!SetupDiSetDeviceRegistryPropertyW(list, &device, SPDRP_CLASSGUID, reinterpret_cast<const BYTE *>(kUsbDeviceClassText),
                                           sizeof kUsbDeviceClassText)) {
        fail("the board's device class can't be set");
    }
    SP_DRVINFO_DATA_W driver{};
    if (!findWinUsb(list, &device, driver)) {
        fail("Windows doesn't offer its WinUSB driver for the board");
    }
    BOOL reboot = FALSE;
    if (!installDevice()(nullptr, list, &device, &driver, 0, &reboot)) {
        fail("the driver can't be installed");
    }
    const auto key = SetupDiOpenDevRegKey(list, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_SET_VALUE);
    if (key == INVALID_HANDLE_VALUE) {
        fail("the board's settings can't be opened");
    }
    const auto stored = RegSetValueExW(key, L"DeviceInterfaceGUIDs", 0, REG_MULTI_SZ, reinterpret_cast<const BYTE *>(kInterface), sizeof kInterface);
    RegCloseKey(key);
    if (stored != ERROR_SUCCESS) {
        fail("the board's interface can't be named", static_cast<DWORD>(stored));
    }
    // The interface shows after a restart of the device.
    SP_PROPCHANGE_PARAMS change{};
    change.ClassInstallHeader = {sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE};
    change.StateChange = DICS_PROPCHANGE;
    change.Scope = DICS_FLAG_GLOBAL;
    if (!SetupDiSetClassInstallParamsW(list, &device, &change.ClassInstallHeader, sizeof change) ||
        !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, list, &device)) {
        fail("the board can't be restarted");
    }
}

bool administrator()
{
    SID_IDENTIFIER_AUTHORITY authority{SECURITY_NT_AUTHORITY};
    PSID group = nullptr;
    BOOL member = FALSE;
    if (AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &group)) {
        (void)CheckTokenMembership(nullptr, group, &member);
        FreeSid(group);
    }
    return member != FALSE;
}

bool hasDriver(const std::string &serial)
{
    for (const auto &device : windowsDfuDevices()) {
        if (device.serial == serial) {
            return device.has_driver;
        }
    }
    return false;
}

class WindowsDriver final : public DfuDriver
{
  public:
    bool mayBeNeeded() const override { return true; }
    void give(const std::string &serial, const CancelCheck &cancelled) const override
    {
        DWORD ended = 0;
        if (administrator()) {
            assignDfuDriver(serial);
        } else {
            ended = asAdministrator(serial, cancelled);
        }
        const auto until = std::chrono::steady_clock::now() + kAppear;
        while (!hasDriver(serial)) {
            if (ended != 0 || std::chrono::steady_clock::now() > until) {
                throw UpdateError(Code::Driver, "Windows still has no driver for the board" +
                                                    (ended != 0 ? ", because that step failed (exit code " + std::to_string(ended) + ")" : std::string()) +
                                                    ". In the terminal of an administrator, `" + command(serial) + "` says why");
            }
            if (cancelled && cancelled()) {
                throw UpdateError(Code::Cancelled, "cancelled while Windows starts the driver");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }

  private:
    static std::string command(const std::string &serial) { return "drivelink-cli firmware driver --port dfu://" + serial + " --yes"; }

    // drivelink-cli, which lies beside every program of DriveLink, does this one step for this one board. Returns its exit code.
    static DWORD asAdministrator(const std::string &serial, const CancelCheck &cancelled)
    {
        if (boardId(serial).empty()) { // it becomes a part of a command line
            throw UpdateError(Code::Driver, "the board has no serial that DriveLink knows");
        }
        const auto program = ownProgram().replace_filename(L"drivelink-cli.exe");
        if (!program.is_absolute()) { // Windows would search for another one
            throw UpdateError(Code::Driver, "DriveLink doesn't find its own folder, so the board gets no driver");
        }
        const auto arguments = L"firmware driver --no-prompt --yes --port dfu://" + std::wstring(serial.begin(), serial.end());
        const auto folder = program.parent_path();
        SHELLEXECUTEINFOW call{};
        call.cbSize = sizeof call;
        call.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        call.lpVerb = L"runas";
        call.lpFile = program.c_str();
        call.lpParameters = arguments.c_str();
        call.lpDirectory = folder.c_str();
        call.nShow = SW_HIDE;
        if (!ShellExecuteExW(&call)) {
            const auto code = GetLastError();
            if (code == ERROR_CANCELLED) {
                throw UpdateError(Code::Driver, "the administrator prompt was declined, so the board has no driver");
            }
            fail("the driver can't be given: " + program.string() + " didn't start", code);
        }
        const std::unique_ptr<void, decltype(&CloseHandle)> process(call.hProcess, CloseHandle);
        const auto until = std::chrono::steady_clock::now() + kAnswer;
        while (process && WaitForSingleObject(process.get(), 200) == WAIT_TIMEOUT) {
            if (cancelled && cancelled()) {
                throw UpdateError(Code::Cancelled, "cancelled while Windows installs the driver");
            }
            if (std::chrono::steady_clock::now() > until) {
                throw UpdateError(Code::Driver, "Windows doesn't finish the installation of the driver");
            }
        }
        DWORD ended = 1;
        return process && GetExitCodeProcess(process.get(), &ended) ? ended : 1;
    }
};
} // namespace

std::vector<DfuDevice> windowsDfuDevices()
{
    std::vector<DfuDevice> found;
    const auto list = connectedUsbDevices();
    eachBoard(list.get(), [&](SP_DEVINFO_DATA &device, const std::string &serial) {
        found.push_back({serial, works(list.get(), device)});
        return false;
    });
    return found;
}

bool windowsHasWinUsb()
{
    const DeviceList list(SetupDiCreateDeviceInfoList(&kUsbDeviceClass, nullptr));
    SP_DRVINFO_DATA_W driver{};
    return list.get() != INVALID_HANDLE_VALUE && findWinUsb(list.get(), nullptr, driver);
}

void assignDfuDriver(const std::string &serial)
{
    if (!administrator()) {
        throw UpdateError(Code::Driver, "only an administrator can give the board a driver");
    }
    const auto list = connectedUsbDevices();
    const bool there = !serial.empty() && eachBoard(list.get(), [&](SP_DEVINFO_DATA &device, const std::string &found) {
        if (found != serial) {
            return false;
        }
        if (!works(list.get(), device)) {
            assign(list.get(), device);
        }
        return true;
    });
    if (!there) {
        throw UpdateError(Code::NoBoard, "no board with the serial " + serial + " is in its USB loader");
    }
}

const DfuDriver &systemDfuDriver()
{
    static const WindowsDriver driver;
    return driver;
}
} // namespace drivelink::update
