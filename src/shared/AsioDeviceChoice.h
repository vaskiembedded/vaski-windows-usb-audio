// Copyright (c) 2026 Vaski Embedded BV
// SPDX-License-Identifier: GPL-3.0-only
// ============================================================================
// This is part of Vaski Windows USB Audio, which is based on the Microsoft
// Low-Latency Audio driver project. See LICENSE and NOTICE.md.
// ============================================================================

/*++

Module Name:

    AsioDeviceChoice.h

Abstract:

    Music applications see one ASIO driver, whatever devices are connected. The settings program saves the interface path of
    the device that ASIO uses. The settings program and the ASIO driver both find that device with ChooseAsioDevice, so that
    they always agree.

Environment:

    User mode

--*/

#pragma once

#include <windows.h>

#include <string>
#include <vector>

// The driver doesn't save longer paths.
constexpr size_t c_MaxAsioDevicePath = 2048;

// Returns the device part of an interface path: \\?\usb#vid_1234&pid_5678&mi_01#instance#{class}\name
inline std::wstring DevicePart(const std::wstring & path)
{
    const size_t begin = path.find(L"\\\\?\\");
    const size_t end = path.find(L"#{", (begin == std::wstring::npos) ? 0 : begin);
    return ((begin == std::wstring::npos) || (end == std::wstring::npos)) ? std::wstring() : path.substr(begin, end - begin);
}

// Returns the part that is the same for every device of one model, on every USB port: \\?\usb#vid_1234&pid_5678&mi_01
inline std::wstring ModelPart(const std::wstring & path)
{
    const std::wstring device = DevicePart(path);
    const size_t       first = device.find(L'#');
    const size_t       second = (first == std::wstring::npos) ? first : device.find(L'#', first + 1);
    return (second == std::wstring::npos) ? std::wstring() : device.substr(0, second);
}

// Returns the index of the device that ASIO uses: the saved one, or else one of the same model, because the path changes with
// the USB port, or else the first. The list must not be empty.
inline size_t ChooseAsioDevice(const std::vector<std::wstring> & paths, const std::wstring & saved)
{
    for (auto part : {DevicePart, ModelPart})
    {
        const std::wstring wanted = part(saved);
        for (size_t index = 0; !wanted.empty() && (index < paths.size()); ++index)
        {
            if (_wcsicmp(part(paths[index]).c_str(), wanted.c_str()) == 0)
            {
                return index;
            }
        }
    }
    return 0;
}
