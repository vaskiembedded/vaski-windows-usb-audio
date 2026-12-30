// Copyright (c) 2026 Vaski Embedded BV
// SPDX-License-Identifier: GPL-3.0-only
// ============================================================================
// This is part of Vaski Windows USB Audio, which is based on the Microsoft
// Low-Latency Audio driver project. See LICENSE and NOTICE.md.
// ============================================================================

/*++

Module Name:

    main.cpp

Abstract:

    Installs and uninstalls Vaski USB Audio: the driver, the ASIO DLL and the settings program. All files are inside
    this program. It copies itself to the install folder, where Windows starts it to uninstall.

        VaskiUSBAudioSetup.exe               install, or update an older version
        VaskiUSBAudioSetup.exe /uninstall    uninstall
        /quiet                               show nothing. The exit code is 0, 3010 (restart needed) or 1 (failed).

    A setup program with a test-signed driver also carries the test certificate. It asks before it adds that to the
    trusted certificates, and removes it again when it uninstalls.

Environment:

    User mode, Windows 10 version 2004 or later, as administrator

--*/

#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <newdev.h>
#include <setupapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <winternl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "DriverStore.h"
#include "resource.h"

using Microsoft::WRL::ComPtr;

namespace
{

constexpr wchar_t c_Title[] = L"Vaski USB Audio setup";
constexpr wchar_t c_ProductName[] = L"Vaski USB Audio";
constexpr wchar_t c_Company[] = L"Vaski";
constexpr wchar_t c_DriverInf[] = L"VaskiUSBAudio.inf";
constexpr wchar_t c_AsioDll[] = L"VaskiUSBAsio.dll";
constexpr wchar_t c_SettingsProgram[] = L"VaskiUSBAsioControlPanel.exe";
constexpr wchar_t c_SetupProgram[] = L"VaskiUSBAudioSetup.exe";
constexpr wchar_t c_ShortcutName[] = L"\\Vaski USB Audio settings.lnk";
constexpr wchar_t c_UninstallKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VaskiUSBAudio";
constexpr wchar_t c_TestCertificateValue[] = L"TestCertificate";
constexpr DWORD   c_MinimumBuild = 19041;

struct InstalledFile
{
    int             Resource;
    const wchar_t * Name;
};

// The path is relative to the install folder.
constexpr InstalledFile c_Files[] = {
    {IDR_DRIVER_INF, L"Driver\\VaskiUSBAudio.inf"},
    {IDR_DRIVER_SYS, L"Driver\\VaskiUSBAudio.sys"},
    {IDR_DRIVER_CAT, L"Driver\\VaskiUSBAudio.cat"},
    {IDR_ASIO_DLL, c_AsioDll},
    {IDR_SETTINGS_PROGRAM, c_SettingsProgram},
    {IDR_LICENSE, L"LICENSE.txt"}
};

// Up to version 0.1.0.16, the driver had the names of Microsoft's driver. The setup replaces it and keeps its settings.
constexpr wchar_t         c_OldDriverInf[] = L"USBAudio2-ACX.inf";
constexpr const wchar_t * c_OldFiles[] = {L"Driver\\USBAudio2-ACX.inf", L"Driver\\USBAudio2-ACX.sys", L"Driver\\USBAudio2-ACX.cat"};
constexpr wchar_t         c_OldServiceKey[] = L"SYSTEM\\CurrentControlSet\\Services\\USBAudio2-ACX";
constexpr wchar_t         c_ServiceKey[] = L"SYSTEM\\CurrentControlSet\\Services\\VaskiUSBAudio";

// A problem that stops the setup. The text is for the user.
struct SetupError
{
    std::wstring Text;
};

struct Outcome
{
    bool         Succeeded = false;
    bool         RestartNeeded = false;
    bool         DeviceFound = false;
    std::wstring Problems; // What went wrong
};

std::wstring ErrorText(DWORD error)
{
    wchar_t text[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK, nullptr, error, 0, text, ARRAYSIZE(text), nullptr);
    wchar_t number[32]{};
    swprintf_s(number, L"(error 0x%08lX)", error);
    return std::wstring(text) + number;
}

[[noreturn]] void Fail(const std::wstring & what, DWORD error)
{
    throw SetupError{what + L"\n\n" + ErrorText(error)};
}

// ---------------------------------------------------------------------------------------------------------------------
// The files inside this program
// ---------------------------------------------------------------------------------------------------------------------

struct Resource
{
    const BYTE * Data = nullptr;
    DWORD        Size = 0;
};

Resource FindFile(int id)
{
    Resource      resource;
    const HRSRC   found = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    const HGLOBAL loaded = (found != nullptr) ? LoadResource(nullptr, found) : nullptr;
    if (loaded != nullptr)
    {
        resource.Data = static_cast<const BYTE *>(LockResource(loaded));
        resource.Size = SizeofResource(nullptr, found);
    }
    return resource;
}

struct Version
{
    std::wstring Text;
    uint64_t     Number = 0;
};

// The driver version is the version of the whole product. It is only in the INF.
Version PackageVersion()
{
    const Resource inf = FindFile(IDR_DRIVER_INF);
    std::string    text;
    std::copy_if(inf.Data, inf.Data + inf.Size, std::back_inserter(text), [](BYTE c) { return c != 0; }); // Also for UTF-16

    unsigned     part[4]{};
    const size_t line = text.find("\nDriverVer");
    const size_t comma = (line == std::string::npos) ? line : text.find(',', line);
    if ((comma == std::string::npos) || (sscanf_s(text.c_str() + comma, ", %u.%u.%u.%u", &part[0], &part[1], &part[2], &part[3]) != 4))
    {
        throw SetupError{L"This setup program is damaged. Download it again."};
    }

    Version version;
    for (const unsigned number : part)
    {
        version.Number = (version.Number << 16) | (number & 0xFFFF);
    }
    version.Text = driverstore::FormatDriverVersion(version.Number);
    return version;
}

// ---------------------------------------------------------------------------------------------------------------------
// Folders and files
// ---------------------------------------------------------------------------------------------------------------------

std::wstring KnownFolder(const KNOWNFOLDERID & id)
{
    PWSTR         path = nullptr;
    const HRESULT result = SHGetKnownFolderPath(id, 0, nullptr, &path);
    std::wstring  folder = SUCCEEDED(result) ? path : L"";
    CoTaskMemFree(path);
    if (FAILED(result))
    {
        Fail(L"A Windows folder wasn't found.", static_cast<DWORD>(result));
    }
    return folder;
}

std::wstring InstallFolder()
{
    return KnownFolder(FOLDERID_ProgramFiles) + L"\\" + c_ProductName + L"\\";
}

std::wstring ShortcutPath()
{
    return KnownFolder(FOLDERID_CommonPrograms) + c_ShortcutName;
}

std::wstring OwnPath()
{
    wchar_t     path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if ((length == 0) || (length >= ARRAYSIZE(path)))
    {
        throw SetupError{L"The folder of this setup program has a name that is too long. Move it to another folder."};
    }
    return path;
}

bool FileExists(const std::wstring & path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void MakeFolder(const std::wstring & path)
{
    if (!CreateDirectoryW(path.c_str(), nullptr) && (GetLastError() != ERROR_ALREADY_EXISTS))
    {
        Fail(L"The folder " + path + L" couldn't be made.", GetLastError());
    }
}

void WriteWholeFile(const std::wstring & path, const Resource & resource)
{
    if (resource.Data == nullptr)
    {
        throw SetupError{L"This setup program is damaged. Download it again."};
    }

    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD        error = (file == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
    if (error == ERROR_SUCCESS)
    {
        DWORD written = 0;
        if (!WriteFile(file, resource.Data, resource.Size, &written, nullptr))
        {
            error = GetLastError();
        }
        CloseHandle(file);
    }
    if (error != ERROR_SUCCESS)
    {
        Fail(L"The file " + path + L" couldn't be written.", error);
    }
}

// Windows doesn't let anyone write to a program or DLL that is running. Check that before anything changes.
void CheckNothingIsRunning(const std::wstring & folder)
{
    for (const wchar_t * name : {c_AsioDll, c_SettingsProgram})
    {
        const HANDLE file = CreateFileW((folder + name).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        const DWORD  error = GetLastError();
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
        else if (error == ERROR_SHARING_VIOLATION)
        {
            throw SetupError{L"A program is still using Vaski USB Audio.\n\nClose your music programs and the settings window, then try again."};
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Checks of the PC
// ---------------------------------------------------------------------------------------------------------------------

void CheckWindows()
{
    using RtlGetVersionFunction = LONG(WINAPI *)(OSVERSIONINFOW *);

    OSVERSIONINFOW version{sizeof(version)};
    const auto     getVersion = reinterpret_cast<RtlGetVersionFunction>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    if ((getVersion == nullptr) || (getVersion(&version) != 0) || (version.dwBuildNumber < c_MinimumBuild))
    {
        throw SetupError{L"Vaski USB Audio needs Windows 10 version 2004 or later, or Windows 11."};
    }

    USHORT process = 0;
    USHORT native = 0;
    if (!IsWow64Process2(GetCurrentProcess(), &process, &native))
    {
        Fail(L"The processor type of this PC couldn't be checked.", GetLastError());
    }
#ifdef _M_ARM64
    if (native != IMAGE_FILE_MACHINE_ARM64)
    {
        throw SetupError{L"This setup program is for PCs with an ARM64 processor. Use the x64 setup program on this PC."};
    }
#else
    if (native != IMAGE_FILE_MACHINE_AMD64)
    {
        throw SetupError{L"This setup program is for PCs with an x64 processor. Use the ARM64 setup program on this PC."};
    }
#endif
}

bool IsTestSigningOn()
{
    struct CodeIntegrityInformation
    {
        ULONG Length;
        ULONG Options;
    };
    constexpr auto  c_CodeIntegrityInformation = static_cast<SYSTEM_INFORMATION_CLASS>(103);
    constexpr ULONG c_TestSigning = 0x02;
    using QueryFunction = LONG(WINAPI *)(SYSTEM_INFORMATION_CLASS, PVOID, ULONG, PULONG);

    CodeIntegrityInformation information{sizeof(information), 0};
    const auto               query = reinterpret_cast<QueryFunction>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    return (query != nullptr) && (query(c_CodeIntegrityInformation, &information, sizeof(information), nullptr) == 0) && ((information.Options & c_TestSigning) != 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// Test certificate
// ---------------------------------------------------------------------------------------------------------------------

constexpr const wchar_t * c_CertificateStores[] = {L"Root", L"TrustedPublisher"};

HCERTSTORE OpenMachineStore(const wchar_t * name)
{
    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE | CERT_STORE_OPEN_EXISTING_FLAG, name);
}

std::vector<BYTE> Thumbprint(const Resource & certificate)
{
    std::vector<BYTE>    hash;
    const PCCERT_CONTEXT context = CertCreateCertificateContext(X509_ASN_ENCODING, certificate.Data, certificate.Size);
    if (context != nullptr)
    {
        DWORD size = 20;
        hash.resize(size);
        if (!CertGetCertificateContextProperty(context, CERT_SHA1_HASH_PROP_ID, hash.data(), &size))
        {
            hash.clear();
        }
        CertFreeCertificateContext(context);
    }
    return hash;
}

PCCERT_CONTEXT FindCertificate(HCERTSTORE store, std::vector<BYTE> & thumbprint)
{
    CRYPT_HASH_BLOB hash{static_cast<DWORD>(thumbprint.size()), thumbprint.data()};
    return CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_SHA1_HASH, &hash, nullptr);
}

bool IsTrusted(const wchar_t * storeName, std::vector<BYTE> & thumbprint)
{
    bool             found = false;
    const HCERTSTORE store = OpenMachineStore(storeName);
    if (store != nullptr)
    {
        const PCCERT_CONTEXT context = FindCertificate(store, thumbprint);
        found = (context != nullptr);
        CertFreeCertificateContext(context);
        CertCloseStore(store, 0);
    }
    return found;
}

void TrustCertificate(const Resource & certificate)
{
    for (const wchar_t * name : c_CertificateStores)
    {
        const HCERTSTORE store = OpenMachineStore(name);
        const bool       added = (store != nullptr) && CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, certificate.Data, certificate.Size, CERT_STORE_ADD_REPLACE_EXISTING, nullptr);
        const DWORD      error = GetLastError();
        if (store != nullptr)
        {
            CertCloseStore(store, 0);
        }
        if (!added)
        {
            Fail(L"The test certificate couldn't be added.", error);
        }
    }
}

bool RemoveCertificate(std::vector<BYTE> & thumbprint)
{
    bool removed = true;
    for (const wchar_t * name : c_CertificateStores)
    {
        const HCERTSTORE store = OpenMachineStore(name);
        if (store == nullptr)
        {
            removed = false;
            continue;
        }
        const PCCERT_CONTEXT context = FindCertificate(store, thumbprint);
        if (context != nullptr)
        {
            removed = CertDeleteCertificateFromStore(context) && removed; // Also frees the context
        }
        CertCloseStore(store, 0);
    }
    return removed;
}

// The thumbprint of the certificate that this program added. It is empty if the certificate was already there.
std::vector<BYTE> AddedCertificate()
{
    std::vector<BYTE> thumbprint(20);
    DWORD             size = static_cast<DWORD>(thumbprint.size());
    if ((RegGetValueW(HKEY_LOCAL_MACHINE, c_UninstallKey, c_TestCertificateValue, RRF_RT_REG_BINARY, nullptr, thumbprint.data(), &size) != ERROR_SUCCESS) || (size != thumbprint.size()))
    {
        thumbprint.clear();
    }
    return thumbprint;
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry and Start menu
// ---------------------------------------------------------------------------------------------------------------------

void SetUninstallValue(const wchar_t * name, DWORD type, const void * data, size_t size)
{
    const LSTATUS status = RegSetKeyValueW(HKEY_LOCAL_MACHINE, c_UninstallKey, name, type, data, static_cast<DWORD>(size));
    if (status != ERROR_SUCCESS)
    {
        Fail(L"The entry in the list of installed apps couldn't be made.", static_cast<DWORD>(status));
    }
}

void SetUninstallText(const wchar_t * name, const std::wstring & text)
{
    SetUninstallValue(name, REG_SZ, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
}

void SetUninstallNumber(const wchar_t * name, DWORD number)
{
    SetUninstallValue(name, REG_DWORD, &number, sizeof(number));
}

void AddToInstalledApps(const std::wstring & folder, const Version & version)
{
    DWORD size = 0;
    for (const InstalledFile & file : c_Files)
    {
        size += FindFile(file.Resource).Size;
    }

    const std::wstring uninstall = L"\"" + folder + c_SetupProgram + L"\" /uninstall";
    SetUninstallText(L"DisplayName", c_ProductName);
    SetUninstallText(L"DisplayVersion", version.Text);
    SetUninstallText(L"Publisher", c_Company);
    SetUninstallText(L"DisplayIcon", folder + c_SettingsProgram);
    SetUninstallText(L"InstallLocation", folder);
    SetUninstallText(L"UninstallString", uninstall);
    SetUninstallText(L"QuietUninstallString", uninstall + L" /quiet");
    SetUninstallNumber(L"EstimatedSize", size * 2 / 1024); // The copy of this program holds the files again
    SetUninstallNumber(L"NoModify", 1);
    SetUninstallNumber(L"NoRepair", 1);
}

void AddShortcut(const std::wstring & folder)
{
    ComPtr<IShellLinkW>  link;
    ComPtr<IPersistFile> file;
    HRESULT              result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (SUCCEEDED(result))
    {
        result = link->SetPath((folder + c_SettingsProgram).c_str());
    }
    if (SUCCEEDED(result))
    {
        result = link->SetWorkingDirectory(folder.c_str());
    }
    if (SUCCEEDED(result))
    {
        result = link.As(&file);
    }
    if (SUCCEEDED(result))
    {
        result = file->Save(ShortcutPath().c_str(), TRUE);
    }
    if (FAILED(result))
    {
        Fail(L"The Start menu shortcut couldn't be made.", static_cast<DWORD>(result));
    }
}

// Lets the ASIO DLL add itself to, or remove itself from, the list of drivers of music programs.
HRESULT CallAsioDll(const std::wstring & folder, const char * function)
{
    using RegisterFunction = HRESULT(WINAPI *)();

    const HMODULE dll = LoadLibraryExW((folder + c_AsioDll).c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dll == nullptr)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    const auto    call = reinterpret_cast<RegisterFunction>(GetProcAddress(dll, function));
    const HRESULT result = (call != nullptr) ? call() : HRESULT_FROM_WIN32(GetLastError());
    FreeLibrary(dll);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Driver
// ---------------------------------------------------------------------------------------------------------------------

// Every version of this driver that Windows has, newest first
std::vector<driverstore::DriverPackage> FindOwnPackages()
{
    auto packages = driverstore::FindDriverPackages(c_DriverInf, c_Company);
    for (auto & package : driverstore::FindDriverPackages(c_OldDriverInf, c_Company))
    {
        packages.push_back(std::move(package));
    }
    std::stable_sort(packages.begin(), packages.end(), [](const auto & left, const auto & right) { return left.VersionNumber > right.VersionNumber; });
    return packages;
}

// Copies the settings that the driver doesn't have yet under its new name: those of each model, in a key such as
// "VID_AA54&PID_7F0B", and the device of the music programs. Without them, the driver uses its defaults, so a failure
// doesn't stop the setup. Windows makes the new service when it installs the driver on the first device.
void CopyOldSettings()
{
    constexpr wchar_t c_Models[] = L"VID_AA54&";
    constexpr wchar_t c_AsioDevice[] = L"AsioDevice";
    constexpr wchar_t c_Parameters[] = L"Parameters";

    HKEY oldService = nullptr;
    HKEY newService = nullptr;
    HKEY oldKey = nullptr;
    HKEY newKey = nullptr;
    if ((RegOpenKeyExW(HKEY_LOCAL_MACHINE, c_OldServiceKey, 0, KEY_READ, &oldService) == ERROR_SUCCESS) &&
        (RegOpenKeyExW(HKEY_LOCAL_MACHINE, c_ServiceKey, 0, KEY_READ | KEY_WRITE, &newService) == ERROR_SUCCESS))
    {
        wchar_t device[1024]{};
        DWORD   size = sizeof(device);
        if ((RegGetValueW(newService, nullptr, c_AsioDevice, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_FILE_NOT_FOUND) &&
            (RegGetValueW(oldService, nullptr, c_AsioDevice, RRF_RT_REG_SZ, nullptr, device, &size) == ERROR_SUCCESS))
        {
            RegSetValueExW(newService, c_AsioDevice, 0, REG_SZ, reinterpret_cast<const BYTE *>(device), size);
        }

        if ((RegOpenKeyExW(oldService, c_Parameters, 0, KEY_READ, &oldKey) == ERROR_SUCCESS) &&
            (RegCreateKeyExW(newService, c_Parameters, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &newKey, nullptr) == ERROR_SUCCESS))
        {
            wchar_t name[256]{};
            DWORD   length = ARRAYSIZE(name);
            for (DWORD index = 0; RegEnumKeyExW(oldKey, index, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++index)
            {
                HKEY  model = nullptr;
                DWORD settings = 0;
                if ((_wcsnicmp(name, c_Models, ARRAYSIZE(c_Models) - 1) == 0) &&
                    (RegCreateKeyExW(newKey, name, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &model, nullptr) == ERROR_SUCCESS)) // RegCopyTree also copies the permissions
                {
                    if ((RegQueryInfoKeyW(model, nullptr, nullptr, nullptr, &settings, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) && (settings == 0))
                    {
                        RegCopyTreeW(oldKey, name, model);
                    }
                    RegCloseKey(model);
                }
                length = ARRAYSIZE(name);
            }
        }
    }
    for (const HKEY key : {newKey, oldKey, newService, oldService})
    {
        if (key != nullptr)
        {
            RegCloseKey(key);
        }
    }
}

void InstallDriver(const std::wstring & inf, Outcome & outcome)
{
    // This gives the name that Windows uses for this driver package. If Windows already has the same package, nothing
    // changes.
    wchar_t published[MAX_PATH]{};
    if (!SetupCopyOEMInfW(inf.c_str(), nullptr, SPOST_PATH, 0, published, ARRAYSIZE(published), nullptr, nullptr))
    {
        Fail(L"Windows didn't accept the driver.", GetLastError());
    }
    const std::wstring name = driverstore::FileNameOnly(published);

    // Windows says that there are no more items when every connected device already has this driver.
    BOOL restart = FALSE;
    if (!DiInstallDriverW(nullptr, inf.c_str(), 0, &restart) && (GetLastError() != ERROR_NO_MORE_ITEMS))
    {
        Fail(L"The driver couldn't be installed.", GetLastError());
    }
    outcome.RestartNeeded = outcome.RestartNeeded || (restart != FALSE);

    // Windows only replaces a driver with a better one. Move devices that still use another build of the same version,
    // then remove the packages that no device needs any more.
    std::wstring              store;
    std::vector<std::wstring> others;
    for (const auto & package : FindOwnPackages())
    {
        if (driverstore::EqualsNoCase(package.PublishedName, name))
        {
            store = package.DriverStoreInfPath;
        }
        else
        {
            others.push_back(package.PublishedName);
        }
    }
    if (!store.empty())
    {
        for (const auto & device : driverstore::FindDevicesUsingPublishedInfs(others))
        {
            const auto moved = driverstore::InstallDriverFromInf(device, store);
            if (!moved.Succeeded)
            {
                Fail(L"A connected device kept its older driver.", moved.Error);
            }
            outcome.RestartNeeded = outcome.RestartNeeded || moved.RebootRequired;
        }
        for (const auto & other : others)
        {
            SetupUninstallOEMInfW(other.c_str(), 0, nullptr); // Windows keeps it if a device still uses it
        }
    }
    outcome.DeviceFound = !driverstore::FindDevicesUsingPublishedInfs({name}).empty();
}

// The devices go back to the driver of Windows.
void UninstallDriver(Outcome & outcome)
{
    for (const auto & package : FindOwnPackages())
    {
        BOOL restart = FALSE;
        if (DiUninstallDriverW(nullptr, package.DriverStoreInfPath.c_str(), 0, &restart))
        {
            outcome.RestartNeeded = outcome.RestartNeeded || (restart != FALSE);
        }
        else
        {
            outcome.Problems += L"Driver version " + package.Version + L" couldn't be removed. " + ErrorText(GetLastError()) + L"\n";
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Install and uninstall
// ---------------------------------------------------------------------------------------------------------------------

// Everything that can be checked before something changes
void CheckBeforeInstall(const Version & version, bool quiet)
{
    CheckWindows();
    CheckNothingIsRunning(InstallFolder());

    const auto packages = FindOwnPackages(); // Newest first
    if (!packages.empty() && (packages.front().VersionNumber > version.Number))
    {
        throw SetupError{L"This PC has a newer version, " + packages.front().Version + L". Uninstall that one first if you want version " + version.Text + L"."};
    }

    const Resource certificate = FindFile(IDR_TEST_CERTIFICATE);
    if (certificate.Data != nullptr)
    {
        if (!IsTestSigningOn())
        {
            throw SetupError{L"This is a test version. Windows only starts its driver when test signing is on.\n\nTurn off Secure Boot, run \"bcdedit /set testsigning on\" as administrator and restart. Then start this setup again."};
        }
        auto thumbprint = Thumbprint(certificate);
        if (quiet && !(IsTrusted(c_CertificateStores[0], thumbprint) && IsTrusted(c_CertificateStores[1], thumbprint)))
        {
            throw SetupError{L"This test version needs permission to add its test certificate. Start it without /quiet."};
        }
    }
}

void Install(const Version & version, Outcome & outcome)
{
    const std::wstring folder = InstallFolder();
    CheckNothingIsRunning(folder);

    MakeFolder(folder);
    MakeFolder(folder + L"Driver");
    for (const InstalledFile & file : c_Files)
    {
        WriteWholeFile(folder + file.Name, FindFile(file.Resource));
    }
    const std::wstring own = OwnPath();
    if (!driverstore::EqualsNoCase(own, folder + c_SetupProgram) && !CopyFileW(own.c_str(), (folder + c_SetupProgram).c_str(), FALSE))
    {
        Fail(L"The setup program couldn't be copied.", GetLastError());
    }

    // From here on, a setup that fails can be removed from the list of installed apps.
    AddToInstalledApps(folder, version);

    const Resource certificate = FindFile(IDR_TEST_CERTIFICATE);
    auto           previous = AddedCertificate();
    auto           current = (certificate.Data != nullptr) ? Thumbprint(certificate) : std::vector<BYTE>{};
    if (!current.empty())
    {
        const bool inRoot = IsTrusted(c_CertificateStores[0], current);
        const bool inPublishers = IsTrusted(c_CertificateStores[1], current);
        if (!inRoot && !inPublishers && previous.empty())
        {
            SetUninstallValue(c_TestCertificateValue, REG_BINARY, current.data(), current.size());
        }
        if (!inRoot || !inPublishers)
        {
            TrustCertificate(certificate);
        }
    }

    InstallDriver(folder + L"Driver\\" + c_DriverInf, outcome);
    CopyOldSettings();

    // An older test version may have added a certificate that this version doesn't need.
    if (!previous.empty() && (previous != current) && RemoveCertificate(previous))
    {
        if (current.empty())
        {
            RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, c_UninstallKey, c_TestCertificateValue);
        }
        else
        {
            SetUninstallValue(c_TestCertificateValue, REG_BINARY, current.data(), current.size());
        }
    }

    for (const wchar_t * file : c_OldFiles)
    {
        DeleteFileW((folder + file).c_str());
    }

    const HRESULT registered = CallAsioDll(folder, "DllRegisterServer");
    if (FAILED(registered))
    {
        Fail(L"The driver for music programs couldn't be added.", static_cast<DWORD>(registered));
    }
    AddShortcut(folder);
}

// A running program can't delete itself, but it can move itself out of its folder.
void DeleteOwnCopy(const std::wstring & folder)
{
    const std::wstring copy = folder + c_SetupProgram;
    if (!FileExists(copy) || DeleteFileW(copy.c_str()))
    {
        return;
    }

    GUID    id{};
    wchar_t name[40]{};
    wchar_t windows[MAX_PATH]{};
    if (SUCCEEDED(CoCreateGuid(&id)) && (StringFromGUID2(id, name, ARRAYSIZE(name)) != 0) && (GetSystemWindowsDirectoryW(windows, ARRAYSIZE(windows)) != 0))
    {
        const std::wstring moved = std::wstring(windows) + L"\\Temp\\" + name + L".tmp";
        if (MoveFileExW(copy.c_str(), moved.c_str(), 0))
        {
            MoveFileExW(moved.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            return;
        }
    }
    MoveFileExW(copy.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    MoveFileExW(folder.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

void Uninstall(Outcome & outcome)
{
    const std::wstring folder = InstallFolder();
    CheckNothingIsRunning(folder);

    if (FileExists(folder + c_AsioDll))
    {
        const HRESULT result = CallAsioDll(folder, "DllUnregisterServer");
        if (FAILED(result))
        {
            outcome.Problems += L"The driver for music programs couldn't be removed from their list. " + ErrorText(static_cast<DWORD>(result)) + L"\n";
        }
    }

    UninstallDriver(outcome);

    auto certificate = AddedCertificate();
    if (!certificate.empty() && !RemoveCertificate(certificate))
    {
        outcome.Problems += L"The test certificate couldn't be removed.\n";
    }

    // Keep the entry in the list of installed apps, and this program, if there is still something to remove.
    if (!outcome.Problems.empty())
    {
        return;
    }

    DeleteFileW(ShortcutPath().c_str());
    for (const InstalledFile & file : c_Files)
    {
        const std::wstring path = folder + file.Name;
        if (FileExists(path) && !DeleteFileW(path.c_str()))
        {
            outcome.Problems += L"The file " + path + L" couldn't be deleted. " + ErrorText(GetLastError()) + L"\n";
        }
    }
    RemoveDirectoryW((folder + L"Driver").c_str());
    if (outcome.Problems.empty())
    {
        DeleteOwnCopy(folder);
        RemoveDirectoryW(folder.c_str()); // Stays if someone put other files there
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, c_UninstallKey);
    }
}

Outcome Run(bool uninstall, const Version & version)
{
    Outcome       outcome;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try
    {
        if (uninstall)
        {
            Uninstall(outcome);
        }
        else
        {
            Install(version, outcome);
        }
        outcome.Succeeded = outcome.Problems.empty();
    }
    catch (const SetupError & error)
    {
        outcome.Problems += error.Text;
    }
    catch (const std::exception &)
    {
        outcome.Problems += L"There isn't enough memory.";
    }
    if (SUCCEEDED(initialized))
    {
        CoUninitialize();
    }
    return outcome;
}

// ---------------------------------------------------------------------------------------------------------------------
// Windows
// ---------------------------------------------------------------------------------------------------------------------

// Someone who works in another window during the setup must still see that it is done. Windows doesn't let a program in
// the background take the keyboard, but it can put its window on top and flash its taskbar button.
HRESULT CALLBACK MessageCallback(HWND window, UINT message, WPARAM, LPARAM, LONG_PTR)
{
    if (message == TDN_CREATED)
    {
        constexpr UINT c_KeepPlace = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, c_KeepPlace);
        SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, c_KeepPlace);
        if (!SetForegroundWindow(window))
        {
            FLASHWINFO flash{sizeof(flash), window, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&flash);
        }
    }
    return S_OK;
}

void ShowMessage(PCWSTR icon, const std::wstring & instruction, const std::wstring & text)
{
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    config.pszWindowTitle = c_Title;
    config.pszMainIcon = icon;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = text.c_str();
    config.pfCallback = MessageCallback;
    TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
}

bool Ask(const std::wstring & instruction, const std::wstring & text, const wchar_t * action)
{
    const TASKDIALOG_BUTTON button{IDOK, action};
    TASKDIALOGCONFIG        config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = c_Title;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = text.c_str();
    config.pButtons = &button;
    config.cButtons = 1;
    config.nDefaultButton = IDOK;

    int pressed = IDCANCEL;
    return SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) && (pressed == IDOK);
}

struct Progress
{
    bool              Uninstall;
    const Version *   ProductVersion;
    Outcome           Result;
    std::thread       Worker;
    std::atomic<bool> Done{false};
};

HRESULT CALLBACK ProgressCallback(HWND window, UINT message, WPARAM, LPARAM, LONG_PTR data)
{
    auto & progress = *reinterpret_cast<Progress *>(data);
    switch (message)
    {
    case TDN_CREATED:
        SendMessageW(window, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
        SendMessageW(window, TDM_ENABLE_BUTTON, IDCLOSE, FALSE);
        progress.Worker = std::thread([&progress, window]() {
            progress.Result = Run(progress.Uninstall, *progress.ProductVersion);
            progress.Done = true;
            PostMessageW(window, TDM_ENABLE_BUTTON, IDCLOSE, TRUE);
            PostMessageW(window, TDM_CLICK_BUTTON, IDCLOSE, 0);
        });
        break;

    case TDN_BUTTON_CLICKED:
        return progress.Done ? S_OK : S_FALSE; // Stay open until the work is done
    }
    return S_OK;
}

Outcome RunWithProgress(bool uninstall, const Version & version)
{
    Progress progress{uninstall, &version, {}, {}};

    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    config.pszWindowTitle = c_Title;
    config.pszMainInstruction = uninstall ? L"Uninstalling Vaski USB Audio" : L"Installing Vaski USB Audio";
    config.pszContent = L"The sound of your device stops for a moment.";
    config.pfCallback = ProgressCallback;
    config.lpCallbackData = reinterpret_cast<LONG_PTR>(&progress);

    if (FAILED(TaskDialogIndirect(&config, nullptr, nullptr, nullptr)) && !progress.Worker.joinable())
    {
        return Run(uninstall, version);
    }
    progress.Worker.join();
    return progress.Result;
}

void ShowOutcome(bool uninstall, const Outcome & outcome)
{
    if (!outcome.Succeeded)
    {
        ShowMessage(TD_ERROR_ICON, uninstall ? L"Vaski USB Audio wasn't completely uninstalled" : L"Vaski USB Audio wasn't installed", outcome.Problems);
        return;
    }

    std::wstring text;
    if (!uninstall)
    {
        text = outcome.DeviceFound ? L"Your device is ready to use." : L"Connect your device to start using it.";
        text += L" You can change its settings with \"Vaski USB Audio settings\" in the Start menu.";
    }
    if (outcome.RestartNeeded)
    {
        text += (text.empty() ? L"" : L"\n\n");
        text += L"Restart Windows to finish.";
    }
    ShowMessage(TD_INFORMATION_ICON, uninstall ? L"Vaski USB Audio is uninstalled" : L"Vaski USB Audio is installed", text);
}

int Main(bool uninstall, bool quiet)
{
    Outcome outcome;
    try
    {
        Version version;
        if (uninstall)
        {
            CheckNothingIsRunning(InstallFolder());
            if (!quiet && !Ask(L"Uninstall Vaski USB Audio?", L"Your device goes back to the driver of Windows.", L"Uninstall"))
            {
                return ERROR_CANCELLED;
            }
        }
        else
        {
            version = PackageVersion();
            CheckBeforeInstall(version, quiet);

            std::wstring   text = L"Version " + version.Text + L". This installs the driver, support for music programs and the settings program.";
            const Resource certificate = FindFile(IDR_TEST_CERTIFICATE);
            if (certificate.Data != nullptr)
            {
                auto thumbprint = Thumbprint(certificate);
                text += L"\n\nThis is a test version, only for PCs that are used for testing.";
                if (!IsTrusted(c_CertificateStores[0], thumbprint) || !IsTrusted(c_CertificateStores[1], thumbprint))
                {
                    text += L" It adds a test certificate to this PC. Windows then trusts everything that is signed with that certificate, until you uninstall Vaski USB Audio.";
                }
            }
            if (!quiet && !Ask(L"Install Vaski USB Audio?", text, L"Install"))
            {
                return ERROR_CANCELLED;
            }
        }
        outcome = quiet ? Run(uninstall, version) : RunWithProgress(uninstall, version);
    }
    catch (const SetupError & error)
    {
        outcome.Problems = error.Text;
    }

    if (!quiet)
    {
        ShowOutcome(uninstall, outcome);
    }
    return !outcome.Succeeded ? 1 : (outcome.RestartNeeded ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS);
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    // This program runs as administrator. Don't load DLLs from the folder that it was downloaded to.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    // Windows can't remove the install folder while it is the current folder of a program.
    wchar_t system[MAX_PATH]{};
    if (GetSystemDirectoryW(system, ARRAYSIZE(system)) != 0)
    {
        SetCurrentDirectoryW(system);
    }

    bool    uninstall = false;
    bool    quiet = false;
    int     count = 0;
    PWSTR * arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; (arguments != nullptr) && (i < count); i++)
    {
        uninstall = uninstall || (_wcsicmp(arguments[i], L"/uninstall") == 0);
        quiet = quiet || (_wcsicmp(arguments[i], L"/quiet") == 0);
    }
    LocalFree(arguments);

    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Global\\VaskiUSBAudioSetup");
    if ((mutex == nullptr) || (GetLastError() == ERROR_ALREADY_EXISTS))
    {
        if (!quiet)
        {
            ShowMessage(TD_INFORMATION_ICON, L"The setup is already running", L"Finish or close the other setup window first.");
        }
        return 1;
    }
    const int result = Main(uninstall, quiet);
    CloseHandle(mutex);
    return result;
}
