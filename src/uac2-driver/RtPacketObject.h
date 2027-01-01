// Copyright (c) Yamaha Corporation.
// Licensed under the MIT License
// ============================================================================
// This is part of the Microsoft Low-Latency Audio driver project.
// Further information: https://aka.ms/asio
// ============================================================================

/*++

Module Name:

    RtPacketObject.h

Abstract:

    Define a class to handle RtPacket processing.

Environment:

    Kernel-mode Driver Framework

--*/

#ifndef _RTPACKETOBJECT_H_
#define _RTPACKETOBJECT_H_

#include <acx.h>

class ContiguousMemory;
class TransferObject;
class AudioIsochronousEngine;

class RtPacketObject
{
  public:
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    RtPacketObject(
        _In_ PDEVICE_CONTEXT          deviceContext,
        _In_ AudioIsochronousEngine * audioIsochronousEngine
    );

    virtual __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    ~RtPacketObject();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    SetDataFormat(
        _In_ bool          isInput,
        _In_ ACXDATAFORMAT DataFormat
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    NONPAGED_CODE_SEG
    void ResetInternal(
        _In_ bool  isInput,
        _In_ ULONG deviceIndex
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    NONPAGED_CODE_SEG
    void ResetInternal(
        _In_ bool isInput
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void Pause(
        _In_ bool pauseInput,
        _In_ bool pauseOutput
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    NONPAGED_CODE_SEG
    void Resume(
        _In_ bool  isInput,
        _In_ ULONG deviceIndex
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void FeedOutputWriteBytes(
        _In_ ULONG ulByteCount
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    SetRtPackets(
        _In_ bool                                                                   isInput,
        _In_ ULONG                                                                  deviceIndex,
        _Inout_updates_(rtPacketsCount) _Inout_updates_bytes_(rtPacketSize) PVOID * rtPackets,
        _In_ ULONG                                                                  rtPacketsCount,
        _In_ ULONG                                                                  rtPacketSize,
        _In_ ULONG                                                                  channel,
        _In_ ULONG                                                                  numOfChannelsPerDevice
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void UnsetRtPackets(
        _In_ bool    Input,
        _In_ ULONG   deviceIndex,
        _In_ PVOID * rtPackets
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    CopyFromRtPacketToOutputData(
        _In_ CStreamEngine *                 streamEngine,
        _In_ ULONG                           deviceIndex,
        _Inout_updates_bytes_(length) PUCHAR buffer,
        _In_ ULONG                           length,
        _In_ ULONG                           totalProcessedBytesSoFar,
        _In_ TransferObject *                transferObject,
        _In_ ULONGLONG                       firstSampleQpc,
        _In_ ULONG                           usbBytesPerSample,
        _In_ ULONG                           usbValidBitsPerSample,
        _In_ ULONG                           usbChannels
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    CopyToRtPacketFromInputData(
        _In_ CStreamEngine *            streamEngine,
        _In_ ULONG                      deviceIndex,
        _In_reads_bytes_(length) PUCHAR buffer,
        _In_ ULONG                      length,
        _In_ ULONG                      totalProcessedBytesSoFar,
        _In_ TransferObject *           transferObject,
        _In_ ULONGLONG                  firstSampleQpc,
        _In_ ULONG                      usbBytesPerSample,
        _In_ ULONG                      usbValidBitsPerSample,
        _In_ ULONG                      usbChannels
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetCurrentPacket(
        _In_ bool    isInput,
        _In_ ULONG   deviceIndex,
        _Out_ PULONG currentPacket
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    ResetCurrentPacket(
        _In_ bool  isInput,
        _In_ ULONG deviceIndex
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetCapturePacket(
        _In_ ULONG       deviceIndex,
        _Out_ PULONG     lastCapturePacket,
        _Out_ PULONGLONG qpcPacketStart
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetPresentationPosition(
        _In_ bool        isInput,
        _In_ ULONG       deviceIndex,
        _Out_ PULONGLONG positionInBlocks,
        _Out_ PULONGLONG qpcPosition
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    AssignDevices(
        _In_ ULONG numOfInputDevices,
        _In_ ULONG numOfOutputDevices
    );

    static __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    RtPacketObject * Create(
        _In_ PDEVICE_CONTEXT          deviceContext,
        _In_ AudioIsochronousEngine * audioIsochronousEngine
    );

  private:
    typedef struct _RT_PACKET_INFO
    {
        PVOID *   RtPackets{nullptr}; // This is retained regardless of Run/Stop. The mixing thread uses the slot only while this is set.
        ULONG     RtPacketsCount{0};  // This is retained regardless of Run/Stop.
        ULONG     RtPacketSize{0};    // This is retained regardless of Run/Stop.
        ULONGLONG RtPacketPosition{0ULL};
        ULONGLONG RtPacketEstimatedPosition{0ULL};
        ULONG     RtPacketCurrentPacket{0};
        ULONGLONG LastPacketStartQpcPosition{0ULL}; // When the first sample of the last complete packet was recorded. Capture only.
        ULONG     UsbChannel{0}; // stereo 2nd stream will be 2
        ULONG     Channels{0};   // Number of channels in Acx Audio
        volatile LONG Pause{FALSE};

        // The block that the last copy started with, and the time at which the device plays or records it. The position at any
        // other time follows from these two and the sample rate.
        KSPIN_LOCK PositionLock{};
        ULONGLONG  ReferenceBlock{0ULL};
        ULONGLONG  ReferenceQpc{0ULL}; // 0 until the first copy after a start
        ULONG      SampleRate{0};
        ULONGLONG  CopiedBlocks{0ULL};
        ULONGLONG  ReportedBlocks{0ULL}; // The position must not go back.
    } RT_PACKET_INFO;

    // A capture position can be ahead of what was copied, by the time between two copies. It stops this far ahead.
    static constexpr ULONG c_maximumCaptureLeadMs = 20;

    // Moves the packet position past the bytes just copied. firstSampleQpc is when the device plays or records the first of them.
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void AdvancePosition(
        _Inout_ RT_PACKET_INFO & rtPacketInfo,
        _In_ ULONG               bytesCopied,
        _In_ ULONG               blockAlign,
        _In_ ULONG               sampleRate,
        _In_ ULONGLONG           firstSampleQpc
    );

    // Counts a packet that has been filled, and returns its index.
    static __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    ULONG CompleteCapturePacket(
        _Inout_ RT_PACKET_INFO & rtPacketInfo,
        _In_ ULONGLONG           packetStartQpc
    );

    static __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void ReadCapturePacket(
        _Inout_ RT_PACKET_INFO & rtPacketInfo,
        _Out_ ULONG &            lastCapturePacket,
        _Out_ ULONGLONG &        packetStartQpc
    );

    // Returns the position now, and the time that counts as now.
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    ULONGLONG EstimatePosition(
        _In_ bool                isInput,
        _Inout_ RT_PACKET_INFO & rtPacketInfo,
        _Out_ ULONGLONG &        qpcPosition
    );

    // Forgets when the last samples were played or recorded. isNewStream also moves the position back to the start.
    static __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void ResetPosition(
        _Inout_ RT_PACKET_INFO & rtPacketInfo,
        _In_ bool                isNewStream
    );

    const PDEVICE_CONTEXT    m_deviceContext;
    AudioIsochronousEngine * m_audioIsochronousEngine{nullptr};
    RT_PACKET_INFO *         m_inputRtPacketInfo{nullptr};
    RT_PACKET_INFO *         m_outputRtPacketInfo{nullptr};
    ULONG                    m_numOfInputDevices{0};
    ULONG                    m_numOfOutputDevices{0};
    WDFMEMORY                m_inputRtPacketInfoMemory{nullptr};
    WDFMEMORY                m_outputRtPacketInfoMemory{nullptr};

    PWAVEFORMATEX m_inputWaveFormat{nullptr};  // The origin of WAVEFORMATEX used by Acx Audio
    PWAVEFORMATEX m_outputWaveFormat{nullptr}; // The origin of WAVEFORMATEX used by Acx Audio
    ULONG         m_inputBytesPerSample{0};    // The number of bytes per sample per channel in Acx Audio. 3 for samples packed in 24bit.
    ULONG         m_outputBytesPerSample{0};   // The number of bytes per sample per channel in Acx Audio. 3 for samples packed in 24bit.
    ULONG         m_inputPaddingBytes{0};
    ULONG         m_outputPaddingBytes{0};
    DWORD         m_inputAvgBytesPerSec{0};
    DWORD         m_outputAvgBytesPerSec{0};

    WDFWAITLOCK m_rtPacketLock{nullptr}; // Serializes the threads that set the packets. The mixing thread does not take it.
};

#endif
