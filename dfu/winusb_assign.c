// DU1 trial: give a present USB device Windows' own WinUSB driver, as Device Manager's "WinUsb Device" does.
// winusb_assign --list | --show VID PID | --assign VID PID   (--assign needs an administrator)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <newdev.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include <string.h>

static const GUID USB_DEVICE_CLASS = {0x88bae032, 0x5a81, 0x49f0, {0xbc, 0x3d, 0xa4, 0xff, 0x13, 0x82, 0x16, 0xd6}};
#define INTERFACE_GUID "{6C1B5C1E-3C0B-4D2B-9B0E-D1D1D1D10483}"

static void fail(const char *what) { printf("FAILED %s: 0x%08lx\n", what, GetLastError()); }
static void property(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD id, const char *name)
{
    char text[1024] = {0};
    if (SetupDiGetDeviceRegistryPropertyA(set, dev, id, NULL, (BYTE *)text, sizeof text - 2, NULL)) { printf("  %-14s %s\n", name, text); }
    else { printf("  %-14s -\n", name); }
}
static void show(HDEVINFO set, SP_DEVINFO_DATA *dev)
{
    char id[256]; ULONG status = 0, problem = 0;
    SetupDiGetDeviceInstanceIdA(set, dev, id, sizeof id, NULL);
    CM_Get_DevNode_Status(&status, &problem, dev->DevInst, 0);
    printf("%s\n  status 0x%08lx, problem code %lu\n", id, status, problem);
    property(set, dev, SPDRP_DEVICEDESC, "description"); property(set, dev, SPDRP_MFG, "manufacturer");
    property(set, dev, SPDRP_SERVICE, "service"); property(set, dev, SPDRP_CLASS, "class"); property(set, dev, SPDRP_DRIVER, "driver key");
    property(set, dev, SPDRP_COMPATIBLEIDS, "compatible id");
}
// The driver node of the inbox winusb.inf whose hardware ID is USB\MS_COMP_WINUSB. The name is translated, the ID isn't.
// Unicode: DiInstallDevice has no ANSI form, and refuses an SP_DRVINFO_DATA_A with ERROR_INVALID_PARAMETER.
static BOOL find_driver(HDEVINFO set, SP_DEVINFO_DATA *dev, SP_DRVINFO_DATA_W *found)
{
    SP_DEVINSTALL_PARAMS_W params = {.cbSize = sizeof params};
    if (!SetupDiGetDeviceInstallParamsW(set, dev, &params)) { fail("get install params"); return FALSE; }
    GetWindowsDirectoryW(params.DriverPath, MAX_PATH); wcscat(params.DriverPath, L"\\INF\\winusb.inf");
    params.Flags |= DI_ENUMSINGLEINF; params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (!SetupDiSetDeviceInstallParamsW(set, dev, &params)) { fail("set install params"); return FALSE; }
    if (!SetupDiBuildDriverInfoList(set, dev, SPDIT_CLASSDRIVER)) { fail("build driver list"); return FALSE; }
    BOOL ok = FALSE;
    for (DWORD i = 0;; ++i) {
        SP_DRVINFO_DATA_W drv = {.cbSize = sizeof drv};
        if (!SetupDiEnumDriverInfoW(set, dev, SPDIT_CLASSDRIVER, i, &drv)) { break; }
        union { SP_DRVINFO_DETAIL_DATA_W d; char room[8192]; } detail = {0}; detail.d.cbSize = sizeof detail.d;
        SetupDiGetDriverInfoDetailW(set, dev, &drv, &detail.d, sizeof detail, NULL);
        printf("driver node: %ls | %ls | %ls | %ls\n", drv.Description, drv.ProviderName, detail.d.HardwareID, detail.d.InfFileName);
        if (!_wcsicmp(detail.d.HardwareID, L"USB\\MS_COMP_WINUSB") || !_wcsicmp(detail.d.HardwareID + wcslen(detail.d.HardwareID) + 1, L"USB\\MS_COMP_WINUSB")) { *found = drv; ok = TRUE; }
    }
    return ok;
}
int main(int argc, char **argv)
{
    SP_DRVINFO_DATA_W drv = {.cbSize = sizeof drv};
    if (argc == 2 && !strcmp(argv[1], "--list")) {
        HDEVINFO set = SetupDiCreateDeviceInfoList(&USB_DEVICE_CLASS, NULL);
        BOOL ok = find_driver(set, NULL, &drv); printf("inbox WinUSB driver: %s\n", ok ? "found" : "NOT found"); return !ok;
    }
    if (argc != 4) { puts("--list | --show VID PID | --assign VID PID"); return 1; }
    char want[64]; snprintf(want, sizeof want, "USB\\VID_%s&PID_%s", argv[2], argv[3]);
    const BOOL assign = !strcmp(argv[1], "--assign");
    HDEVINFO set = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA dev = {.cbSize = sizeof dev}; int count = 0;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
        char ids[1024] = {0};
        SetupDiGetDeviceRegistryPropertyA(set, &dev, SPDRP_HARDWAREID, NULL, (BYTE *)ids, sizeof ids - 2, NULL);
        if (_strnicmp(ids, want, strlen(want))) { continue; }
        ++count; show(set, &dev);
        if (!assign) { continue; }
        char guid[64] = "{88bae032-5a81-49f0-bc3d-a4ff138216d6}";
        if (!SetupDiSetDeviceRegistryPropertyA(set, &dev, SPDRP_CLASSGUID, (BYTE *)guid, (DWORD)strlen(guid) + 1)) { fail("set class"); return 2; }
        if (!find_driver(set, &dev, &drv)) { puts("no inbox WinUSB driver"); return 2; }
        BOOL reboot = FALSE;
        if (!DiInstallDevice(NULL, set, &dev, (PSP_DRVINFO_DATA)&drv, 0, &reboot)) { fail("DiInstallDevice"); return 2; }
        printf("installed, reboot needed: %d\n", reboot);
        HKEY key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_SET_VALUE);
        if (key == INVALID_HANDLE_VALUE) { fail("open device key"); return 2; }
        static const char guids[] = INTERFACE_GUID "\0";
        LSTATUS r = RegSetValueExA(key, "DeviceInterfaceGUIDs", 0, REG_MULTI_SZ, (const BYTE *)guids, sizeof guids);
        RegCloseKey(key); printf("interface GUID: %ld\n", r);
        SP_PROPCHANGE_PARAMS change = {.ClassInstallHeader = {sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE}, .StateChange = DICS_PROPCHANGE, .Scope = DICS_FLAG_GLOBAL};
        if (!SetupDiSetClassInstallParamsA(set, &dev, &change.ClassInstallHeader, sizeof change) || !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &dev)) { fail("restart device"); }
        show(set, &dev);
    }
    printf("%d device(s) with %s\n", count, want);
    return count ? 0 : 3;
}
