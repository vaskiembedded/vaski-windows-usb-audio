// Copyright (c) Yamaha Corporation.
// Licensed under the MIT License
// ============================================================================
// This is part of the Microsoft Low-Latency Audio driver project.
// Further information: https://aka.ms/asio
// ============================================================================
// ASIO is a trademark and software of Steinberg Media Technologies GmbH

/*++

Module Name:

    UsbDevice.cpp

Abstract:

    This file communicates with device drivers that support USB devices.

Environment:

    ASIO Driver

--*/

#include "framework.h"
#include <new>
#include <devguid.h> // Device guids
#include <devioctl.h>
#include <ks.h>
#include <ksmedia.h>
#include <setupapi.h>
#include "USBDevice.h"
#include "print_.h"
#include "AsioDeviceChoice.h"
#include <shlwapi.h>
#include <wil/resource.h>

// Returns the path that the settings program saved, or an empty one. Every device returns the same.
static std::wstring GetSavedAsioDevice(_In_ HANDLE deviceHandle)
{
    std::wstring path(c_MaxAsioDevicePath + 1, L'\0');
    KSPROPERTY   privateProperty{};
    ULONG        bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_GET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::GetAsioDevice);

    if (!DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), path.data(), static_cast<ULONG>(path.size() * sizeof(WCHAR)), &bytesReturned, nullptr))
    {
        return std::wstring();
    }
    path.resize(wcsnlen(path.c_str(), path.size()));
    return path;
}

_Use_decl_annotations_
HANDLE OpenAsioDevice(
    const WCHAR * serviceName,
    const WCHAR * referenceString
)
{
    std::vector<std::wstring>      paths;
    std::vector<wil::unique_hfile> handles;

    const HDEVINFO deviceInfo = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfo == INVALID_HANDLE_VALUE)
    {
        return INVALID_HANDLE_VALUE;
    }
    const auto destroyDeviceInfo = wil::scope_exit([&]() { SetupDiDestroyDeviceInfoList(deviceInfo); });

    SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(interfaceData)};
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(deviceInfo, nullptr, &KSCATEGORY_AUDIO, index, &interfaceData); ++index)
    {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(deviceInfo, &interfaceData, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
        {
            // An interface that goes away meanwhile must not hide the others.
            continue;
        }

        std::vector<BYTE> buffer(size);
        auto              detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buffer.data());
        SP_DEVINFO_DATA   device{sizeof(device)};
        WCHAR             service[128]{};
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(deviceInfo, &interfaceData, detail, size, nullptr, &device) ||
            !SetupDiGetDeviceRegistryPropertyW(deviceInfo, &device, SPDRP_SERVICE, nullptr, reinterpret_cast<BYTE *>(service), sizeof(service) - sizeof(WCHAR), nullptr) ||
            (_wcsicmp(service, serviceName) != 0) ||
            (StrStrIW(detail->DevicePath, referenceString) == nullptr))
        {
            continue;
        }

        wil::unique_hfile  handle(CreateFileW(detail->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        UAC_AUDIO_PROPERTY audioProperty{};
        if (handle && GetAudioProperty(handle.get(), &audioProperty) && ((audioProperty.OutputAsioChannels != 0) || (audioProperty.InputAsioChannels != 0)))
        {
            paths.push_back(detail->DevicePath);
            handles.push_back(std::move(handle));
        }
    }

    if (handles.empty())
    {
        return INVALID_HANDLE_VALUE;
    }
    return handles[ChooseAsioDevice(paths, GetSavedAsioDevice(handles.front().get()))].release();
}

_Use_decl_annotations_
BOOL GetAudioProperty(
    HANDLE               deviceHandle,
    UAC_AUDIO_PROPERTY * audioProperty
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_GET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::GetAudioProperty);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), audioProperty, sizeof(UAC_AUDIO_PROPERTY), &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL GetChannelInfo(
    HANDLE                          deviceHandle,
    PUAC_GET_CHANNEL_INFO_CONTEXT * channelInfo
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    if (channelInfo == nullptr)
    {
        return result;
    }

    *channelInfo = {};

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_GET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::GetChannelInfo);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    if (!result)
    {
        DWORD error = GetLastError();
        if ((error == ERROR_MORE_DATA) && (bytesReturned >= sizeof(UAC_GET_CHANNEL_INFO_CONTEXT)))
        {
            *channelInfo = (PUAC_GET_CHANNEL_INFO_CONTEXT)(new (std::nothrow) BYTE[bytesReturned]);
            if (*channelInfo != nullptr)
            {
                const ULONG allocatedSize = bytesReturned;

                result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), *channelInfo, allocatedSize, &bytesReturned, nullptr);
                if (result)
                {
                    const size_t headerSize = FIELD_OFFSET(UAC_GET_CHANNEL_INFO_CONTEXT, Channel);
                    if ((bytesReturned < headerSize) ||
                        (bytesReturned > allocatedSize) ||
                        ((*channelInfo)->NumChannels > ((bytesReturned - headerSize) / sizeof(UAC_CHANNEL_INFO))))
                    {
                        result = FALSE;
                    }
                }
                if (!result)
                {
                    delete[] (BYTE *)(*channelInfo);
                    *channelInfo = nullptr;
                }
            }
            else
            {
                result = FALSE;
            }
        }
    }

    return result;
}

_Use_decl_annotations_
BOOL GetClockInfo(
    HANDLE                        deviceHandle,
    PUAC_GET_CLOCK_INFO_CONTEXT * clockInfo
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    if (clockInfo == nullptr)
    {
        return result;
    }

    *clockInfo = {};

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_GET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::GetClockInfo);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    if (!result)
    {
        DWORD error = GetLastError();
        if ((error == ERROR_MORE_DATA) && (bytesReturned >= sizeof(UAC_GET_CLOCK_INFO_CONTEXT)))
        {
            *clockInfo = (PUAC_GET_CLOCK_INFO_CONTEXT)(new (std::nothrow) BYTE[bytesReturned]);
            if (*clockInfo != nullptr)
            {
                const ULONG allocatedSize = bytesReturned;

                result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), *clockInfo, allocatedSize, &bytesReturned, nullptr);
                if (result)
                {
                    const size_t headerSize = FIELD_OFFSET(UAC_GET_CLOCK_INFO_CONTEXT, ClockSource);
                    if ((bytesReturned < headerSize) ||
                        (bytesReturned > allocatedSize) ||
                        ((*clockInfo)->NumClockSource > ((bytesReturned - headerSize) / sizeof(UAC_CLOCK_INFO))))
                    {
                        result = FALSE;
                    }
                }
                if (!result)
                {
                    delete[] (BYTE *)(*clockInfo);
                    *clockInfo = nullptr;
                }
            }
            else
            {
                result = FALSE;
            }
        }
        else
        {
            result = FALSE;
        }
    }

    return result;
}

_Use_decl_annotations_
BOOL SetClockSource(
    HANDLE deviceHandle,
    ULONG  index
)
{
    BOOL                         result = FALSE;
    KSPROPERTY                   privateProperty{};
    ULONG                        bytesReturned = 0;
    UAC_SET_CLOCK_SOURCE_CONTEXT setClockSourceContext = {index};

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::SetClockSource);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), &setClockSourceContext, sizeof(UAC_SET_CLOCK_SOURCE_CONTEXT), &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL SetSampleFormat(
    HANDLE deviceHandle,
    ULONG  sampleFormat
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::SetSampleFormat);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), &sampleFormat, sizeof(ULONG), &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL ChangeSampleRate(
    HANDLE deviceHandle,
    ULONG  sampleRate
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::ChangeSampleRate);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), &sampleRate, sizeof(ULONG), &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL GetAsioOwnership(
    HANDLE deviceHandle
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::GetAsioOwnership);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL StartAsioStream(
    HANDLE deviceHandle
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::StartAsioStream);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL StopAsioStream(
    HANDLE deviceHandle
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::StopAsioStream);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL SetAsioBuffer(
    HANDLE  deviceHandle,
    UCHAR * driverPlayBufferWithKsProperty,
    ULONG   driverPlayBufferWithKsPropertySize,
    UCHAR * driverRecBuffer,
    ULONG   driverRecBufferSize
)
{
    BOOL        result = FALSE;
    PKSPROPERTY privateProperty = (PKSPROPERTY)driverPlayBufferWithKsProperty;
    ULONG       bytesReturned = 0;

    if (driverPlayBufferWithKsPropertySize > sizeof(KSPROPERTY))
    {
        privateProperty->Set = KSPROPSETID_LowLatencyAudio;
        privateProperty->Flags = KSPROPERTY_TYPE_SET;
        privateProperty->Id = toInt(KsPropertyUACLowLatencyAudio::SetAsioBuffer);

        result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, privateProperty, driverPlayBufferWithKsPropertySize, driverRecBuffer, driverRecBufferSize, &bytesReturned, nullptr);
    }

    return result;
}

_Use_decl_annotations_
BOOL UnsetAsioBuffer(
    HANDLE deviceHandle
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::UnsetAsioBuffer);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL ReleaseAsioOwnership(
    HANDLE deviceHandle
)
{
    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_SET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::ReleaseAsioOwnership);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), nullptr, 0, &bytesReturned, nullptr);

    return result;
}

_Use_decl_annotations_
BOOL GetPeriodFrames(
    _In_ HANDLE  deviceHandle,
    _Out_ LONG * periodFrames
)
{
    info_print_("GetPeriodFrames\n");

    BOOL       result = FALSE;
    KSPROPERTY privateProperty{};
    ULONG      bytesReturned = 0;

    if (periodFrames == nullptr)
    {
        return result;
    }

    privateProperty.Set = KSPROPSETID_LowLatencyAudio;
    privateProperty.Flags = KSPROPERTY_TYPE_GET;
    privateProperty.Id = toInt(KsPropertyUACLowLatencyAudio::GetBufferPeriod);

    result = DeviceIoControl(deviceHandle, IOCTL_KS_PROPERTY, &privateProperty, sizeof(KSPROPERTY), periodFrames, sizeof(LONG), &bytesReturned, nullptr);

    info_print_("*periodFrames = %u\n", *periodFrames);

    return result;
}
