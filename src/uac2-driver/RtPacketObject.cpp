// Copyright (c) Yamaha Corporation.
// Licensed under the MIT License
// ============================================================================
// This is part of the Microsoft Low-Latency Audio driver project.
// Further information: https://aka.ms/asio
// ============================================================================

/*++

Module Name:

    RtPacketObject.cpp

Abstract:

    Implement a class to handle RtPacket processing.

Environment:

    Kernel-mode Driver Framework

--*/

#include "Driver.h"
#include "Device.h"
#include "Public.h"
#include "Common.h"
#include "USBAudio.h"
#include "RtPacketObject.h"
#include "ContiguousMemory.h"
#include "TransferObject.h"
#include "StreamEngine.h"
#include "AudioIsochronousEngine.h"

#ifndef __INTELLISENSE__
#include "RtPacketObject.tmh"
#endif

#if !defined(STATIC_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)
#define STATIC_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT \
    DEFINE_WAVEFORMATEX_GUID(WAVE_FORMAT_IEEE_FLOAT)
DEFINE_GUIDSTRUCT("00000003-0000-0010-8000-00aa00389b71", KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
#define KSDATAFORMAT_SUBTYPE_IEEE_FLOAT DEFINE_GUIDNAMED(KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)
#endif

_Use_decl_annotations_
PAGED_CODE_SEG
RtPacketObject * RtPacketObject::Create(
    PDEVICE_CONTEXT          deviceContext,
    AudioIsochronousEngine * audioIsochronousEngine
)
{
    PAGED_CODE();

    RtPacketObject * rtPacketObject = new (POOL_FLAG_NON_PAGED, DRIVER_TAG) RtPacketObject(deviceContext, audioIsochronousEngine);

    if ((rtPacketObject != nullptr) && (rtPacketObject->m_rtPacketLock == nullptr))
    {
        // The wait lock failed to initialize (see RtPacketObject::RtPacketObject); the object is unusable.
        delete rtPacketObject;
        rtPacketObject = nullptr;
    }

    return rtPacketObject;
}

_Use_decl_annotations_
PAGED_CODE_SEG
RtPacketObject::RtPacketObject(
    PDEVICE_CONTEXT          deviceContext,
    AudioIsochronousEngine * audioIsochronousEngine
)
    : m_deviceContext(deviceContext), m_audioIsochronousEngine(audioIsochronousEngine)

{
    WDF_OBJECT_ATTRIBUTES attributes;
    NTSTATUS              status;

    PAGED_CODE();
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = deviceContext->Device;
    status = WdfWaitLockCreate(&attributes, &m_rtPacketLock);
    if (!NT_SUCCESS(status))
    {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_DEVICE, "WdfWaitLockCreate failed %!STATUS!", status);
        m_rtPacketLock = nullptr;
    }

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");
}

_Use_decl_annotations_
PAGED_CODE_SEG
RtPacketObject::~RtPacketObject()
{
    PAGED_CODE();
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    if (m_inputWaveFormat)
    {
        ExFreePoolWithTag(m_inputWaveFormat, DRIVER_TAG);
        m_inputWaveFormat = nullptr;
    }

    if (m_outputWaveFormat)
    {
        ExFreePoolWithTag(m_outputWaveFormat, DRIVER_TAG);
        m_outputWaveFormat = nullptr;
    }

    if (m_inputRtPacketInfoMemory != nullptr)
    {
        WdfObjectDelete(m_inputRtPacketInfoMemory);
        m_inputRtPacketInfoMemory = nullptr;
    }

    if (m_outputRtPacketInfoMemory != nullptr)
    {
        WdfObjectDelete(m_outputRtPacketInfoMemory);
        m_outputRtPacketInfoMemory = nullptr;
    }
    m_inputRtPacketInfo = m_outputRtPacketInfo = nullptr;

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::SetDataFormat(
    bool          isInput,
    ACXDATAFORMAT dataFormat
)
{
    PAGED_CODE();
    NTSTATUS status = STATUS_INVALID_PARAMETER;

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    RETURN_NTSTATUS_IF_TRUE(dataFormat == nullptr, STATUS_INVALID_PARAMETER);
    RETURN_NTSTATUS_IF_TRUE(!IsEqualGUID(KSDATAFORMAT_TYPE_AUDIO, AcxDataFormatGetMajorFormat(dataFormat)), STATUS_INVALID_PARAMETER);

    // KsDataFormat* ksDataFormat = AcxDataFormatGetKsDataFormat(dataFormat);
    GUID subFormat = AcxDataFormatGetSubFormat(dataFormat);

    PWAVEFORMATEX &                waveFormat = isInput ? m_inputWaveFormat : m_outputWaveFormat;
    PWAVEFORMATEX                  waveFormatEx = static_cast<PWAVEFORMATEX>(AcxDataFormatGetWaveFormatEx(dataFormat));
    PWAVEFORMATEXTENSIBLE          waveFormatExtensible = static_cast<PWAVEFORMATEXTENSIBLE>(AcxDataFormatGetWaveFormatExtensible(dataFormat));
    PWAVEFORMATEXTENSIBLE_IEC61937 waveFormatExtensibleIEC61937 = static_cast<PWAVEFORMATEXTENSIBLE_IEC61937>(AcxDataFormatGetWaveFormatExtensibleIec61937(dataFormat));
    ULONG                          avgBytesPerSec = 0;
    ULONG                          bytesPerSample = 0;

    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - waveFormatEx = %p, waveFormatExtensible = %p, waveFormatExtensibleIEC61937 = %p", waveFormatEx, waveFormatExtensible, waveFormatExtensibleIEC61937);

    if (waveFormatExtensibleIEC61937)
    {
        bytesPerSample = waveFormatExtensibleIEC61937->FormatExt.Format.wBitsPerSample / 8;
        avgBytesPerSec = waveFormatExtensibleIEC61937->FormatExt.Format.nAvgBytesPerSec;
    }
    else if (waveFormatExtensible)
    {
        bytesPerSample = waveFormatExtensible->Format.wBitsPerSample / 8;
        avgBytesPerSec = waveFormatExtensible->Format.nAvgBytesPerSec;
    }
    else if (waveFormatEx)
    {
        bytesPerSample = waveFormatEx->wBitsPerSample / 8;
        avgBytesPerSec = waveFormatEx->nAvgBytesPerSec;
    }

    if (isInput)
    {
        m_inputBytesPerSample = bytesPerSample;
        m_inputAvgBytesPerSec = avgBytesPerSec;
    }
    else
    {
        m_outputBytesPerSample = bytesPerSample;
        m_outputAvgBytesPerSec = avgBytesPerSec;
    }

    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - waveFormatEx = %p, waveFormatExtensible = %p, waveFormatExtensibleIEC61937 = %p", waveFormatEx, waveFormatExtensible, waveFormatExtensibleIEC61937);
    if (waveFormatEx)
    {
        // Free the previously allocated waveformat
        if (waveFormat)
        {
            ExFreePoolWithTag(waveFormat, DRIVER_TAG);
        }

        waveFormat = (PWAVEFORMATEX)ExAllocatePool2(
            POOL_FLAG_NON_PAGED,
            (waveFormatEx->wFormatTag == WAVE_FORMAT_PCM) ? sizeof(PCMWAVEFORMAT) : sizeof(WAVEFORMATEX) + waveFormatEx->cbSize,
            DRIVER_TAG
        );

        if (waveFormat)
        {
            RtlCopyMemory(waveFormat, waveFormatEx, (waveFormatEx->wFormatTag == WAVE_FORMAT_PCM) ? sizeof(PCMWAVEFORMAT) : sizeof(WAVEFORMATEX) + waveFormatEx->cbSize);
            // m_channels = AcxDataFormatGetChannelsCount(dataFormat);

            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - wFormatTag      = 0x%x", waveFormat->wFormatTag);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - nChannels       = %d  ", waveFormat->nChannels);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - nSamplesPerSec  = %d  ", waveFormat->nSamplesPerSec);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - nAvgBytesPerSec = %d  ", waveFormat->nAvgBytesPerSec);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - nBlockAlign     = %d  ", waveFormat->nBlockAlign);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - wBitsPerSample  = %d  ", waveFormat->wBitsPerSample);
            status = STATUS_SUCCESS;
        }
        else
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DRIVER, "%!FUNC! Exit %!STATUS!", status);

    return status;
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::ResetInternal(
    bool  isInput,
    ULONG deviceIndex
)
{
    RT_PACKET_INFO * rtPacketInfo = nullptr;
    ULONG            numOfDevices = 0;

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    if (isInput)
    {
        rtPacketInfo = m_inputRtPacketInfo;
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        rtPacketInfo = m_outputRtPacketInfo;
        numOfDevices = m_numOfOutputDevices;
    }

    if (deviceIndex < numOfDevices)
    {
        InterlockedExchange64((LONG64 *)&rtPacketInfo[deviceIndex].RtPacketEstimatedPosition, 0);
        ResetPosition(rtPacketInfo[deviceIndex], false);
        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - index, estimatedQPCPosition, %d, %llu", deviceIndex, rtPacketInfo[deviceIndex].RtPacketEstimatedPosition);
    }
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::ResetInternal(
    bool isInput
)
{
    ULONG numOfDevices = 0;

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    if (isInput)
    {
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        numOfDevices = m_numOfOutputDevices;
    }

    for (ULONG deviceIndex = 0; deviceIndex < numOfDevices; deviceIndex++)
    {
        ResetInternal(isInput, deviceIndex);
    }

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");
}

_Use_decl_annotations_
PAGED_CODE_SEG
void RtPacketObject::Pause(
    bool pauseInput,
    bool pauseOutput
)
{
    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    auto pause = [](RT_PACKET_INFO *& rtPacketInfo, ULONG numOfDevices) noexcept -> void {
        if ((rtPacketInfo == nullptr) || (numOfDevices == 0))
        {
            return;
        }
        for (ULONG deviceIndex = 0; deviceIndex < numOfDevices; deviceIndex++)
        {
            for (ULONG packet = 0; packet < rtPacketInfo[deviceIndex].RtPacketsCount; packet++)
            {
                if ((rtPacketInfo[deviceIndex].RtPackets[packet] != nullptr) && (rtPacketInfo[deviceIndex].RtPacketSize != 0))
                {
                    RtlZeroMemory(rtPacketInfo[deviceIndex].RtPackets[packet], rtPacketInfo[deviceIndex].RtPacketSize);
                }
            }
        }
    };

    auto setPause = [](RT_PACKET_INFO * rtPacketInfo, ULONG numOfDevices) noexcept -> void {
        for (ULONG deviceIndex = 0; (rtPacketInfo != nullptr) && (deviceIndex < numOfDevices); deviceIndex++)
        {
            InterlockedExchange(&rtPacketInfo[deviceIndex].Pause, TRUE);
        }
    };

    WdfWaitLockAcquire(m_rtPacketLock, nullptr);

    if (pauseInput)
    {
        setPause(m_inputRtPacketInfo, m_numOfInputDevices);
    }
    if (pauseOutput)
    {
        setPause(m_outputRtPacketInfo, m_numOfOutputDevices);
    }

    // Clear the packets once the mixing thread is done with them.
    m_audioIsochronousEngine->WaitForMixingPass();

    if (pauseInput)
    {
        pause(m_inputRtPacketInfo, m_numOfInputDevices);
    }
    if (pauseOutput)
    {
        pause(m_outputRtPacketInfo, m_numOfOutputDevices);
    }

    WdfWaitLockRelease(m_rtPacketLock);

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::Resume(
    bool  isInput,
    ULONG deviceIndex
)
{
    RT_PACKET_INFO * rtPacketInfo = nullptr;
    ULONG            numOfDevices = 0;

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    if (isInput)
    {
        rtPacketInfo = m_inputRtPacketInfo;
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        rtPacketInfo = m_outputRtPacketInfo;
        numOfDevices = m_numOfOutputDevices;
    }

    if (deviceIndex < numOfDevices)
    {
        InterlockedExchange(&rtPacketInfo[deviceIndex].Pause, FALSE);
    }
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::FeedOutputWriteBytes(
    ULONG /* ulByteCount */
)
{
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::SetRtPackets(
    bool    isInput,
    ULONG   deviceIndex,
    PVOID * rtPackets,
    ULONG   rtPacketsCount,
    ULONG   rtPacketSize,
    ULONG   channel,
    ULONG   numOfChannelsPerDevice
)
{
    NTSTATUS         status = STATUS_SUCCESS;
    RT_PACKET_INFO * rtPacketInfo = nullptr;
    ULONG            numOfDevices = 0;

    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry, %s, rtPacketsCount = %d, rtPacketSize = %d", isInput ? "Input" : "Output", rtPacketsCount, rtPacketSize);

    if (isInput)
    {
        rtPacketInfo = m_inputRtPacketInfo;
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        rtPacketInfo = m_outputRtPacketInfo;
        numOfDevices = m_numOfOutputDevices;
    }

    RETURN_NTSTATUS_IF_TRUE(deviceIndex >= numOfDevices, STATUS_INVALID_PARAMETER);

    WdfWaitLockAcquire(m_rtPacketLock, nullptr);

    if (rtPacketInfo[deviceIndex].RtPackets != nullptr)
    {
        WdfWaitLockRelease(m_rtPacketLock);
        RETURN_NTSTATUS_IF_TRUE(TRUE, STATUS_INVALID_DEVICE_STATE);
    }

    rtPacketInfo[deviceIndex].RtPacketsCount = rtPacketsCount;
    rtPacketInfo[deviceIndex].RtPacketSize = rtPacketSize;
    rtPacketInfo[deviceIndex].UsbChannel = channel;
    rtPacketInfo[deviceIndex].Channels = numOfChannelsPerDevice;

    // The new owner starts from the first packet. This is done here, once the slot is claimed, and not
    // when a stream is created, so that a stream created while another one holds the slot can't move
    // the running stream's packet position.
    ResetInternal(isInput, deviceIndex);
    ResetCurrentPacket(isInput, deviceIndex);

    // Publish the packets last, when the rest of the slot is complete.
    InterlockedExchangePointer(reinterpret_cast<PVOID volatile *>(&rtPacketInfo[deviceIndex].RtPackets), rtPackets);

    WdfWaitLockRelease(m_rtPacketLock);

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DRIVER, "%!FUNC! Exit %!STATUS!", status);

    return status;
}

_Use_decl_annotations_
PAGED_CODE_SEG
void RtPacketObject::UnsetRtPackets(
    bool    isInput,
    ULONG   deviceIndex,
    PVOID * rtPackets
)
{
    RT_PACKET_INFO * rtPacketInfo = nullptr;
    ULONG            numOfDevices = 0;

    PAGED_CODE();

    if (isInput)
    {
        rtPacketInfo = m_inputRtPacketInfo;
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        rtPacketInfo = m_outputRtPacketInfo;
        numOfDevices = m_numOfOutputDevices;
    }

    if (deviceIndex < numOfDevices)
    {
        // Clear the slot only if it holds this stream's packets. A stream whose registration failed,
        // because another stream already holds the slot, must not detach that stream's packets.
        WdfWaitLockAcquire(m_rtPacketLock, nullptr);
        if (rtPacketInfo[deviceIndex].RtPackets == rtPackets)
        {
            // The caller frees the packets next, so wait until the mixing thread is done with them.
            InterlockedExchangePointer(reinterpret_cast<PVOID volatile *>(&rtPacketInfo[deviceIndex].RtPackets), nullptr);
            m_audioIsochronousEngine->WaitForMixingPass();
            rtPacketInfo[deviceIndex].RtPacketsCount = 0;
            rtPacketInfo[deviceIndex].RtPacketSize = 0;
        }
        WdfWaitLockRelease(m_rtPacketLock);
    }
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::CopyFromRtPacketToOutputData(
    CStreamEngine *  streamEngine,
    ULONG            deviceIndex,
    PUCHAR           buffer,
    ULONG            length,
    ULONG            totalProcessedBytesSoFar,
    TransferObject * transferObject,
    ULONGLONG        firstSampleQpc,
    ULONG            usbBytesPerSample,
    ULONG /* usbValidBitsPerSample */,
    ULONG usbChannels
)
{
    NTSTATUS status = STATUS_SUCCESS;
    ULONG    bytesCopiedSrcData = 0;
    ULONG    bytesCopiedSrcDataUpToBoundary = 0;
    ULONG    bytesCopiedDstData = 0;
    ULONG    bytesCopiedUpToBoundary = 0;

    PAGED_CODE();

    RETURN_NTSTATUS_IF_TRUE_ACTION(deviceIndex >= m_numOfOutputDevices, status = STATUS_INVALID_PARAMETER, status);

    RT_PACKET_INFO * rtPacketInfo = &(m_outputRtPacketInfo[deviceIndex]);

    // This runs in a mixing pass, so the slot stays as it is until the end of the pass if its packets are set now.
    PVOID * const rtPackets = static_cast<PVOID *>(ReadPointerAcquire(reinterpret_cast<PVOID const volatile *>(&rtPacketInfo->RtPackets)));

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry, RtPacketPosition, rtPacketSize, rtPacketsCount = %llu, %u, %u", rtPacketInfo->RtPacketPosition, rtPacketInfo->RtPacketSize, rtPacketInfo->RtPacketsCount);

    ASSERT(buffer != nullptr);
    ASSERT(length != 0);
    ASSERT(transferObject != nullptr);
    ASSERT(m_deviceContext != nullptr);
    ASSERT(streamEngine != nullptr);
    ASSERT(transferObject->GetTransferredBytesInThisIrp() != 0);

    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - TransferredBytesInThisIrp = %u", transferObject->GetTransferredBytesInThisIrp());
    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - m_outputRtPacketInfo[deviceIndex].rtPacketSize = %u", rtPacketInfo->RtPacketSize);

    IF_TRUE_ACTION_JUMP(buffer == nullptr, status = STATUS_INVALID_PARAMETER, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(length == 0, status = STATUS_INVALID_PARAMETER, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(transferObject == nullptr, status = STATUS_INVALID_PARAMETER, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(m_deviceContext == nullptr, status = STATUS_UNSUCCESSFUL, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(streamEngine == nullptr, status = STATUS_UNSUCCESSFUL, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(transferObject->GetTransferredBytesInThisIrp() == 0, status = STATUS_UNSUCCESSFUL, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP((rtPackets == nullptr) || (rtPacketInfo->RtPacketsCount == 0), status = STATUS_SUCCESS, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(rtPacketInfo->RtPacketSize == 0, status = STATUS_UNSUCCESSFUL, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP(rtPacketInfo->Pause, status = STATUS_SUCCESS, CopyFromRtPacketToOutputData_Exit);
    IF_TRUE_ACTION_JUMP((usbBytesPerSample * usbChannels) == 0, status = STATUS_UNSUCCESSFUL, CopyFromRtPacketToOutputData_Exit);

    bool fedRtPacket = false;

    //
    // Every channel advances by the same number of whole USB frames, so RtPacketPosition stays frame aligned.
    //
    ULONG frames = length / (usbBytesPerSample * usbChannels);

    switch (m_audioIsochronousEngine->GetAudioStreamPropertySet().AudioProperty.CurrentSampleFormat)
    {
    case UACSampleFormat::UAC_SAMPLE_FORMAT_PCM: {
        for (ULONG acxCh = 0; acxCh < rtPacketInfo->Channels; acxCh++)
        {
            bool  copySamples = ((acxCh + rtPacketInfo->UsbChannel) < m_audioIsochronousEngine->GetAudioStreamPropertySet().OutputProperty.UsbChannels);
            ULONG rtPacketIndex = (rtPacketInfo->RtPacketPosition / rtPacketInfo->RtPacketSize) % rtPacketInfo->RtPacketsCount;
            ULONG srcIndexInRtPacket = rtPacketInfo->RtPacketPosition % rtPacketInfo->RtPacketSize + acxCh * m_outputBytesPerSample;
            PBYTE srcData = (PBYTE)rtPackets[rtPacketIndex];
            PBYTE dstData = (PBYTE)buffer;

            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, srcIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, srcIndexInRtPacket);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - dstData, buffer, length = %p, %p, %u", dstData, buffer, length);

            ULONG dstIndex = (acxCh + rtPacketInfo->UsbChannel) * usbBytesPerSample;
            for (ULONG frame = 0; frame < frames; frame++)
            {
                // TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - srcIndexInRtPacket, dstIndex = %u, %u", srcIndexInRtPacket, dstIndex);
                const bool inBounds = ((dstIndex + m_outputBytesPerSample) <= length) && ((srcIndexInRtPacket + m_outputBytesPerSample) <= rtPacketInfo->RtPacketSize);

                // To accommodate differing specifications between the bytesPerSample of the device and ACX audio, the following code modifications are necessary.
                if (copySamples && inBounds)
                {
                    if (m_outputBytesPerSample == 2)
                    {
                        PSHORT outSample = (PSHORT)(dstData + dstIndex);
                        LONG   thisSample = (LONG)(*outSample) + *(PSHORT)(srcData + srcIndexInRtPacket);
                        if (thisSample > 0x7fff)
                        {
                            *outSample = 0x7fff;
                        }
                        else if (thisSample < -0x8000)
                        {
                            *outSample = -0x8000;
                        }
                        else
                        {
                            *outSample = (SHORT)thisSample;
                        }
                    }
                    else if (m_outputBytesPerSample == 3)
                    {
                        PUCHAR          outSample = (PUCHAR)(dstData + dstIndex);
                        volatile BYTE * wdmSample = (volatile BYTE *)(srcData + srcIndexInRtPacket);
                        LONG            thisSample = (LONG)((ULONG)outSample[0] + ((ULONG)outSample[1] << 8)) + ((LONG)((PCHAR)outSample)[2] << 16) + (LONG)((ULONG)wdmSample[0] + ((ULONG)wdmSample[1] << 8)) + ((LONG)((PCHAR)wdmSample)[2] << 16);
                        if (thisSample > 0x7fffff)
                        {
                            outSample[0] = 0xff;
                            outSample[1] = 0xff;
                            outSample[2] = 0x7f;
                        }
                        else if (thisSample < -0x800000)
                        {
                            outSample[0] = 0x00;
                            outSample[1] = 0x00;
                            outSample[2] = 0x80;
                        }
                        else
                        {
                            outSample[0] = ((PUCHAR)(&thisSample))[0];
                            outSample[1] = ((PUCHAR)(&thisSample))[1];
                            outSample[2] = ((PUCHAR)(&thisSample))[2];
                        }
                    }
                    else if (m_outputBytesPerSample == 4)
                    {
                        PUCHAR          outSample = (PUCHAR)(dstData + dstIndex);
                        volatile BYTE * wdmSample = (volatile BYTE *)(srcData + srcIndexInRtPacket);
                        LONGLONG        thisSample = (LONGLONG) * ((LONG *)outSample) + (LONGLONG) * ((LONG *)wdmSample);

                        if (thisSample > 0x7fffffffLL)
                        {
                            outSample[0] = 0xff;
                            outSample[1] = 0xff;
                            outSample[2] = 0xff;
                            outSample[3] = 0x7f;
                        }
                        else if (thisSample < -0x80000000LL)
                        {
                            outSample[0] = 0x00;
                            outSample[1] = 0x00;
                            outSample[2] = 0x00;
                            outSample[3] = 0x80;
                        }
                        else
                        {
                            outSample[0] = ((PUCHAR)(&thisSample))[0];
                            outSample[1] = ((PUCHAR)(&thisSample))[1];
                            outSample[2] = ((PUCHAR)(&thisSample))[2];
                            outSample[3] = ((PUCHAR)(&thisSample))[3];
                        }
                    }
                }
                dstIndex += (usbBytesPerSample * usbChannels);
                srcIndexInRtPacket += m_outputBytesPerSample * rtPacketInfo->Channels;
                bytesCopiedDstData += m_outputBytesPerSample;
                bytesCopiedSrcData += m_outputBytesPerSample;
                if (srcIndexInRtPacket >= rtPacketInfo->RtPacketSize)
                {
                    // {
                    // 	CHAR outputString[100] = "";
                    // 	sprintf_s(outputString, sizeof(outputString), "DumpByteArray rtPackets[%d]", rtPacketIndex);
                    // 	DumpByteArray(outputString, (UCHAR*)rtPackets[rtPacketIndex], rtPacketInfo->RtPacketSize);
                    // }
                    bytesCopiedUpToBoundary = totalProcessedBytesSoFar + bytesCopiedDstData;
                    bytesCopiedSrcDataUpToBoundary = bytesCopiedSrcData;
                    fedRtPacket = true;
                    srcIndexInRtPacket = acxCh * m_outputBytesPerSample;
                    rtPacketIndex++;
                    rtPacketIndex %= rtPacketInfo->RtPacketsCount;
                    srcData = ((PBYTE)rtPackets[rtPacketIndex]);
                    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, srcIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, srcIndexInRtPacket);
                }
            }
        }
    }
    break;
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEEE_FLOAT: {
        for (ULONG acxCh = 0; acxCh < rtPacketInfo->Channels; acxCh++)
        {
            bool  copySamples = ((acxCh + rtPacketInfo->UsbChannel) < m_audioIsochronousEngine->GetAudioStreamPropertySet().OutputProperty.UsbChannels);
            ULONG rtPacketIndex = (rtPacketInfo->RtPacketPosition / rtPacketInfo->RtPacketSize) % rtPacketInfo->RtPacketsCount;
            ULONG srcIndexInRtPacket = rtPacketInfo->RtPacketPosition % rtPacketInfo->RtPacketSize + acxCh * m_outputBytesPerSample;
            PBYTE srcData = (PBYTE)rtPackets[rtPacketIndex];
            PBYTE dstData = (PBYTE)buffer;

            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, srcIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, srcIndexInRtPacket);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - dstData, buffer, length = %p, %p, %u", dstData, buffer, length);

            ULONG dstIndex = (acxCh + rtPacketInfo->UsbChannel) * usbBytesPerSample;
            for (ULONG frame = 0; frame < frames; frame++)
            {
                // TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - srcIndexInRtPacket, dstIndex = %u, %u", srcIndexInRtPacket, dstIndex);

                float * outSample = (float *)(dstData + dstIndex);
                if (copySamples && ((dstIndex + sizeof(float)) <= length) && ((srcIndexInRtPacket + sizeof(float)) <= rtPacketInfo->RtPacketSize))
                {
                    *outSample = *outSample + *(float *)(srcData + srcIndexInRtPacket);
                }

                dstIndex += (usbBytesPerSample * usbChannels);
                srcIndexInRtPacket += m_outputBytesPerSample * rtPacketInfo->Channels;
                bytesCopiedDstData += m_outputBytesPerSample;
                bytesCopiedSrcData += m_outputBytesPerSample;
                if (srcIndexInRtPacket >= rtPacketInfo->RtPacketSize)
                {
                    // {
                    // 	CHAR outputString[100] = "";
                    // 	sprintf_s(outputString, sizeof(outputString), "DumpByteArray rtPackets[%d]", rtPacketIndex);
                    // 	DumpByteArray(outputString, (UCHAR*)rtPackets[rtPacketIndex], rtPacketInfo->RtPacketSize);
                    // }
                    bytesCopiedUpToBoundary = totalProcessedBytesSoFar + bytesCopiedDstData;
                    bytesCopiedSrcDataUpToBoundary = bytesCopiedSrcData;
                    fedRtPacket = true;
                    srcIndexInRtPacket = acxCh * m_outputBytesPerSample;
                    rtPacketIndex++;
                    rtPacketIndex %= rtPacketInfo->RtPacketsCount;
                    srcData = ((PBYTE)rtPackets[rtPacketIndex]);
                    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, srcIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, srcIndexInRtPacket);
                }
            }
        }
    }
    break;
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_AC_3:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_MPEG_2_AAC_ADTS:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_DTS_I:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_DTS_II:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_DTS_III:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_TYPE_III_WMA: {
        ASSERT(usbChannels == rtPacketInfo->Channels);
        ASSERT(m_outputBytesPerSample == 2);
        ASSERT(rtPacketInfo->UsbChannel == 0);
        ULONG rtPacketIndex = (rtPacketInfo->RtPacketPosition / rtPacketInfo->RtPacketSize) % rtPacketInfo->RtPacketsCount;
        ULONG srcIndexInRtPacket = rtPacketInfo->RtPacketPosition % rtPacketInfo->RtPacketSize;
        PBYTE srcData = (PBYTE)rtPackets[rtPacketIndex];
        PBYTE dstData = (PBYTE)buffer;

        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - rtPacketIndex, srcIndexInRtPacket, %u, %u", rtPacketIndex, srcIndexInRtPacket);
        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - dstData, buffer, length = %p, %p, %u", dstData, buffer, length);

        if ((srcIndexInRtPacket + length) <= rtPacketInfo->RtPacketSize)
        {
            RtlCopyMemory(dstData, srcData + srcIndexInRtPacket, length);
            srcIndexInRtPacket += length;
            bytesCopiedSrcData += length;
            if (srcIndexInRtPacket == rtPacketInfo->RtPacketSize)
            {
                bytesCopiedUpToBoundary = totalProcessedBytesSoFar + length;
                bytesCopiedSrcDataUpToBoundary = bytesCopiedSrcData;
                fedRtPacket = true;
                TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - rtPacketIndex, srcIndexInRtPacket, %u, %u", rtPacketIndex, srcIndexInRtPacket);
            }
        }
        else
        {
            RtlCopyMemory(dstData, srcData + srcIndexInRtPacket, rtPacketInfo->RtPacketSize - srcIndexInRtPacket);
            rtPacketIndex++;
            rtPacketIndex %= rtPacketInfo->RtPacketsCount;
            bytesCopiedSrcDataUpToBoundary = rtPacketInfo->RtPacketSize - srcIndexInRtPacket;

            srcData = ((PBYTE)rtPackets[rtPacketIndex]);
            RtlCopyMemory(dstData + (rtPacketInfo->RtPacketSize - srcIndexInRtPacket), srcData, min(length - (rtPacketInfo->RtPacketSize - srcIndexInRtPacket), rtPacketInfo->RtPacketSize));

            bytesCopiedUpToBoundary = totalProcessedBytesSoFar + (rtPacketInfo->RtPacketSize - srcIndexInRtPacket);
            srcIndexInRtPacket = length - (rtPacketInfo->RtPacketSize - srcIndexInRtPacket);
            bytesCopiedSrcData += length;
            fedRtPacket = true;
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - rtPacketIndex, srcIndexInRtPacket, %u, %u", rtPacketIndex, srcIndexInRtPacket);
        }
    }
    break;
    default:
        break;
    }

    const ULONGLONG startPosition = rtPacketInfo->RtPacketPosition;
    const ULONG     blockAlign = m_outputBytesPerSample * rtPacketInfo->Channels;
    const ULONG     sampleRate = m_audioIsochronousEngine->GetAudioStreamPropertySet().AudioProperty.SampleRate;

    // Before Windows is told about a complete packet, because it may ask for the position then.
    AdvancePosition(*rtPacketInfo, bytesCopiedSrcData, blockAlign, sampleRate, firstSampleQpc);

    if (fedRtPacket)
    {
        // Calculate the time when filling is completed in RtPacket.
        // The ratio used in the calculation is based on the amount of data transferred within this URB. For output, use DST.
        ULONGLONG estimatedQPCPosition = transferObject->CalculateEstimatedQPCPosition(bytesCopiedUpToBoundary);
        InterlockedExchange64((LONG64 *)&rtPacketInfo->RtPacketEstimatedPosition, startPosition + bytesCopiedSrcDataUpToBoundary);

        if ((firstSampleQpc != 0ULL) && (blockAlign != 0) && (sampleRate != 0))
        {
            // Windows derives the position from this time. It takes it as the moment when the device has played everything that
            // was written, and that includes the next packet. So it has to be the end of the next packet, which is later than now.
            const ULONG blocksUpToNextEnd = ((2 * rtPacketInfo->RtPacketSize) - (ULONG)(startPosition % rtPacketInfo->RtPacketSize)) / blockAlign;
            estimatedQPCPosition = firstSampleQpc + (((LONGLONG)blocksUpToNextEnd * m_deviceContext->PerformanceCounterFrequency.QuadPart) / sampleRate);
        }

        // Passing the incremented value to AcxRtStreamNotifyPacketComplete will overwrite the waveform being transferred.
        ULONGLONG completedRtPacket = (ULONG)InterlockedIncrement((PLONG)&rtPacketInfo->RtPacketCurrentPacket) - 1;

        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - index, completedRtPacket, estimatedQPCPosition, qpcPosition, PeriodQPCPosition, bytesCopiedUpToBoundary, TransferredBytesInThisIrp, RtPacketEstimatedPosition, bytesCopiedSrcDataUpToBoundary, %d, %llu, %llu, %llu, %llu, %u, %u, %llu, %u", transferObject->GetIndex(), completedRtPacket, estimatedQPCPosition, transferObject->GetQPCPosition(), transferObject->GetPeriodQPCPosition(), bytesCopiedUpToBoundary, transferObject->GetTransferredBytesInThisIrp(), rtPacketInfo->RtPacketEstimatedPosition, bytesCopiedSrcDataUpToBoundary);

        // Tell ACX we've completed the packet.
        if ((streamEngine != nullptr) && (streamEngine->GetACXStream() != nullptr))
        {
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, "call AcxRtStreamNotifyPacketComplete(%p, %llu, %llu)", streamEngine != nullptr ? streamEngine->GetACXStream() : (void *)(1), completedRtPacket, estimatedQPCPosition);
            (void)AcxRtStreamNotifyPacketComplete(streamEngine->GetACXStream(), completedRtPacket, estimatedQPCPosition);
        }
    }

CopyFromRtPacketToOutputData_Exit:
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit, RtPacketPosition, bytesCopiedSrcData, bytesCopiedUpToBoundary = %llu, %u, %u", rtPacketInfo->RtPacketPosition, bytesCopiedSrcData, bytesCopiedUpToBoundary);

    return status;
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::CopyToRtPacketFromInputData(
    CStreamEngine *  streamEngine,
    ULONG            deviceIndex,
    PUCHAR           buffer,
    ULONG            length,
    ULONG            totalProcessedBytesSoFar,
    TransferObject * transferObject,
    ULONGLONG        firstSampleQpc,
    ULONG            usbBytesPerSample,
    ULONG /* usbValidBitsPerSample */,
    ULONG usbChannels
)
{
    NTSTATUS status = STATUS_SUCCESS;
    ULONG    bytesCopiedSrcData = 0;
    ULONG    bytesCopiedDstData = 0;
    ULONG    bytesCopiedDstDataUpToBoundary = 0;
    ULONG    bytesCopiedUpToBoundary = 0;

    PAGED_CODE();

    RETURN_NTSTATUS_IF_TRUE_ACTION(deviceIndex >= m_numOfInputDevices, status = STATUS_INVALID_PARAMETER, status);

    RT_PACKET_INFO * rtPacketInfo = &(m_inputRtPacketInfo[deviceIndex]);

    // This runs in a mixing pass, so the slot stays as it is until the end of the pass if its packets are set now.
    PVOID * const rtPackets = static_cast<PVOID *>(ReadPointerAcquire(reinterpret_cast<PVOID const volatile *>(&rtPacketInfo->RtPackets)));

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry, RtPacketPosition, rtPacketSize, rtPacketsCount = %llu, %u, %u", rtPacketInfo->RtPacketPosition, rtPacketInfo->RtPacketSize, rtPacketInfo->RtPacketsCount);

    ASSERT(buffer != nullptr);
    ASSERT(length != 0);
    ASSERT(transferObject != nullptr);
    ASSERT(m_deviceContext != nullptr);
    ASSERT(streamEngine != nullptr);
    ASSERT(transferObject->GetTransferredBytesInThisIrp() != 0);

    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - TransferredBytesInThisIrp = %u", transferObject->GetTransferredBytesInThisIrp());
    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - m_inputRtPacketInfo[deviceIndex].rtPacketSize = %u", rtPacketInfo->RtPacketSize);

    IF_TRUE_ACTION_JUMP(buffer == nullptr, status = STATUS_INVALID_PARAMETER, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(length == 0, status = STATUS_INVALID_PARAMETER, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(transferObject == nullptr, status = STATUS_INVALID_PARAMETER, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(m_deviceContext == nullptr, status = STATUS_UNSUCCESSFUL, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(streamEngine == nullptr, status = STATUS_UNSUCCESSFUL, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(transferObject->GetTransferredBytesInThisIrp() == 0, status = STATUS_UNSUCCESSFUL, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP((rtPackets == nullptr) || (rtPacketInfo->RtPacketsCount == 0), status = STATUS_SUCCESS, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(rtPacketInfo->RtPacketSize == 0, status = STATUS_UNSUCCESSFUL, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP(rtPacketInfo->Pause, status = STATUS_SUCCESS, CopyToRtPacketFromInputData_Exit);
    IF_TRUE_ACTION_JUMP((usbBytesPerSample * usbChannels) == 0, status = STATUS_UNSUCCESSFUL, CopyToRtPacketFromInputData_Exit);

    bool filledRtPacket = false;

    //
    // Every channel advances by the same number of whole USB frames, so RtPacketPosition stays frame aligned.
    // A trailing partial frame from the device is dropped.
    //
    ULONG frames = length / (usbBytesPerSample * usbChannels);

    switch (m_audioIsochronousEngine->GetAudioStreamPropertySet().AudioProperty.CurrentSampleFormat)
    {
    case UACSampleFormat::UAC_SAMPLE_FORMAT_PCM: {
        for (ULONG acxCh = 0; acxCh < rtPacketInfo->Channels; acxCh++)
        {
            bool  copySamples = ((acxCh + rtPacketInfo->UsbChannel) < m_audioIsochronousEngine->GetAudioStreamPropertySet().InputProperty.UsbChannels);
            ULONG rtPacketIndex = (rtPacketInfo->RtPacketPosition / rtPacketInfo->RtPacketSize) % rtPacketInfo->RtPacketsCount;
            ULONG dstIndexInRtPacket = rtPacketInfo->RtPacketPosition % rtPacketInfo->RtPacketSize + acxCh * m_inputBytesPerSample;
            PBYTE srcData = (PBYTE)buffer;
            PBYTE dstData = (PBYTE)rtPackets[rtPacketIndex];

            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, dstIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, dstIndexInRtPacket);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - srcData, buffer, length = %p, %p, %u", srcData, buffer, length);

            ULONG srcIndex = (acxCh + rtPacketInfo->UsbChannel) * usbBytesPerSample;
            for (ULONG frame = 0; frame < frames; frame++)
            {
                // TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - dstIndexInRtPacket, dstIndex = %u, %u", dstIndexInRtPacket, srcIndex);
                const bool dstInBounds = (dstIndexInRtPacket + m_inputBytesPerSample) <= rtPacketInfo->RtPacketSize;
                const bool srcInBounds = (srcIndex + m_inputBytesPerSample) <= length;

                // To accommodate differing specifications between the bytesPerSample of the device and ACX audio, the following code modifications are necessary.
                if (!dstInBounds)
                {
                    // Skip a sample that would cross the end of the RT packet.
                }
                else if (copySamples && srcInBounds)
                {
                    if (m_inputBytesPerSample == 2)
                    {
                        *(PSHORT)(dstData + dstIndexInRtPacket) = *(PSHORT)(srcData + srcIndex);
                    }
                    else if (m_inputBytesPerSample == 3)
                    {
                        *(dstData + dstIndexInRtPacket) = *(srcData + srcIndex);
                        *(dstData + dstIndexInRtPacket + 1) = *(srcData + srcIndex + 1);
                        *(dstData + dstIndexInRtPacket + 2) = *(srcData + srcIndex + 2);
                    }
                    else if (m_inputBytesPerSample == 4)
                    {
                        *((LONG *)(dstData + dstIndexInRtPacket)) = *((LONG *)(srcData + srcIndex));
                    }
                }
                else
                {
                    if (m_inputBytesPerSample == 2)
                    {
                        *(PSHORT)(dstData + dstIndexInRtPacket) = 0;
                    }
                    else if (m_inputBytesPerSample == 3)
                    {
                        *(dstData + dstIndexInRtPacket) = 0;
                        *(dstData + dstIndexInRtPacket + 1) = 0;
                        *(dstData + dstIndexInRtPacket + 2) = 0;
                    }
                    else if (m_inputBytesPerSample == 4)
                    {
                        *((LONG *)(dstData + dstIndexInRtPacket)) = 0;
                    }
                }
                srcIndex += (usbBytesPerSample * usbChannels);
                dstIndexInRtPacket += m_inputBytesPerSample * rtPacketInfo->Channels;
                bytesCopiedDstData += m_inputBytesPerSample;
                bytesCopiedSrcData += m_inputBytesPerSample;
                if (dstIndexInRtPacket >= rtPacketInfo->RtPacketSize)
                {
                    bytesCopiedUpToBoundary = totalProcessedBytesSoFar + bytesCopiedSrcData;
                    bytesCopiedDstDataUpToBoundary = bytesCopiedDstData;
                    filledRtPacket = true;
                    dstIndexInRtPacket = acxCh * m_inputBytesPerSample;
                    rtPacketIndex++;
                    rtPacketIndex %= rtPacketInfo->RtPacketsCount;
                    dstData = ((PBYTE)rtPackets[rtPacketIndex]);
                    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, dstIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, dstIndexInRtPacket);
                }
            }
        }
    }
    break;
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEEE_FLOAT: {
        for (ULONG acxCh = 0; acxCh < rtPacketInfo->Channels; acxCh++)
        {
            bool  copySamples = ((acxCh + rtPacketInfo->UsbChannel) < m_audioIsochronousEngine->GetAudioStreamPropertySet().InputProperty.UsbChannels);
            ULONG rtPacketIndex = (rtPacketInfo->RtPacketPosition / rtPacketInfo->RtPacketSize) % rtPacketInfo->RtPacketsCount;
            ULONG dstIndexInRtPacket = rtPacketInfo->RtPacketPosition % rtPacketInfo->RtPacketSize + acxCh * m_inputBytesPerSample;
            PBYTE srcData = (PBYTE)buffer;
            PBYTE dstData = (PBYTE)rtPackets[rtPacketIndex];

            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, dstIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, dstIndexInRtPacket);
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - srcData, buffer, length = %p, %p, %u", srcData, buffer, length);
            ULONG srcIndex = (acxCh + rtPacketInfo->UsbChannel) * usbBytesPerSample;
            for (ULONG frame = 0; frame < frames; frame++)
            {
                // TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - dstIndexInRtPacket, dstIndex = %u, %u", dstIndexInRtPacket, srcIndex);

                if ((dstIndexInRtPacket + sizeof(float)) > rtPacketInfo->RtPacketSize)
                {
                    // Skip a sample that would cross the end of the RT packet.
                }
                else if (copySamples && ((srcIndex + sizeof(float)) <= length))
                {
                    *((float *)(dstData + dstIndexInRtPacket)) = *((float *)(srcData + srcIndex));
                }
                else
                {
                    *((float *)(dstData + dstIndexInRtPacket)) = (float)0;
                }
                srcIndex += (usbBytesPerSample * usbChannels);
                dstIndexInRtPacket += m_inputBytesPerSample * rtPacketInfo->Channels;
                bytesCopiedDstData += m_inputBytesPerSample;
                bytesCopiedSrcData += m_inputBytesPerSample;
                if (dstIndexInRtPacket >= rtPacketInfo->RtPacketSize)
                {
                    bytesCopiedUpToBoundary = totalProcessedBytesSoFar + bytesCopiedSrcData;
                    bytesCopiedDstDataUpToBoundary = bytesCopiedDstData;
                    filledRtPacket = true;
                    dstIndexInRtPacket = acxCh * m_inputBytesPerSample;
                    rtPacketIndex++;
                    rtPacketIndex %= rtPacketInfo->RtPacketsCount;
                    dstData = ((PBYTE)rtPackets[rtPacketIndex]);
                    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - acxCh, rtPacketIndex, dstIndexInRtPacket, %u, %u, %u", acxCh, rtPacketIndex, dstIndexInRtPacket);
                }
            }
        }
    }
    break;
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_AC_3:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_MPEG_2_AAC_ADTS:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_DTS_I:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_DTS_II:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_IEC61937_DTS_III:
    case UACSampleFormat::UAC_SAMPLE_FORMAT_TYPE_III_WMA: {
        ASSERT(usbChannels == rtPacketInfo->Channels);
        ASSERT(m_inputBytesPerSample == 2);
        ASSERT(rtPacketInfo->UsbChannel == 0);
        ULONG rtPacketIndex = (rtPacketInfo->RtPacketPosition / rtPacketInfo->RtPacketSize) % rtPacketInfo->RtPacketsCount;
        ULONG dstIndexInRtPacket = rtPacketInfo->RtPacketPosition % rtPacketInfo->RtPacketSize;
        PBYTE srcData = (PBYTE)buffer;
        PBYTE dstData = (PBYTE)rtPackets[rtPacketIndex];

        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - rtPacketIndex, dstIndexInRtPacket, %u, %u", rtPacketIndex, dstIndexInRtPacket);
        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - srcData, buffer, length = %p, %p, %u", srcData, buffer, length);

        if ((dstIndexInRtPacket + length) <= rtPacketInfo->RtPacketSize)
        {
            RtlCopyMemory(dstData + dstIndexInRtPacket, srcData, length);
            dstIndexInRtPacket += length;
            bytesCopiedDstData += length;
            if (dstIndexInRtPacket == rtPacketInfo->RtPacketSize)
            {
                bytesCopiedUpToBoundary = totalProcessedBytesSoFar + length;
                bytesCopiedDstDataUpToBoundary = bytesCopiedDstData;
                filledRtPacket = true;
                TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - rtPacketIndex, dstIndexInRtPacket, %u, %u", rtPacketIndex, dstIndexInRtPacket);
            }
        }
        else
        {
            RtlCopyMemory(dstData + dstIndexInRtPacket, srcData, rtPacketInfo->RtPacketSize - dstIndexInRtPacket);
            rtPacketIndex++;
            rtPacketIndex %= rtPacketInfo->RtPacketsCount;
            bytesCopiedDstDataUpToBoundary = rtPacketInfo->RtPacketSize - dstIndexInRtPacket;

            dstData = ((PBYTE)rtPackets[rtPacketIndex]);
            RtlCopyMemory(dstData, srcData + (rtPacketInfo->RtPacketSize - dstIndexInRtPacket), min(length - (rtPacketInfo->RtPacketSize - dstIndexInRtPacket), rtPacketInfo->RtPacketSize));

            bytesCopiedUpToBoundary = totalProcessedBytesSoFar + (rtPacketInfo->RtPacketSize - dstIndexInRtPacket);
            bytesCopiedDstData += length;
            filledRtPacket = true;
            TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - rtPacketIndex, dstIndexInRtPacket, %u, %u", rtPacketIndex, dstIndexInRtPacket);
        }
    }
    break;
    default:
        break;
    }

    const ULONGLONG startPosition = rtPacketInfo->RtPacketPosition;
    const ULONG     blockAlign = m_inputBytesPerSample * rtPacketInfo->Channels;
    const ULONG     sampleRate = m_audioIsochronousEngine->GetAudioStreamPropertySet().AudioProperty.SampleRate;

    // Before Windows is told about a complete packet, because it may ask for the position then.
    AdvancePosition(*rtPacketInfo, bytesCopiedDstData, blockAlign, sampleRate, firstSampleQpc);

    if (filledRtPacket)
    { // Calculate the time when filling is completed in RtPacket.
        // The ratio used in the calculation is based on the amount of data transferred within this URB. For input, use SRC.
        ULONGLONG estimatedQPCPosition = transferObject->CalculateEstimatedQPCPosition(bytesCopiedUpToBoundary);
        InterlockedExchange64((LONG64 *)&rtPacketInfo->RtPacketEstimatedPosition, startPosition + bytesCopiedDstDataUpToBoundary);

        const LONGLONG frequency = m_deviceContext->PerformanceCounterFrequency.QuadPart;
        const ULONG    blocksPerRtPacket = (blockAlign != 0) ? (rtPacketInfo->RtPacketSize / blockAlign) : 0;
        LONGLONG       rtPacketDuration = 0LL;

        if (sampleRate != 0)
        {
            rtPacketDuration = ((LONGLONG)blocksPerRtPacket * frequency) / sampleRate;
            if ((firstSampleQpc != 0ULL) && (blockAlign != 0))
            {
                // The bus time of the samples is more accurate than an estimate from when the transfer was processed.
                const ULONG blocksUpToBoundary = (rtPacketInfo->RtPacketSize - (ULONG)(startPosition % rtPacketInfo->RtPacketSize)) / blockAlign;
                estimatedQPCPosition = firstSampleQpc + (((LONGLONG)blocksUpToBoundary * frequency) / sampleRate);
            }
        }

        ULONGLONG completedRtPacket = CompleteCapturePacket(*rtPacketInfo, estimatedQPCPosition - rtPacketDuration);

        TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - index, completedRtPacket, estimatedQPCPosition, qpcPosition, PeriodQPCPosition, bytesCopiedUpToBoundary, TransferredBytesInThisIrp, RtPacketEstimatedPosition, bytesCopiedDstDataUpToBoundary, %d, %llu, %llu, %llu, %llu, %u, %u, %llu, %u", transferObject->GetIndex(), completedRtPacket, estimatedQPCPosition, transferObject->GetQPCPosition(), transferObject->GetPeriodQPCPosition(), bytesCopiedUpToBoundary, transferObject->GetTransferredBytesInThisIrp(), rtPacketInfo->RtPacketEstimatedPosition, bytesCopiedDstDataUpToBoundary);

        // Tell ACX we've completed the packet.
        if ((streamEngine != nullptr) && (streamEngine->GetACXStream() != nullptr))
        {
            (void)AcxRtStreamNotifyPacketComplete(streamEngine->GetACXStream(), completedRtPacket, estimatedQPCPosition);
            TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "call AcxRtStreamNotifyPacketComplete(%p, %llu, %llu)", streamEngine != nullptr ? streamEngine->GetACXStream() : (void *)(1), completedRtPacket, estimatedQPCPosition);
        }
        else
        {
            TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "can't call AcxRtStreamNotifyPacketComplete, %p, %p", streamEngine, (streamEngine != nullptr) ? streamEngine->GetACXStream() : nullptr);
        }
    }

CopyToRtPacketFromInputData_Exit:
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit, RtPacketPosition, bytesCopiedUpToBoundary, bytesCopiedDstData = %llu, %u, %u", rtPacketInfo->RtPacketPosition, bytesCopiedUpToBoundary, bytesCopiedDstData);

    return status;
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::GetCurrentPacket(
    bool   isInput,
    ULONG  deviceIndex,
    PULONG currentPacket
)
{

    NTSTATUS status = STATUS_SUCCESS;

    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    RETURN_NTSTATUS_IF_TRUE(deviceIndex >= (isInput ? m_numOfInputDevices : m_numOfOutputDevices), STATUS_INVALID_PARAMETER);

    if (isInput)
    {
        *currentPacket = (ULONG)InterlockedCompareExchange((LONG *)&m_inputRtPacketInfo[deviceIndex].RtPacketCurrentPacket, -1, -1);
    }
    else
    {
        *currentPacket = (ULONG)InterlockedCompareExchange((LONG *)&m_outputRtPacketInfo[deviceIndex].RtPacketCurrentPacket, -1, -1);

        // {
        // 	ULONG rtPacketIndex = 0;
        // 	CHAR outputString[100] = "";
        // 	sprintf_s(outputString, sizeof(outputString), "DumpByteArray SetRenderPacket rtPackets[%d]", rtPacketIndex);
        // 	DumpByteArray(outputString, (UCHAR*)m_outputRtPacketInfo[deviceIndex].rtPackets[rtPacketIndex], m_outputRtPacketInfo[deviceIndex].rtPacketSize);
        // }

        // {
        // 	ULONG rtPacketIndex = 1;
        // 	CHAR outputString[100] = "";
        // 	sprintf_s(outputString, sizeof(outputString), "DumpByteArray SetRenderPacket rtPackets[%d]", rtPacketIndex);
        // 	DumpByteArray(outputString, (UCHAR*)m_outputRtPacketInfo[deviceIndex].rtPackets[rtPacketIndex], m_outputRtPacketInfo[deviceIndex].rtPacketSize);
        // }
    }

    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - deviceIndex, *currentPacket = %u, %u", deviceIndex, *currentPacket);
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");

    return status;
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::ResetCurrentPacket(
    bool  isInput,
    ULONG deviceIndex
)
{

    NTSTATUS         status = STATUS_SUCCESS;
    RT_PACKET_INFO * rtPacketInfo = nullptr;
    ULONG            numOfDevices = 0;

    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    if (isInput)
    {
        rtPacketInfo = m_inputRtPacketInfo;
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        rtPacketInfo = m_outputRtPacketInfo;
        numOfDevices = m_numOfOutputDevices;
    }
    RETURN_NTSTATUS_IF_TRUE(deviceIndex >= numOfDevices, STATUS_INVALID_PARAMETER);

    InterlockedExchange((PLONG)&rtPacketInfo[deviceIndex].RtPacketCurrentPacket, 0);
    ResetPosition(rtPacketInfo[deviceIndex], true);

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");

    return status;
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::GetCapturePacket(
    ULONG      deviceIndex,
    PULONG     lastCapturePacket,
    PULONGLONG qpcPacketStart
)
{

    NTSTATUS status = STATUS_SUCCESS;

    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    RETURN_NTSTATUS_IF_TRUE(deviceIndex >= m_numOfInputDevices, STATUS_INVALID_PARAMETER);

    ReadCapturePacket(m_inputRtPacketInfo[deviceIndex], *lastCapturePacket, *qpcPacketStart);

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");

    return status;
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::GetPresentationPosition(
    bool       isInput,
    ULONG      deviceIndex,
    PULONGLONG positionInBlocks,
    PULONGLONG qpcPosition
)
{
    NTSTATUS         status = STATUS_SUCCESS;
    RT_PACKET_INFO * rtPacketInfo = nullptr;
    ULONG            numOfDevices;

    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    if (isInput)
    {
        rtPacketInfo = m_inputRtPacketInfo;
        numOfDevices = m_numOfInputDevices;
    }
    else
    {
        rtPacketInfo = m_outputRtPacketInfo;
        numOfDevices = m_numOfOutputDevices;
    }

    RETURN_NTSTATUS_IF_TRUE(deviceIndex >= numOfDevices, STATUS_INVALID_PARAMETER);

    *positionInBlocks = EstimatePosition(isInput, rtPacketInfo[deviceIndex], *qpcPosition);

    TraceEvents(TRACE_LEVEL_VERBOSE, TRACE_DEVICE, " - *qpcPosition, *positionInBlocks, copied blocks = %llu, %llu, %llu", *qpcPosition, *positionInBlocks, rtPacketInfo[deviceIndex].CopiedBlocks);

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Exit");

    return status;
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::AdvancePosition(
    RT_PACKET_INFO & rtPacketInfo,
    ULONG            bytesCopied,
    ULONG            blockAlign,
    ULONG            sampleRate,
    ULONGLONG        firstSampleQpc
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&rtPacketInfo.PositionLock, &oldIrql);
    if ((bytesCopied != 0) && (blockAlign != 0))
    {
        rtPacketInfo.ReferenceBlock = rtPacketInfo.RtPacketPosition / blockAlign;
        rtPacketInfo.ReferenceQpc = (firstSampleQpc != 0ULL) ? firstSampleQpc : KeQueryPerformanceCounter(nullptr).QuadPart;
        rtPacketInfo.SampleRate = sampleRate;
        rtPacketInfo.CopiedBlocks = (rtPacketInfo.RtPacketPosition + bytesCopied) / blockAlign;
    }
    rtPacketInfo.RtPacketPosition += bytesCopied;
    KeReleaseSpinLock(&rtPacketInfo.PositionLock, oldIrql);
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
ULONG RtPacketObject::CompleteCapturePacket(
    RT_PACKET_INFO & rtPacketInfo,
    ULONGLONG        packetStartQpc
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&rtPacketInfo.PositionLock, &oldIrql);
    const ULONG completedPacket = (ULONG)InterlockedIncrement((PLONG)&rtPacketInfo.RtPacketCurrentPacket) - 1;
    rtPacketInfo.LastPacketStartQpcPosition = packetStartQpc;
    KeReleaseSpinLock(&rtPacketInfo.PositionLock, oldIrql);

    return completedPacket;
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::ReadCapturePacket(
    RT_PACKET_INFO & rtPacketInfo,
    ULONG &          lastCapturePacket,
    ULONGLONG &      packetStartQpc
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&rtPacketInfo.PositionLock, &oldIrql);
    lastCapturePacket = rtPacketInfo.RtPacketCurrentPacket - 1;
    packetStartQpc = rtPacketInfo.LastPacketStartQpcPosition;
    KeReleaseSpinLock(&rtPacketInfo.PositionLock, oldIrql);
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
ULONGLONG RtPacketObject::EstimatePosition(
    bool             isInput,
    RT_PACKET_INFO & rtPacketInfo,
    ULONGLONG &      qpcPosition
)
{
    const LONGLONG frequency = m_deviceContext->PerformanceCounterFrequency.QuadPart;
    KIRQL          oldIrql;

    KeAcquireSpinLock(&rtPacketInfo.PositionLock, &oldIrql);

    // Under the lock, so that a later time never gets an earlier position.
    const LONGLONG now = KeQueryPerformanceCounter(nullptr).QuadPart;

    if ((rtPacketInfo.ReferenceQpc != 0ULL) && (frequency != 0LL))
    {
        //
        // Samples to play are copied some time before the device gets them, so the reference is usually in the future there.
        // The position never passes the samples that were copied. Recorded samples are copied after the device sent them.
        //
        const LONGLONG elapsed = max(-frequency, min(frequency, now - (LONGLONG)rtPacketInfo.ReferenceQpc)); // At most 1 s
        const LONGLONG estimate = (LONGLONG)rtPacketInfo.ReferenceBlock + ((elapsed * rtPacketInfo.SampleRate) / frequency);
        const LONGLONG limit = (LONGLONG)rtPacketInfo.CopiedBlocks + (isInput ? (((LONGLONG)rtPacketInfo.SampleRate * c_maximumCaptureLeadMs) / 1000LL) : 0LL);
        const LONGLONG position = min(estimate, limit);

        if (position > (LONGLONG)rtPacketInfo.ReportedBlocks)
        {
            rtPacketInfo.ReportedBlocks = position;
        }
    }

    const ULONGLONG reportedBlocks = rtPacketInfo.ReportedBlocks;
    KeReleaseSpinLock(&rtPacketInfo.PositionLock, oldIrql);

    qpcPosition = now;
    return reportedBlocks;
}

_Use_decl_annotations_
NONPAGED_CODE_SEG
void RtPacketObject::ResetPosition(
    RT_PACKET_INFO & rtPacketInfo,
    bool             isNewStream
)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&rtPacketInfo.PositionLock, &oldIrql);
    rtPacketInfo.ReferenceQpc = 0ULL;
    if (isNewStream)
    {
        rtPacketInfo.RtPacketPosition = 0ULL;
        rtPacketInfo.LastPacketStartQpcPosition = 0ULL;
        rtPacketInfo.ReferenceBlock = 0ULL;
        rtPacketInfo.CopiedBlocks = 0ULL;
        rtPacketInfo.ReportedBlocks = 0ULL;
    }
    KeReleaseSpinLock(&rtPacketInfo.PositionLock, oldIrql);
}

_Use_decl_annotations_
PAGED_CODE_SEG
NTSTATUS
RtPacketObject::AssignDevices(
    ULONG numOfInputDevices,
    ULONG numOfOutputDevices
)
{
    NTSTATUS              status = STATUS_SUCCESS;
    RT_PACKET_INFO *      inputRtPacketInfo = nullptr;
    RT_PACKET_INFO *      outputRtPacketInfo = nullptr;
    WDFMEMORY             inputRtPacketInfoMemory = nullptr;
    WDFMEMORY             outputRtPacketInfoMemory = nullptr;
    WDF_OBJECT_ATTRIBUTES attributes;

    PAGED_CODE();

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DEVICE, "%!FUNC! Entry");

    auto assignDevicesScope = wil::scope_exit([&]() {
        if (inputRtPacketInfoMemory != nullptr)
        {
            WdfObjectDelete(inputRtPacketInfoMemory);
            inputRtPacketInfoMemory = nullptr;
            inputRtPacketInfo = nullptr;
        }

        if (outputRtPacketInfoMemory != nullptr)
        {
            WdfObjectDelete(outputRtPacketInfoMemory);
            outputRtPacketInfoMemory = nullptr;
            outputRtPacketInfo = nullptr;
        }
    });

    if (numOfInputDevices != 0)
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
        attributes.ParentObject = m_deviceContext->Device;

        RETURN_NTSTATUS_IF_FAILED(WdfMemoryCreate(&attributes, NonPagedPoolNx, DRIVER_TAG, sizeof(RT_PACKET_INFO) * numOfInputDevices, &inputRtPacketInfoMemory, (PVOID *)&inputRtPacketInfo));
        RtlZeroMemory(inputRtPacketInfo, sizeof(RT_PACKET_INFO) * numOfInputDevices);
    }

    if (numOfOutputDevices != 0)
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
        attributes.ParentObject = m_deviceContext->Device;

        RETURN_NTSTATUS_IF_FAILED(WdfMemoryCreate(&attributes, NonPagedPoolNx, DRIVER_TAG, sizeof(RT_PACKET_INFO) * numOfOutputDevices, &outputRtPacketInfoMemory, (PVOID *)&outputRtPacketInfo));
        RtlZeroMemory(outputRtPacketInfo, sizeof(RT_PACKET_INFO) * numOfOutputDevices);
    }

    m_inputRtPacketInfo = inputRtPacketInfo;
    m_outputRtPacketInfo = outputRtPacketInfo;

    m_inputRtPacketInfoMemory = inputRtPacketInfoMemory;
    m_outputRtPacketInfoMemory = outputRtPacketInfoMemory;

    inputRtPacketInfo = outputRtPacketInfo = nullptr;
    inputRtPacketInfoMemory = outputRtPacketInfoMemory = nullptr;

    if ((m_numOfInputDevices == 0) && (numOfInputDevices != 0))
    {
        m_numOfInputDevices = numOfInputDevices;
    }

    if ((m_numOfOutputDevices == 0) && (numOfOutputDevices != 0))
    {
        m_numOfOutputDevices = numOfOutputDevices;
    }

    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_DRIVER, "%!FUNC! Exit %!STATUS!", status);

    return status;
}
