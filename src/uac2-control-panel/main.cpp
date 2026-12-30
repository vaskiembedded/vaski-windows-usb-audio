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

    A single dialog for the settings of the USB audio devices that use this driver:

    - the device that the other settings are for, and that ASIO applications use
    - the sample rate of ordinary Windows sound, which the driver restores after an exclusive mode or ASIO application
    - the buffer size of ASIO applications, which also sets how much the driver itself buffers for other programs
    - Safe Mode, which keeps more output queued
    - the stereo output that Windows uses by default

    The ASIO driver starts this program, by its file name, when an application opens the ASIO control panel.

Environment:

    User mode, Windows 10 version 2004 or later

--*/

#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <windowsx.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <devicetopology.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <setupapi.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "AsioDeviceChoice.h"
#include "UAC_User.h"
#include "resource.h"

using Microsoft::WRL::ComPtr;

namespace
{

constexpr wchar_t  c_ServiceName[] = L"VaskiUSBAudio";
constexpr UINT_PTR c_StatusTimer = 1;
constexpr UINT     c_StatusTimerMs = 1000;
constexpr UINT_PTR c_ApplyTimer = 2;
constexpr UINT     c_ApplyTimerMs = 400; // The arrow keys and the mouse wheel go through all values of a closed list
constexpr UINT     c_ApplyMessage = WM_APP;
constexpr UINT     c_LogoMessage = WM_APP + 1;
constexpr int      c_LogoHeight = 40; // In pixels at 96 DPI

// The settings that the user changed and that aren't applied yet
constexpr ULONG c_DeviceChanged = 1;
constexpr ULONG c_SampleRateChanged = 2;
constexpr ULONG c_BufferSizeChanged = 4;
constexpr ULONG c_SafeModeChanged = 8;
constexpr ULONG c_OutputChanged = 16;

// The bit order is the one of UAC_AUDIO_PROPERTY::SupportedSampleRate.
constexpr ULONG c_SampleRates[] = {11025, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000, 705600, 768000};

// Sizes from the driver's settings table that are practical for applications.
constexpr ULONG c_BufferSizes[] = {32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048};

// Windows has no public interface to set the default device and the shared mode format. This is the one that its own
// Sound settings use. It is the same in Windows 10 and 11.
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX *, WAVEFORMATEX *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, BOOL, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, BOOL, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, BOOL) = 0;
};
class __declspec(uuid("870af99c-171d-4f9e-af0d-e63df40c2bc9")) CPolicyConfigClient;

struct Endpoint
{
    std::wstring id;
    std::wstring name;
    bool         isInput;
};

struct Device
{
    std::wstring path; // Interface path of the driver
    std::wstring name;

    bool operator==(const Device & other) const
    {
        return (path == other.path) && (name == other.name);
    }
};

struct DeviceState
{
    ULONG             supportedSampleRates;
    ULONG             bufferSize;
    ULONG             safeMode;
    UAC_SHARING_STATE sharing;
};

std::vector<Device>   g_devices;        // The connected devices, in the order of the list in the dialog
std::wstring          g_devicePath;     // The one that is shown, empty if there is none
std::wstring          g_savedAsioPath;  // The one that was chosen for ASIO, which may not be connected
ULONG                 g_changed = 0;   // Bits of the settings above
std::vector<Endpoint> g_endpoints;  // The Windows inputs and outputs of that device
DeviceState           g_state{};    // As last shown in the dialog
std::wstring          g_defaultOutputId;
bool                  g_isAvailable = false; // The device answered when the dialog was last filled
bool                  g_isBusy = false;      // Windows can deliver other messages while a call to its audio service runs
bool                  g_isClosing = false;   // The user closed the dialog while it was busy

//
// Driver
//

// The device is opened for each request, because an open handle would stop Windows from updating the driver.
DWORD DriverProperty(const std::wstring & path, KsPropertyUACLowLatencyAudio id, bool set, void * value, ULONG size)
{
    HANDLE device = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE)
    {
        return GetLastError();
    }

    KSPROPERTY property{};
    property.Set = KSPROPSETID_LowLatencyAudio;
    property.Id = toInt(id);
    property.Flags = set ? KSPROPERTY_TYPE_SET : KSPROPERTY_TYPE_GET;

    ULONG bytesReturned = 0;
    DWORD error = DeviceIoControl(device, IOCTL_KS_PROPERTY, &property, sizeof(property), value, size, &bytesReturned, nullptr) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(device);
    return error;
}

DWORD ReadState(DeviceState & state)
{
    UAC_AUDIO_PROPERTY audioProperty{};

    DWORD error = DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::GetAudioProperty, false, &audioProperty, sizeof(audioProperty));
    state.supportedSampleRates = audioProperty.SupportedSampleRate;
    if (error == ERROR_SUCCESS)
    {
        error = DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::GetBufferPeriod, false, &state.bufferSize, sizeof(state.bufferSize));
    }
    if (error == ERROR_SUCCESS)
    {
        error = DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::GetSafeMode, false, &state.safeMode, sizeof(state.safeMode));
    }
    if (error == ERROR_SUCCESS)
    {
        error = DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::GetSharingState, false, &state.sharing, sizeof(state.sharing));
    }
    return error;
}

std::vector<Device> FindDevices()
{
    std::vector<Device> devices;
    HDEVINFO            deviceInfo = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfo == INVALID_HANDLE_VALUE)
    {
        return devices;
    }

    SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(interfaceData)};
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(deviceInfo, nullptr, &KSCATEGORY_AUDIO, index, &interfaceData); ++index)
    {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(deviceInfo, &interfaceData, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
        {
            continue;
        }

        std::vector<BYTE> buffer(size);
        auto              detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buffer.data());
        SP_DEVINFO_DATA   device{sizeof(device)};
        wchar_t           service[128]{};
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(deviceInfo, &interfaceData, detail, size, nullptr, &device) ||
            !SetupDiGetDeviceRegistryPropertyW(deviceInfo, &device, SPDRP_SERVICE, nullptr, reinterpret_cast<BYTE *>(service), sizeof(service) - sizeof(wchar_t), nullptr) ||
            (_wcsicmp(service, c_ServiceName) != 0))
        {
            continue;
        }

        // The driver has several interfaces. Only the render circuit answers.
        ULONG bufferSize = 0;
        if (DriverProperty(detail->DevicePath, KsPropertyUACLowLatencyAudio::GetBufferPeriod, false, &bufferSize, sizeof(bufferSize)) != ERROR_SUCCESS)
        {
            continue;
        }

        // The name in the driver's setup file
        wchar_t name[256]{};
        if (!SetupDiGetDeviceRegistryPropertyW(deviceInfo, &device, SPDRP_DEVICEDESC, nullptr, reinterpret_cast<BYTE *>(name), sizeof(name) - sizeof(wchar_t), nullptr) || (name[0] == L'\0'))
        {
            wcscpy_s(name, L"USB audio device");
        }
        const auto sameName = std::count_if(devices.begin(), devices.end(), [&](const Device & other) { return other.name.rfind(name, 0) == 0; });
        devices.push_back({detail->DevicePath, (sameName == 0) ? std::wstring(name) : (std::wstring(name) + L" (" + std::to_wstring(sameName + 1) + L")")});
    }
    SetupDiDestroyDeviceInfoList(deviceInfo);
    return devices;
}

// Returns the path of the device that the ASIO driver opens.
std::wstring AsioDevicePath()
{
    std::vector<std::wstring> paths;
    for (const Device & device : g_devices)
    {
        paths.push_back(device.path);
    }
    return paths.empty() ? std::wstring() : paths[ChooseAsioDevice(paths, g_savedAsioPath)];
}

void ReadSavedAsioPath()
{
    std::vector<wchar_t> path(c_MaxAsioDevicePath + 1);
    g_savedAsioPath.clear();
    if (!g_devices.empty() &&
        (DriverProperty(g_devices.front().path, KsPropertyUACLowLatencyAudio::GetAsioDevice, false, path.data(), static_cast<ULONG>(path.size() * sizeof(wchar_t))) == ERROR_SUCCESS))
    {
        path.back() = L'\0';
        g_savedAsioPath = path.data();
    }
}

// The choice is the same for all devices, but it is sent to those that ASIO doesn't use any more. They then ask an ASIO
// application that uses them to start again, which gives it the chosen device.
bool SaveAsioDevice(const std::wstring & chosen)
{
    std::wstring value = chosen;
    const ULONG  size = static_cast<ULONG>((value.size() + 1) * sizeof(wchar_t));
    bool         isSaved = false;

    for (const Device & device : g_devices)
    {
        if ((device.path != chosen) && (DriverProperty(device.path, KsPropertyUACLowLatencyAudio::SetAsioDevice, true, value.data(), size) == ERROR_SUCCESS))
        {
            isSaved = true;
        }
    }
    return isSaved || (DriverProperty(chosen, KsPropertyUACLowLatencyAudio::SetAsioDevice, true, value.data(), size) == ERROR_SUCCESS);
}

//
// Windows sound settings
//

bool BelongsToDevice(IMMDevice * endpoint)
{
    ComPtr<IDeviceTopology> topology;
    ComPtr<IConnector>      connector;
    LPWSTR                  connectedTo = nullptr;

    if (FAILED(endpoint->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, &topology)) ||
        FAILED(topology->GetConnector(0, &connector)) ||
        FAILED(connector->GetDeviceIdConnectedTo(&connectedTo)))
    {
        return false;
    }

    const std::wstring device = DevicePart(connectedTo);
    CoTaskMemFree(connectedTo);
    return !device.empty() && (_wcsicmp(device.c_str(), DevicePart(g_devicePath).c_str()) == 0);
}

std::wstring NameOf(IMMDevice * endpoint, const PROPERTYKEY & key)
{
    std::wstring           name;
    ComPtr<IPropertyStore> properties;
    PROPVARIANT            value;
    PropVariantInit(&value);
    if (SUCCEEDED(endpoint->OpenPropertyStore(STGM_READ, &properties)) && SUCCEEDED(properties->GetValue(key, &value)) && (value.vt == VT_LPWSTR))
    {
        name = value.pwszVal;
    }
    PropVariantClear(&value);
    return name;
}

std::wstring IdOf(IMMDevice * endpoint)
{
    std::wstring id;
    LPWSTR       value = nullptr;
    if (SUCCEEDED(endpoint->GetId(&value)))
    {
        id = value;
        CoTaskMemFree(value);
    }
    return id;
}

void ReadEndpoints(std::wstring & defaultOutputName)
{
    g_endpoints.clear();
    g_defaultOutputId.clear();

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))))
    {
        return;
    }

    for (EDataFlow flow : {eRender, eCapture})
    {
        ComPtr<IMMDeviceCollection> collection;
        UINT                        count = 0;
        if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) || FAILED(collection->GetCount(&count)))
        {
            continue;
        }
        for (UINT index = 0; index < count; ++index)
        {
            ComPtr<IMMDevice> endpoint;
            if (SUCCEEDED(collection->Item(index, &endpoint)) && BelongsToDevice(endpoint.Get()))
            {
                g_endpoints.push_back({IdOf(endpoint.Get()), NameOf(endpoint.Get(), PKEY_Device_DeviceDesc), flow == eCapture});
            }
        }
    }
    std::sort(g_endpoints.begin(), g_endpoints.end(), [](const Endpoint & a, const Endpoint & b) { return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0; });

    ComPtr<IMMDevice> defaultOutput;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &defaultOutput)))
    {
        g_defaultOutputId = IdOf(defaultOutput.Get());
        defaultOutputName = NameOf(defaultOutput.Get(), PKEY_Device_FriendlyName);
    }
}

// Sets the shared mode sample rate of every input and output, because they all run from the same clock.
HRESULT SetWindowsSampleRate(ULONG sampleRate)
{
    ComPtr<IPolicyConfig>       policy;
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT                     result = CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy));
    if (SUCCEEDED(result))
    {
        result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    }
    if (FAILED(result))
    {
        return result;
    }

    for (const Endpoint & endpoint : g_endpoints)
    {
        ComPtr<IMMDevice>      device;
        ComPtr<IPropertyStore> properties;
        PROPVARIANT            value;
        PropVariantInit(&value);

        HRESULT endpointResult = enumerator->GetDevice(endpoint.id.c_str(), &device);
        if (SUCCEEDED(endpointResult))
        {
            endpointResult = device->OpenPropertyStore(STGM_READ, &properties);
        }
        if (SUCCEEDED(endpointResult))
        {
            endpointResult = properties->GetValue(PKEY_AudioEngine_DeviceFormat, &value);
        }
        if (SUCCEEDED(endpointResult) && ((value.vt != VT_BLOB) || (value.blob.cbSize < sizeof(WAVEFORMATEX))))
        {
            endpointResult = E_UNEXPECTED;
        }
        if (SUCCEEDED(endpointResult))
        {
            std::vector<BYTE> format(value.blob.pBlobData, value.blob.pBlobData + value.blob.cbSize);
            auto              deviceFormat = reinterpret_cast<WAVEFORMATEX *>(format.data());
            if (deviceFormat->nSamplesPerSec != sampleRate)
            {
                deviceFormat->nSamplesPerSec = sampleRate;
                deviceFormat->nAvgBytesPerSec = sampleRate * deviceFormat->nBlockAlign;

                // The Windows audio engine mixes in 32-bit floating point.
                WAVEFORMATEXTENSIBLE mixFormat{};
                mixFormat.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
                mixFormat.Format.nChannels = deviceFormat->nChannels;
                mixFormat.Format.nSamplesPerSec = sampleRate;
                mixFormat.Format.wBitsPerSample = 32;
                mixFormat.Format.nBlockAlign = static_cast<WORD>(deviceFormat->nChannels * sizeof(float));
                mixFormat.Format.nAvgBytesPerSec = sampleRate * mixFormat.Format.nBlockAlign;
                mixFormat.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
                mixFormat.Samples.wValidBitsPerSample = 32;
                mixFormat.dwChannelMask = (deviceFormat->nChannels == 1) ? KSAUDIO_SPEAKER_MONO : KSAUDIO_SPEAKER_STEREO;
                mixFormat.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

                endpointResult = policy->SetDeviceFormat(endpoint.id.c_str(), deviceFormat, &mixFormat.Format);
            }
        }
        PropVariantClear(&value);
        if (FAILED(endpointResult))
        {
            result = endpointResult;
        }
    }
    return result;
}

HRESULT SetDefaultOutput(const std::wstring & id)
{
    ComPtr<IPolicyConfig> policy;
    HRESULT               result = CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy));
    for (ERole role : {eConsole, eMultimedia})
    {
        if (SUCCEEDED(result))
        {
            result = policy->SetDefaultEndpoint(id.c_str(), role);
        }
    }
    return result;
}

//
// Dialog
//

void AddItem(HWND combo, const std::wstring & text, LPARAM data, bool select)
{
    const int index = ComboBox_AddString(combo, text.c_str());
    ComboBox_SetItemData(combo, index, data);
    if (select)
    {
        ComboBox_SetCurSel(combo, index);
    }
}

LPARAM SelectedData(HWND dialog, int control, LPARAM none)
{
    const HWND combo = GetDlgItem(dialog, control);
    const int  index = ComboBox_GetCurSel(combo);
    return (index == CB_ERR) ? none : ComboBox_GetItemData(combo, index);
}

std::wstring ProgramName(ULONG processId)
{
    std::wstring name = L"Another program";
    HANDLE       process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process != nullptr)
    {
        wchar_t path[MAX_PATH];
        DWORD   length = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(process, 0, path, &length))
        {
            name = PathFindFileNameW(path);
        }
        CloseHandle(process);
    }
    return name;
}

// Returns false if the device doesn't answer.
bool ShowStatus(HWND dialog)
{
    bool              isAnswering = false;
    std::wstring      text;
    UAC_SHARING_STATE sharing{};

    if (g_devicePath.empty())
    {
        text = L"No device is connected, or its driver isn't installed.";
    }
    else if (DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::GetSharingState, false, &sharing, sizeof(sharing)) != ERROR_SUCCESS)
    {
        text = L"The device doesn't answer. It may have been unplugged, or its driver may need an update.";
    }
    else
    {
        isAnswering = true;
        text = L"Running at " + std::to_wstring(sharing.CurrentSampleRate) + L" Hz. ";
        if (sharing.Owner == UACDeviceOwner::None)
        {
            text += L"Available to all programs.";
        }
        else
        {
            text += ProgramName(sharing.OwnerProcessId) + ((sharing.Owner == UACDeviceOwner::Asio) ? L" has the device to itself." : L" has the device to itself (exclusive mode).");
        }
        if (g_devices.size() > 1)
        {
            text += L" Music programs use this device.";
        }
    }

    // Only when it changed, so that it doesn't flicker and screen readers don't repeat it.
    wchar_t shown[512]{};
    GetDlgItemTextW(dialog, IDC_STATUS, shown, ARRAYSIZE(shown));
    if (text != shown)
    {
        SetDlgItemTextW(dialog, IDC_STATUS, text.c_str());
    }
    return isAnswering;
}

LPARAM DeviceIndex(const std::wstring & path)
{
    const auto device = std::find_if(g_devices.begin(), g_devices.end(), [&](const Device & other) { return other.path == path; });
    return (device == g_devices.end()) ? -1 : (device - g_devices.begin());
}

void ShowDevices(HWND dialog)
{
    const HWND list = GetDlgItem(dialog, IDC_DEVICE);
    ComboBox_ResetContent(list);
    for (size_t index = 0; index < g_devices.size(); ++index)
    {
        AddItem(list, g_devices[index].name, static_cast<LPARAM>(index), g_devices[index].path == g_devicePath);
    }
}

// Fills the dialog for the device that ASIO uses.
void Load(HWND dialog)
{
    const HWND rates = GetDlgItem(dialog, IDC_SAMPLE_RATE);
    const HWND buffers = GetDlgItem(dialog, IDC_BUFFER_SIZE);
    const HWND outputs = GetDlgItem(dialog, IDC_OUTPUT);

    for (HWND combo : {rates, buffers, outputs})
    {
        ComboBox_ResetContent(combo);
    }

    const std::vector<Device> before = std::exchange(g_devices, FindDevices());
    const std::wstring        pathBefore = g_devicePath;

    ReadSavedAsioPath();
    g_devicePath = AsioDevicePath();
    if ((g_devices != before) || (g_devicePath != pathBefore) || (SelectedData(dialog, IDC_DEVICE, -1) != DeviceIndex(g_devicePath)))
    {
        ShowDevices(dialog);
    }

    g_state = {};
    g_endpoints.clear();

    const bool available = !g_devicePath.empty() && (ReadState(g_state) == ERROR_SUCCESS);
    g_isAvailable = available;
    if (available)
    {
        for (size_t bit = 0; bit < ARRAYSIZE(c_SampleRates); ++bit)
        {
            if ((g_state.supportedSampleRates & (1UL << bit)) != 0)
            {
                AddItem(rates, std::to_wstring(c_SampleRates[bit]) + L" Hz", c_SampleRates[bit], c_SampleRates[bit] == g_state.sharing.DefaultSampleRate);
            }
        }

        bool listed = false;
        for (ULONG size : c_BufferSizes)
        {
            listed = listed || (size == g_state.bufferSize);
            AddItem(buffers, std::to_wstring(size) + L" samples", size, size == g_state.bufferSize);
        }
        if (!listed)
        {
            AddItem(buffers, std::to_wstring(g_state.bufferSize) + L" samples", g_state.bufferSize, true);
        }

        std::wstring defaultOutputName;
        ReadEndpoints(defaultOutputName);
        for (size_t index = 0; index < g_endpoints.size(); ++index)
        {
            if (!g_endpoints[index].isInput)
            {
                AddItem(outputs, g_endpoints[index].name, static_cast<LPARAM>(index), g_endpoints[index].id == g_defaultOutputId);
            }
        }
        if (ComboBox_GetCurSel(outputs) == CB_ERR)
        {
            AddItem(outputs, defaultOutputName.empty() ? L"(none)" : defaultOutputName, -1, true);
        }
    }

    CheckDlgButton(dialog, IDC_SAFE_MODE, (g_state.safeMode != 0) ? BST_CHECKED : BST_UNCHECKED);

    // The keyboard stops working in a dialog when the control that has the focus is disabled.
    if (!available && (GetFocus() != nullptr) && IsChild(dialog, GetFocus()))
    {
        SendMessageW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(GetDlgItem(dialog, IDCANCEL)), TRUE);
    }
    for (int control : {IDC_DEVICE, IDC_SAMPLE_RATE, IDC_BUFFER_SIZE, IDC_SAFE_MODE, IDC_OUTPUT})
    {
        EnableWindow(GetDlgItem(dialog, control), available);
    }
    ShowStatus(dialog);
}

// Applies the given settings from the dialog and returns the problems as text for the user.
std::wstring ApplySettings(HWND dialog, ULONG changed)
{
    const LPARAM device = SelectedData(dialog, IDC_DEVICE, -1);
    const LPARAM output = SelectedData(dialog, IDC_OUTPUT, -1);
    std::wstring problems;

    if ((changed & c_SampleRateChanged) != 0)
    {
        const ULONG sampleRate = static_cast<ULONG>(SelectedData(dialog, IDC_SAMPLE_RATE, 0));
        ULONG       value = sampleRate;
        if ((sampleRate != g_state.sharing.DefaultSampleRate) &&
            (DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::SetDefaultSampleRate, true, &value, sizeof(value)) != ERROR_SUCCESS))
        {
            problems += L"The sample rate couldn't be changed.\n";
        }
        // Also when the driver's rate stays the same, because the Windows formats can be changed elsewhere.
        else if (FAILED(SetWindowsSampleRate(sampleRate)))
        {
            problems += L"Windows didn't accept the sample rate for every input and output.\n";
        }
    }

    if ((changed & c_BufferSizeChanged) != 0)
    {
        ULONG       value = static_cast<ULONG>(SelectedData(dialog, IDC_BUFFER_SIZE, 0));
        const DWORD error = (value == g_state.bufferSize) ? ERROR_SUCCESS : DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::SetBufferPeriod, true, &value, sizeof(value));
        if (error == ERROR_BUSY)
        {
            problems += L"The buffer size can't be changed while a program uses the device in exclusive mode.\n";
        }
        else if (error != ERROR_SUCCESS)
        {
            problems += L"The buffer size couldn't be changed.\n";
        }
    }

    if ((changed & c_SafeModeChanged) != 0)
    {
        ULONG       value = (IsDlgButtonChecked(dialog, IDC_SAFE_MODE) == BST_CHECKED) ? 1 : 0;
        const DWORD error = (value == g_state.safeMode) ? ERROR_SUCCESS : DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::SetSafeMode, true, &value, sizeof(value));
        if (error == ERROR_BUSY)
        {
            problems += L"Safe Mode can't be changed while a program uses the device in exclusive mode.\n";
        }
        else if (error != ERROR_SUCCESS)
        {
            problems += L"Safe Mode couldn't be changed.\n";
        }
    }

    if (((changed & c_OutputChanged) != 0) && (output >= 0) && (static_cast<size_t>(output) < g_endpoints.size()) && (g_endpoints[output].id != g_defaultOutputId) &&
        FAILED(SetDefaultOutput(g_endpoints[output].id)))
    {
        problems += L"The output for Windows sound couldn't be changed.\n";
    }

    // Last, because the other settings in the dialog are those of the device that was shown until now.
    if (((changed & c_DeviceChanged) != 0) && (device >= 0) && (static_cast<size_t>(device) < g_devices.size()) && (g_devices[device].path != g_devicePath) &&
        !SaveAsioDevice(g_devices[device].path))
    {
        problems += L"The device for music programs couldn't be changed.\n";
    }
    return problems;
}

bool IsListOpen(HWND dialog)
{
    for (int control : {IDC_DEVICE, IDC_SAMPLE_RATE, IDC_BUFFER_SIZE, IDC_OUTPUT})
    {
        if (ComboBox_GetDroppedState(GetDlgItem(dialog, control)))
        {
            return true;
        }
    }
    return false;
}

// Applies what the user changed and then shows the settings that the device really has. Returns false after a problem.
bool ApplyChanges(HWND dialog)
{
    const HCURSOR previousCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::wstring  problems;

    KillTimer(dialog, c_ApplyTimer);
    g_isBusy = true;
    // The user can change something else while Windows is working.
    while (g_changed != 0)
    {
        const ULONG changed = std::exchange(g_changed, 0);
        if (ReadState(g_state) != ERROR_SUCCESS)
        {
            problems = L"The device doesn't answer, so the change wasn't applied.\n";
            break;
        }
        problems += ApplySettings(dialog, changed);
        if ((changed & c_DeviceChanged) != 0)
        {
            break; // The dialog still shows the settings of the other device.
        }
    }
    g_changed = 0;
    Load(dialog);
    g_isBusy = false;
    SetCursor(previousCursor);

    if (!problems.empty())
    {
        MessageBoxW(dialog, problems.c_str(), L"USB Audio Settings", MB_OK | MB_ICONWARNING);
    }
    return problems.empty();
}

void OnListNotification(HWND dialog, UINT notification, ULONG setting)
{
    switch (notification)
    {
    case CBN_SELCHANGE:
    case CBN_SELENDOK: // Also when the user picked the value that was already shown
        g_changed |= setting;
        SetTimer(dialog, c_ApplyTimer, c_ApplyTimerMs, nullptr);
        break;
    case CBN_SELENDCANCEL:
        g_changed &= ~setting;
        break;
    case CBN_CLOSEUP:
        // Posted, because the list can still send its new selection after this.
        PostMessageW(dialog, c_ApplyMessage, 0, 0);
        break;
    }
}

// The logo is a grey picture, black on white. Each grey is taken as how much of the pixel the logo covers, so that
// the logo can be drawn in the colour of text on the colour of the dialog, also with a high contrast theme.
HBITMAP CreateLogo(int height)
{
    const HMODULE module = GetModuleHandleW(nullptr);
    const HRSRC   resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_LOGO), RT_RCDATA);
    const HGLOBAL loaded = (resource != nullptr) ? LoadResource(module, resource) : nullptr;
    const void *  data = (loaded != nullptr) ? LockResource(loaded) : nullptr;
    if (data == nullptr)
    {
        return nullptr;
    }

    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(static_cast<const BYTE *>(data), SizeofResource(module, resource)));

    ComPtr<IWICImagingFactory>    factory;
    ComPtr<IWICBitmapDecoder>     decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter>   converter;
    ComPtr<IWICBitmapScaler>      scaler;
    UINT                          sourceWidth = 0;
    UINT                          sourceHeight = 0;
    if ((stream == nullptr) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(frame->GetSize(&sourceWidth, &sourceHeight)) ||
        (sourceHeight == 0) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
        FAILED(factory->CreateBitmapScaler(&scaler)))
    {
        return nullptr;
    }

    // Fant takes the average of all the pixels that go into one, which keeps the edges smooth however much smaller the logo gets.
    const UINT width = static_cast<UINT>(std::max(1, MulDiv(static_cast<int>(sourceWidth), height, static_cast<int>(sourceHeight))));
    const UINT stride = width * 4;
    std::vector<BYTE> pixels(static_cast<size_t>(stride) * height);
    if (FAILED(scaler->Initialize(converter.Get(), width, static_cast<UINT>(height), WICBitmapInterpolationModeFant)) ||
        FAILED(scaler->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data())))
    {
        return nullptr;
    }

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -height; // Top row first
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void *        bits = nullptr;
    const HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr)
    {
        return nullptr;
    }

    const COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
    const COLORREF face = GetSysColor(COLOR_3DFACE);
    const auto     mix = [](BYTE logo, BYTE background, int covered) {
        return static_cast<BYTE>((logo * covered + background * (255 - covered) + 127) / 255);
    };
    BYTE * out = static_cast<BYTE *>(bits);
    for (size_t i = 0; i < pixels.size(); i += 4)
    {
        const int covered = 255 - pixels[i];
        out[i] = mix(GetBValue(text), GetBValue(face), covered);
        out[i + 1] = mix(GetGValue(text), GetGValue(face), covered);
        out[i + 2] = mix(GetRValue(text), GetRValue(face), covered);
        out[i + 3] = 0; // No transparency, so that the control shows this bitmap itself and not a copy
    }
    return bitmap;
}

// Called again when the size of the dialog or the colours of Windows change. The control takes the size of the bitmap.
void ShowLogo(HWND dialog, bool show = true)
{
    const HBITMAP logo = show ? CreateLogo(MulDiv(c_LogoHeight, static_cast<int>(GetDpiForWindow(dialog)), USER_DEFAULT_SCREEN_DPI)) : nullptr;
    const HBITMAP previous = reinterpret_cast<HBITMAP>(SendDlgItemMessageW(dialog, IDC_LOGO, STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(logo)));
    if (previous != nullptr)
    {
        DeleteObject(previous);
    }
}

INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM)
{
    switch (message)
    {
    case WM_INITDIALOG:
        ShowLogo(dialog);
        Load(dialog);
        SetTimer(dialog, c_StatusTimer, c_StatusTimerMs, nullptr);
        return TRUE;

    case WM_TIMER:
        // An open list is left alone. Its notifications follow when it closes.
        if (g_isBusy || IsListOpen(dialog))
        {
            return TRUE;
        }
        if (wParam == c_ApplyTimer)
        {
            KillTimer(dialog, c_ApplyTimer);
            SendMessageW(dialog, c_ApplyMessage, 0, 0);
        }
        // Look again if the device was away, or if any device came or went. It can come back at another USB port, with another path.
        else if ((g_changed == 0) && (!g_isAvailable || !ShowStatus(dialog) || (FindDevices() != g_devices)))
        {
            g_isBusy = true;
            Load(dialog);
            g_isBusy = false;
        }
        return TRUE;

    case WM_DPICHANGED:
        // Posted, because the dialog gets its new size after this.
        PostMessageW(dialog, c_LogoMessage, 0, 0);
        break;

    case WM_SYSCOLORCHANGE:
    case c_LogoMessage:
        ShowLogo(dialog);
        break;

    case WM_DESTROY:
        ShowLogo(dialog, false);
        break;

    case c_ApplyMessage:
        if (!g_isBusy && !IsListOpen(dialog))
        {
            ApplyChanges(dialog);
            if (g_isClosing)
            {
                EndDialog(dialog, IDCANCEL);
            }
        }
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_DEVICE:
            OnListNotification(dialog, HIWORD(wParam), c_DeviceChanged);
            return TRUE;
        case IDC_SAMPLE_RATE:
            OnListNotification(dialog, HIWORD(wParam), c_SampleRateChanged);
            return TRUE;
        case IDC_BUFFER_SIZE:
            OnListNotification(dialog, HIWORD(wParam), c_BufferSizeChanged);
            return TRUE;
        case IDC_OUTPUT:
            OnListNotification(dialog, HIWORD(wParam), c_OutputChanged);
            return TRUE;
        case IDC_SAFE_MODE:
            if (HIWORD(wParam) == BN_CLICKED)
            {
                g_changed |= c_SafeModeChanged;
                PostMessageW(dialog, c_ApplyMessage, 0, 0);
            }
            return TRUE;
        case IDCANCEL:
            if (g_isBusy)
            {
                g_isClosing = true;
            }
            // A change that still waits for its timer. After a problem the dialog stays open, with the settings that the device has.
            else if ((g_changed == 0) || ApplyChanges(dialog))
            {
                EndDialog(dialog, IDCANCEL);
            }
            return TRUE;
        }
        break;
    }
    return FALSE;
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    // An ASIO application can ask for the control panel more than once. Show the one that is open.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\VaskiUSBAsioControlPanel");
    if ((mutex != nullptr) && (GetLastError() == ERROR_ALREADY_EXISTS))
    {
        const HWND open = FindWindowW(nullptr, L"USB Audio Settings");
        if (open != nullptr)
        {
            SetForegroundWindow(open);
        }
        CloseHandle(mutex);
        return 0;
    }

    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
    {
        DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, DialogProc, 0);
        CoUninitialize();
    }
    if (mutex != nullptr)
    {
        CloseHandle(mutex);
    }
    return 0;
}
