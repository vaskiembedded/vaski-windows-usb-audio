// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License
// ============================================================================
// This is part of the Microsoft Low-Latency Audio driver project.
// Further information: https://aka.ms/asio
// ============================================================================

/*++

Module Name:

    main.cpp

Abstract:

    A single dialog for the settings of the USB audio device:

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
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <vector>

#include "UAC_User.h"
#include "resource.h"

using Microsoft::WRL::ComPtr;

namespace
{

constexpr wchar_t  c_ServiceName[] = L"USBAudio2-ACX";
constexpr UINT_PTR c_StatusTimer = 1;
constexpr UINT     c_StatusTimerMs = 1000;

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

struct DeviceState
{
    ULONG             supportedSampleRates;
    ULONG             bufferSize;
    ULONG             safeMode;
    UAC_SHARING_STATE sharing;
};

std::wstring          g_devicePath; // Interface path of the driver, empty if there is no device
std::vector<Endpoint> g_endpoints;  // The Windows inputs and outputs of that device
DeviceState           g_state{};    // As last shown in the dialog
std::wstring          g_defaultOutputId;
bool                  g_isAvailable = false; // The device answered when the dialog was last filled
bool                  g_isBusy = false;      // Windows can deliver other messages while a call to its audio service runs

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

std::wstring FindDevice()
{
    std::wstring found;
    HDEVINFO     deviceInfo = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfo == INVALID_HANDLE_VALUE)
    {
        return found;
    }

    SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(interfaceData)};
    for (DWORD index = 0; found.empty() && SetupDiEnumDeviceInterfaces(deviceInfo, nullptr, &KSCATEGORY_AUDIO, index, &interfaceData); ++index)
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
        if (DriverProperty(detail->DevicePath, KsPropertyUACLowLatencyAudio::GetBufferPeriod, false, &bufferSize, sizeof(bufferSize)) == ERROR_SUCCESS)
        {
            found = detail->DevicePath;
        }
    }
    SetupDiDestroyDeviceInfoList(deviceInfo);
    return found;
}

//
// Windows sound settings
//

// Returns the device part of an interface path: \\?\usb#vid_1234&pid_5678&mi_01#instance#{class}\name
std::wstring DevicePart(const std::wstring & path)
{
    const size_t begin = path.find(L"\\\\?\\");
    const size_t end = path.find(L"#{", (begin == std::wstring::npos) ? 0 : begin);
    return ((begin == std::wstring::npos) || (end == std::wstring::npos)) ? std::wstring() : path.substr(begin, end - begin);
}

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
        text = L"The mixer isn't connected, or its driver isn't installed.";
    }
    else if (DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::GetSharingState, false, &sharing, sizeof(sharing)) != ERROR_SUCCESS)
    {
        text = L"The mixer doesn't answer. It may have been unplugged, or its driver may need an update.";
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
            text += ProgramName(sharing.OwnerProcessId) + ((sharing.Owner == UACDeviceOwner::Asio) ? L" has the mixer to itself (ASIO)." : L" has the mixer to itself (exclusive mode).");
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

void Load(HWND dialog)
{
    const HWND rates = GetDlgItem(dialog, IDC_SAMPLE_RATE);
    const HWND buffers = GetDlgItem(dialog, IDC_BUFFER_SIZE);
    const HWND outputs = GetDlgItem(dialog, IDC_OUTPUT);

    for (HWND combo : {rates, buffers, outputs})
    {
        ComboBox_ResetContent(combo);
    }

    g_devicePath = FindDevice();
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
    for (int control : {IDC_SAMPLE_RATE, IDC_BUFFER_SIZE, IDC_SAFE_MODE, IDC_OUTPUT, IDOK, IDC_APPLY})
    {
        EnableWindow(GetDlgItem(dialog, control), available);
    }
    ShowStatus(dialog);
}

bool Apply(HWND dialog)
{
    const ULONG   sampleRate = static_cast<ULONG>(SelectedData(dialog, IDC_SAMPLE_RATE, 0));
    const ULONG   bufferSize = static_cast<ULONG>(SelectedData(dialog, IDC_BUFFER_SIZE, 0));
    const LPARAM  output = SelectedData(dialog, IDC_OUTPUT, -1);
    const HCURSOR previousCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::wstring  problems;

    if (sampleRate != 0)
    {
        ULONG value = sampleRate;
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

    if ((bufferSize != 0) && (bufferSize != g_state.bufferSize))
    {
        ULONG       value = bufferSize;
        const DWORD error = DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::SetBufferPeriod, true, &value, sizeof(value));
        if (error == ERROR_BUSY)
        {
            problems += L"The buffer size can't be changed while a program uses the mixer in exclusive mode.\n";
        }
        else if (error != ERROR_SUCCESS)
        {
            problems += L"The buffer size couldn't be changed.\n";
        }
    }

    const ULONG safeMode = (IsDlgButtonChecked(dialog, IDC_SAFE_MODE) == BST_CHECKED) ? 1 : 0;
    if (safeMode != g_state.safeMode)
    {
        ULONG       value = safeMode;
        const DWORD error = DriverProperty(g_devicePath, KsPropertyUACLowLatencyAudio::SetSafeMode, true, &value, sizeof(value));
        if (error == ERROR_BUSY)
        {
            problems += L"Safe Mode can't be changed while a program uses the mixer in exclusive mode.\n";
        }
        else if (error != ERROR_SUCCESS)
        {
            problems += L"Safe Mode couldn't be changed.\n";
        }
    }

    if ((output >= 0) && (static_cast<size_t>(output) < g_endpoints.size()) && (g_endpoints[output].id != g_defaultOutputId) && FAILED(SetDefaultOutput(g_endpoints[output].id)))
    {
        problems += L"The output for Windows sound couldn't be changed.\n";
    }

    Load(dialog);
    SetCursor(previousCursor);

    if (!problems.empty())
    {
        MessageBoxW(dialog, problems.c_str(), L"USB Audio Settings", MB_OK | MB_ICONWARNING);
    }
    return problems.empty();
}

INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM)
{
    switch (message)
    {
    case WM_INITDIALOG:
        Load(dialog);
        SetTimer(dialog, c_StatusTimer, c_StatusTimerMs, nullptr);
        return TRUE;

    case WM_TIMER:
        if (g_isBusy)
        {
            return TRUE;
        }
        // Look again if the mixer was away, or has just gone. It can come back at another USB port, with another path.
        if (!g_isAvailable || !ShowStatus(dialog))
        {
            g_isBusy = true;
            Load(dialog);
            g_isBusy = false;
        }
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_APPLY:
        case IDOK:
            if (!g_isBusy)
            {
                g_isBusy = true;
                const bool applied = Apply(dialog);
                g_isBusy = false;
                if (applied && (LOWORD(wParam) == IDOK))
                {
                    EndDialog(dialog, IDOK);
                }
            }
            return TRUE;
        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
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
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\USBAsioControlPanel");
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
