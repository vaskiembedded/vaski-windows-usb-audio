// Copyright (c) 2026 Vaski Embedded BV
// SPDX-License-Identifier: GPL-3.0-only
// ============================================================================
// This is part of Vaski Windows USB Audio, which is based on the Microsoft
// Low-Latency Audio driver project. See LICENSE and NOTICE.md.
// ============================================================================

/*++

Module Name:

    DeviceDelay.h

Abstract:

    The delay inside each supported device. The driver includes it in the times that it gives to Windows, and the ASIO driver reports it to ASIO hosts.

Environment:

    Kernel mode and user mode

--*/

#pragma once

// The delay inside a device, from its USB input to its USB output, in samples. The driver only knows its own buffers, and the
// device doesn't report this. It was measured as the loopback round trip minus the driver's buffers, and includes the
// conversions to and from analog. It is the same for every buffer size and with Safe Mode on or off.
struct DeviceDelay
{
    USHORT VendorId;
    USHORT ProductId;
    ULONG  SampleRate;
    long   Samples;
};
static constexpr DeviceDelay c_DeviceDelays[] = {
    {0xAA54, 0x7F0B, 44100, 180}, // Rodec MX Modular
    {0xAA54, 0x7F0B, 48000, 150},
    {0xAA54, 0x7F0B, 96000, 180},
    {0xAA54, 0x7F8C, 44100, 120}, // Rodec One
    {0xAA54, 0x7F8C, 48000, 115},
    {0xAA54, 0x7F8C, 96000, 140},
};

// Only the sum of both directions could be measured, so each gets half. 0 if the device was not measured at this rate.
inline long GetDeviceDelay(bool isInput, USHORT vendorId, USHORT productId, ULONG sampleRate)
{
    for (const DeviceDelay & delay : c_DeviceDelays)
    {
        if ((delay.VendorId == vendorId) && (delay.ProductId == productId) && (delay.SampleRate == sampleRate))
        {
            return isInput ? (delay.Samples / 2) : (delay.Samples - (delay.Samples / 2));
        }
    }
    return 0;
}
