// Copyright (c) Yamaha Corporation.
// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License
// ============================================================================
// This is part of the Microsoft Low-Latency Audio driver project.
// Further information: https://aka.ms/asio
// ============================================================================
// ASIO is a trademark and software of Steinberg Media Technologies GmbH

/*++

Module Name:

    AudioIsochronousEngine.h

Abstract:

    Define a class to manage audio streaming.

Environment:

    Kernel-mode Driver Framework

--*/

#ifndef _AUDIOISOCHRONOUSENGINE_H_
#define _AUDIOISOCHRONOUSENGINE_H_

#include <windef.h>
#include <ks.h>

#include "public.h"
#include "UAC_User.h"
#include "USBAudio.h"

class USBAudioDataFormatManager;
class USBAudioStreamInterfaceGroup;
enum class TraversalDirection;
enum class AudioNodeKind;

#ifdef UAC_TEST_FAULTS
// Faults that can't be caused from outside, for testing how the driver recovers from them.
enum class TestFault
{
    HoldUpCompletion, // For that many ms, 20 at most
    FailStart,
    FailTransfer,
    TransferOverdue,
    StopTimeout, // The first one lets a stop time out, the others say its transfers are still there
    NumOfTestFaults
};
#endif

class AudioIsochronousEngine
{
  public:
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    AudioIsochronousEngine(
        _In_ PDEVICE_CONTEXT                deviceContext,
        _In_ USBAudioStreamInterfaceGroup * usbAudioStreamInterfaceGroup
    );

    virtual __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    ~AudioIsochronousEngine();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    Initialize();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    ActivateAudioInterface(
        _In_ ULONG desiredSampleRate,
        _In_ ULONG desiredFormatType,
        _In_ ULONG desiredFormat,
        _In_ ULONG desiredBytesPerSampleIn,
        _In_ ULONG desiredValidBitsPerSampleIn,
        _In_ ULONG desiredBytesPerSampleOut,
        _In_ ULONG desiredValidBitsPerSampleOut,
        _In_ bool  forceSetSampleRate = false
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS CalculateUsbLatency(
        _Out_ PUAC_USB_LATENCY usbLatency
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    SelectAlternateInterface(
        _In_ IsoDirection direction,
        _In_ UCHAR        interfaceNumber,
        _In_ UCHAR        alternateSetting
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    SetPipeInformation();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StartIsoStream();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StopIsoStream();

    // For a stream that can't continue. Ends it, and starts a new one from a work item.
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void HandleStreamFailure(
        _In_ StreamObject * streamObject
    );

    // Called by the work item.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void RecoverStream();

#ifdef UAC_TEST_FAULTS
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS SetTestFault(
        _In_ ULONG faultAndCount
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    bool TakeTestFault(
        _In_ TestFault fault
    );
#endif

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    SetTerminateStream();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    SetAccessible(
        _In_ bool accessible
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    VOID
    IsoRequestCompletionRoutine(
        _In_ PWDF_REQUEST_COMPLETION_PARAMS completionParams,
        _In_ StreamObject *                 streamObject,
        _In_ TransferObject *               transferObject
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    SetMeasuredSampleRate(
        _In_ bool  isInput,
        _In_ ULONG measuredSampleRate
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void
    SetAsioBufferPeriod(
        _In_ ULONG bufferPeriod
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void
    SetAsioDriverVersion(
        _In_ ULONG asioDriverVersion
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetStreamDevices(
        _In_ bool     isInput,
        _Out_ ULONG & numOfDevices
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetStreamDevicesAdjusted(
        _In_ bool     isInput,
        _Out_ ULONG & numOfDevices
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetStreamChannels(
        _In_ bool     isInput,
        _Out_ UCHAR & numOfChannels
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS GetChannelName(
        _In_ bool         isInput,
        _In_ ULONG        channel,
        _Out_ WDFMEMORY & memory,
        _Out_ PWSTR &     channelName
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS GetChannelName(
        _In_ UCHAR        channelNames,
        _In_ ULONG        channel,
        _Out_ WDFMEMORY & memory,
        _Out_ PWSTR &     channelName
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS GetStereoChannelName(
        _In_ bool         isInput,
        _In_ ULONG        channel,
        _Out_ WDFMEMORY & memory,
        _Out_ PWSTR &     channelName
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS GetStereoChannelName(
        _In_ UCHAR        channelNames,
        _In_ ULONG        channel,
        _Out_ WDFMEMORY & memory,
        _Out_ PWSTR &     channelName
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    USBAudioDataFormatManager *
    GetUSBAudioDataFormatManager(
        _In_ bool isInput
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    GetCurrentDataFormat(
        _In_ bool             isInput,
        _Out_ ACXDATAFORMAT & dataFormat
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    bool
    HasInputIsochronousInterface() const;

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    bool
    HasOutputIsochronousInterface() const;

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    bool
    HasInputAndOutputIsochronousInterfaces() const;

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetStreamChannelInfo(
        _In_ bool      isInput,
        _Out_ UCHAR &  numOfChannels,
        _Out_ USHORT & terminalType,
        _Out_ UCHAR &  terminalID,
        _Out_ UCHAR &  volumeUnitID,
        _Out_ UCHAR &  muteUnitID
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetStreamChannelInfoAdjusted(
        _In_ bool      isInput,
        _Out_ UCHAR &  numOfChannels,
        _Out_ USHORT & terminalType,
        _Out_ UCHAR &  terminalID,
        _Out_ UCHAR &  volumeUnitID,
        _Out_ UCHAR &  muteUnitID
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS GetCurrentTerminalName(
        _In_ bool         isInput,
        _Out_ WDFMEMORY & memory,
        _Out_ PWSTR &     channelName
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForHostPin(
        _In_ UCHAR    unitID,
        _Out_ UCHAR & numOfChannels
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForBridgePin(
        _In_ UCHAR     unitID,
        _Out_ UCHAR &  numOfChannels,
        _Out_ USHORT & terminalType,
        _Out_ UCHAR &  channelNames,
        _Out_ bool &   isEnableConnector,
        _Out_ NS_USBAudio::AUDIO_CHANNEL_CLUSTER_DESCRIPTOR & connectorState
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForVolumeElement(
        _In_ UCHAR    unitID,
        _Out_ UCHAR & numOfChannels,
        _Out_ LONG &  minimum,
        _Out_ LONG &  maximum,
        _Out_ ULONG & steppingDelta
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForMuteElement(
        _In_ UCHAR    unitID,
        _Out_ UCHAR & numOfChannels
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForSuperMixElement(
        _In_ UCHAR    unitID,
        _Out_ UCHAR & numOfInputChannels,
        _Out_ UCHAR & numOfOutputChannels
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForMuxElement(
        _In_ UCHAR    unitID,
        _Out_ UCHAR & numOfChannels,
        _Out_ UCHAR & numOfInputPins
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    _Success_(NT_SUCCESS(return))
    GetInformationForAgcElement(
        _In_ UCHAR    unitID,
        _Out_ UCHAR & numOfChannels
    );

    // Render Circuit
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    AddStaticRender(
        _In_ WDFDEVICE    device,
        _In_ const GUID * componentGuid,
        _In_ ULONG        index
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    AddRenderCircuit(
        _In_ WDFDEVICE device
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    RemoveRenderCircuit(
        _In_ WDFDEVICE device
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    SetRenderCircuit(
        _In_ ACXCIRCUIT renderCircuit
    );

    // Capture Circuit
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    AddStaticCapture(
        _In_ WDFDEVICE    device,
        _In_ const GUID * componentGuid,
        _In_ const GUID * micCustomName,
        _In_ ULONG        index
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    AddCaptureCircuit(
        _In_ WDFDEVICE device
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    RemoveCaptureCircuit(
        _In_ WDFDEVICE device
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    SetCaptureCircuit(
        _In_ ACXCIRCUIT captureCircuit
    );

    // Circuit Commoon
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    VolumeChangeLevelNotification(
        _In_ UCHAR entityID
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    MuteChangeStateNotification(
        _In_ UCHAR entityID
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    ConnectorChangeStateNotification(
        _In_ UCHAR entityID
    );

    // Power management
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    D0Entry();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    D0Exit(
        _In_ bool willResume
    );

    // Stream
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamPrepareHardware(
        _In_ bool            isInput,
        _In_ ULONG           deviceIndex,
        _In_ CStreamEngine * streamEngine
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamReleaseHardware(
        _In_ bool            isInput,
        _In_ ULONG           deviceIndex,
        _In_ CStreamEngine * streamEngine
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamSetDataFormat(
        _In_ bool          isInput,
        _In_ ULONG         deviceIndex,
        _In_ ACXDATAFORMAT dataFormat,
        _In_opt_ HANDLE    exclusiveProcessId
    );

    // Called when a stream's buffers are allocated. An exclusive mode application allocates them from its own
    // process, while the streams of ordinary audio are created and allocated by the processes of Windows audio.
    // exclusiveProcessId receives nullptr for ordinary audio.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamAcquireAccess(
        _In_ bool      isInput,
        _In_ HANDLE    creatorProcessId,
        _Out_ HANDLE & exclusiveProcessId
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void
    StreamReleaseAccess(
        _In_ bool         isInput,
        _Inout_ HANDLE & exclusiveProcessId
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamSetRtPackets(
        _In_ bool                                                               isInput,
        _In_ ULONG                                                              deviceIndex,
        _Inout_updates_(packetsCount) _Inout_updates_bytes_(packetSize) PVOID * packets,
        _In_ ULONG                                                              packetsCount,
        _In_ ULONG                                                              packetSize,
        _In_ ULONG                                                              channel,
        _In_ ULONG                                                              numOfChannelsPerDevice
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void StreamUnsetRtPackets(
        _In_ bool    isInput,
        _In_ ULONG   deviceIndex,
        _In_ PVOID * packets
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamRun(
        _In_ bool          isInput,
        _In_ ULONG         deviceIndex,
        _In_ ACXDATAFORMAT dataFormat,
        _In_opt_ HANDLE    exclusiveProcessId
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamPause(
        _In_ bool  isInput,
        _In_ ULONG deviceIndex
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamGetCurrentPacket(
        _In_ bool    isInput,
        _In_ ULONG   deviceIndex,
        _Out_ PULONG currentPacket
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamResetCurrentPacket(
        _In_ bool  isInput,
        _In_ ULONG deviceIndex
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamResetInternal(
        _In_ bool  isInput,
        _In_ ULONG deviceIndex
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamGetCapturePacket(
        _In_ ULONG       deviceIndex,
        _Out_ PULONG     lastCapturePacket,
        _Out_ PULONGLONG qpcPacketStart
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    StreamGetPresentationPosition(
        _In_ bool        isInput,
        _In_ ULONG       deviceIndex,
        _Out_ PULONGLONG positionInBlocks,
        _Out_ PULONGLONG qpcPosition
    );

    // ASIO user-mode communication
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    bool HasAsioOwnership();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetAudioProperty(
        _Out_ UAC_AUDIO_PROPERTY & audioProperty
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetChannelInfo(
        _Inout_ PUAC_GET_CHANNEL_INFO_CONTEXT channelInfo,
        _In_ ULONG                            contextSize,
        _Out_ ULONG &                         minValueSize
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetClockInfo(
        _Inout_ PUAC_GET_CLOCK_INFO_CONTEXT clockInfo,
        _In_ ULONG                          contextSize,
        _Out_ ULONG &                       minValueSize
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetClockSource(
        _In_ PUAC_SET_CLOCK_SOURCE_CONTEXT clockSource,
        _In_ ULONG                         contextSize,
        _Out_ ULONG &                      minValueSize
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetSampleFormat(
        _In_ UACSampleFormat sampleFormat
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    ChangeSampleRate(
        _In_ ULONG desiredSampleRate
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetDefaultSampleRate(
        _In_ ULONG sampleRate
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    CloseStreamingInterfaces();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void
    GetSharingState(
        _Out_ UAC_SHARING_STATE & sharingState
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetTimingStatistics(
        _Out_ UAC_TIMING_STATISTICS & timingStatistics
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetAsioOwnership(
        _In_ WDFFILEOBJECT fileObject
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    StartAsioStream(
        _In_ WDFFILEOBJECT fileObject
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    StopAsioStream(
        _In_ WDFFILEOBJECT fileObject
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetAsioBuffer(
        _In_ WDFFILEOBJECT fileObject,
        _In_ bool          is32bitProcess,
        _In_ ULONG         recBufferLength,
        _Inout_ PBYTE      recBuffer,
        _In_ ULONG         recBufferOffset,
        _In_ ULONG         playBufferLength,
        _In_ PBYTE         playBuffer,
        _In_ ULONG         playBufferOffset
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    UnsetAsioBuffer(
        _In_ WDFFILEOBJECT fileObject
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    ReleaseAsioOwnership(
        _In_ WDFFILEOBJECT fileObject
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetBufferPeriod(
        _Out_ ULONG & bufferPeriod
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetBufferPeriod(
        _In_ ULONG bufferPeriod
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetSafeMode(
        _Out_ ULONG & safeMode
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetSafeMode(
        _In_ ULONG safeMode
    );

    // For measurements: replaces the output reserve of Safe Mode, in 1/8 ms, until the driver is unloaded.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetOutputReserve(
        _In_ ULONG outputReserve
    );

    // For measurements: replaces the start-up fill, in samples at 48 kHz, until the driver is unloaded.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetStartupFill(
        _In_ ULONG startupFill
    );

    // The number of extra samples to send once after the output starts, at the current sample rate. A device's feedback can
    // take seconds to follow its real clock. Until then the output is a little too slow for a fast clock, and without this
    // reserve the device's own buffer can run empty, which is heard as a click.
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    ULONG
    GetStartupFillSamples() const;

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetInputLatency(
        _Out_ LONG & inputLatency
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetOutputLatency(
        _Out_ LONG & outputLatency
    );

    // Returns the time between the device and the packets of Windows, in units of 100 ns.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    ULONG GetStreamDelay(
        _In_ bool isInput
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    SetAsioDevice(
        _In_ const WDFSTRING asioDeviceString
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS
    GetAsioDevice(
        _Inout_ WDFSTRING & asioDeviceString
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    FileCleanup(
        _In_ WDFFILEOBJECT fileObject
    );

    //
    // The mixing thread takes no wait locks, so a thread that is preempted while it opens or closes a stream can't hold up
    // the audio. Between BeginMixingPass and EndMixingPass it uses the ASIO buffer object, the stream engines and the RT
    // packets that are published at that time. To take one of these back, unpublish it (set its pointer to null), then call
    // WaitForMixingPass. After that the mixing thread no longer uses it, and it can be changed or freed.
    //
    // The wait locks below only serialize the threads that publish and unpublish.
    //
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    BeginMixingPass();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    EndMixingPass();

    // Must not be called by the mixing thread.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void
    WaitForMixingPass();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    AcquireAsioWaitLock();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    ReleaseAsioWaitLock();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    AcquireStreamWaitLock();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    ReleaseStreamWaitLock();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    AcquireStreamEngineWaitLock();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void
    ReleaseStreamEngineWaitLock();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const AUDIO_STREAM_PROPERTY_SET & GetAudioStreamPropertySet();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const SELECTED_INTERFACE_AND_PIPE & GetInputInterfaceAndPipe();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const SELECTED_INTERFACE_AND_PIPE & GetOutputInterfaceAndPipe();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const SELECTED_INTERFACE_AND_PIPE & GetFeedbackInterfaceAndPipe();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const UAC_USB_LATENCY & GetUsbLatency();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    ContiguousMemory * GetContiguousMemory() const noexcept;

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    AsioBufferObject * GetAsioBufferObject() const noexcept; // See GetRenderStreamEngine

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    RtPacketObject * GetRtPacketObject() const noexcept;

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    StreamObject * GetStreamObject() const noexcept;

    // Only for the mixing thread. The result is valid until the end of the mixing pass, and can change to null meanwhile.
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    CStreamEngine * GetRenderStreamEngine(
        _In_range_(0, m_numOfOutputDevices - 1) ULONG deviceIndex
    ) const noexcept;

    // Only for the mixing thread. The result is valid until the end of the mixing pass, and can change to null meanwhile.
    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    CStreamEngine * GetCaptureStreamEngine(
        _In_range_(0, m_numOfInputDevices - 1) ULONG deviceIndex
    ) const noexcept;

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const ULONG GetNumOfInputDevices();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    const ULONG GetNumOfOutputDevices();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS WalkNextUnit(
        _In_ bool                    isInput,
        _Inout_updates_(4) ULONGLONG pendingUnitMap[4],
        _Out_ AudioNodeKind &        audioNodeKind,
        _Inout_ UCHAR &              unitID,
        _Inout_ UCHAR &              nextUnitID,
        _Inout_ TraversalDirection & traversalDirection,
        _Inout_ bool &               hasMoreData
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    LONG AddRef();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    LONG Release();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void CleanupBeforeDestroy();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void ReportInternalParameters();

    static __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    AudioIsochronousEngine * Create(
        _In_ PDEVICE_CONTEXT                deviceContext,
        _In_ USBAudioStreamInterfaceGroup * usbAudioStreamInterfaceGroup
    );

  protected:
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS IsCurrentDataFormatLocked(
        _In_ bool          isInput,
        _In_ ACXDATAFORMAT dataFormat,
        _Out_ bool &       isMatched,
        _Out_ ULONG &      formatType,
        _Out_ ULONG &      format,
        _Out_ ULONG &      desiredBytesPerSampleIn,
        _Out_ ULONG &      desiredValidBitsPerSampleIn,
        _Out_ ULONG &      desiredBytesPerSampleOut,
        _Out_ ULONG &      desiredValidBitsPerSampleOut
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void BuildChannelMap();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS StartTransfer(
        _In_ StreamObject * streamObject,
        _In_ ULONG          index,
        _In_ IsoDirection   direction
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    NTSTATUS InitializeIsoUrbIn(
        _In_ StreamObject *   streamObject,
        _In_ TransferObject * transferObject,
        _In_ ULONG            numPackets
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    NTSTATUS InitializeIsoUrbOut(
        _In_ StreamObject *   streamObject,
        _In_ TransferObject * transferObject,
        _In_ ULONG            numPackets
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    NTSTATUS InitializeIsoUrbFeedback(
        _In_ StreamObject *   streamObject,
        _In_ TransferObject * transferObject,
        _In_ ULONG            numPackets
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    NTSTATUS ProcessTransferIn(
        _In_ StreamObject *   streamObject,
        _In_ TransferObject * transferObject
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    NTSTATUS ProcessTransferOut(
        _In_ StreamObject *   streamObject,
        _In_ TransferObject * transferObject
    );

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    NTSTATUS ProcessTransferFeedback(
        _In_ StreamObject *   streamObject,
        _In_ TransferObject * transferObject
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    AbortPipes(
        _In_ IsoDirection direction
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    InitializePipeContextForSuperSpeedDevice(
        _In_ WDFUSBINTERFACE interface,
        _In_ UCHAR           selectedAlternateSetting,
        _In_ WDFUSBPIPE      pipe
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    InitializePipeContextForSuperSpeedIsochPipe(
        _In_ UCHAR      interfaceNumber,
        _In_ UCHAR      selectedAlternateSetting,
        _In_ WDFUSBPIPE pipe
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    InitializePipeContextForHighSpeedDevice(
        _In_ WDFUSBPIPE pipe
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS
    InitializePipeContextForFullSpeedDevice(
        _In_ WDFUSBPIPE pipe
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    PUSB_ENDPOINT_DESCRIPTOR
    GetEndpointDescriptorForEndpointAddress(
        _In_ UCHAR                                            interfaceNumber,
        _In_ UCHAR                                            selectedAlternateSetting,
        _In_ UCHAR                                            endpointAddress,
        _Out_ PUSB_SUPERSPEED_ENDPOINT_COMPANION_DESCRIPTOR * endpointCompanionDescriptor
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Requires_lock_held_(m_streamWaitLock)
    NTSTATUS ReleaseAsioResources();

    // True if an exclusive mode or ASIO application owns the device and the caller isn't that owner.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Requires_lock_held_(m_streamWaitLock)
    bool IsOwnedByAnother(
        _In_opt_ HANDLE exclusiveProcessId
    );

    // Pauses ordinary audio and remembers the device format it uses.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Requires_lock_held_(m_streamWaitLock)
    void BeginDeviceOwnership();

    // Restores the format of ordinary audio and resumes it.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Requires_lock_held_(m_streamWaitLock)
    void EndDeviceOwnership();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Requires_lock_held_(m_streamWaitLock)
    _Success_(NT_SUCCESS(return))
    NTSTATUS ActivateAudioInterfaceWithStreamStopped(
        _In_ ULONG desiredSampleRate,
        _In_ ULONG desiredFormatType,
        _In_ ULONG desiredFormat,
        _In_ ULONG desiredBytesPerSampleIn,
        _In_ ULONG desiredValidBitsPerSampleIn,
        _In_ ULONG desiredBytesPerSampleOut,
        _In_ ULONG desiredValidBitsPerSampleOut
    );
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS NotifyAllPinsDataFormatChange(
        _In_ bool          isInput,
        _In_ ACXDATAFORMAT dataFormatBeforeChange,
        _In_ ACXDATAFORMAT dataFormatAfterChange
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    bool IsValidInternalParameters(
        _In_ const INTERNAL_PARAMETERS & internalParameters
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS ChangeBuffering(
        _In_opt_ const ULONG * newBufferPeriod,
        _In_opt_ const ULONG * newSafeMode,
        _In_opt_ const ULONG * newOutputReserve
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS UpdateFramesPerIrp(
        _In_ ULONG bufferPeriod
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS UpdateBufferOperationOffset(
        _In_ ULONG bufferPeriod
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS LoadInternalParametersFromDeviceRegistry();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS SaveInternalParametersToDeviceRegistry();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS SaveAsioDeviceToRegistry(
        _In_ const WDFSTRING asioDeviceString
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS LoadAsioDeviceFromRegistry(
        _Inout_ WDFSTRING & asioDeviceString
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS SaveSampleRateToRegistry(
        _In_ WDFDEVICE device,
        _In_ ULONG     sampleRate
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS LoadSampleRateFromRegistry(
        _In_ WDFDEVICE device,
        _Out_ ULONG &  sampleRate
    );

    // Windows keeps the settings of a device per USB port. The driver keeps a copy of those that the user changed last, for
    // each device model, so that they also apply when the device is connected to a port where it hasn't been before.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS OpenSharedSettingsKey(
        _Out_ WDFKEY & sharedKey
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS SaveSharedSetting(
        _In_ PCWSTR name,
        _In_ ULONG  value
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS LoadSharedSetting(
        _In_ PCWSTR   name,
        _Out_ ULONG & value
    );

    // Makes the setting of this port the shared one if there is none yet.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void InitializeSharedSetting(
        _In_ PCWSTR name,
        _In_ ULONG  value
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    static bool IsSupportedBufferPeriod(
        _In_ ULONG bufferPeriod
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS OpenSubRegistryKey(
        _In_ WDFKEY    registryKey,
        _Out_ WDFKEY & subRegistryKey
    );

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    _Success_(NT_SUCCESS(return))
    NTSTATUS MakeRegistoryIndexKey(
        _In_ ULONG              index,
        _Out_ UNICODE_STRING *  keyName,
        _Out_writes_(4) WCHAR * stringBuffer
    );

    typedef struct _DEVICE_FORMAT
    {
        ULONG           SampleRate;
        UACSampleFormat SampleFormat;
        ULONG           InputBytesPerSample;
        ULONG           InputValidBitsPerSample;
        ULONG           OutputBytesPerSample;
        ULONG           OutputValidBitsPerSample;
    } DEVICE_FORMAT;

    // The following need the stream wait lock.

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    bool IsIsoStreamRunning();

    // Starts the stream for a new client, unless it runs already. The clients there were may have lost their stream.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    NTSTATUS EnsureIsoStream();

    // Starts the stream again for the clients that were using it, after it was stopped for a change. Keeps trying if that fails.
    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void RestartIsoStream();

    __drv_maxIRQL(PASSIVE_LEVEL)
    PAGED_CODE_SEG
    void RequestAsioReset();

    __drv_maxIRQL(DISPATCH_LEVEL)
    NONPAGED_CODE_SEG
    void RequestStreamRecovery();

    static constexpr ULONG c_maxStreamRecoveries = 5; // Without the stream running well in between
    static constexpr LONG  c_streamRecoveryDelayMs = 200;

    PDEVICE_CONTEXT                m_deviceContext{nullptr};
    USBAudioStreamInterfaceGroup * m_usbAudioStreamInterfaceGroup{nullptr};
    AsioBufferObject *             m_asioBufferObject{nullptr};
    ContiguousMemory *             m_contiguousMemory{nullptr};
    RtPacketObject *               m_rtPacketObject{nullptr};
    StreamObject *                 m_streamObject{nullptr};
    StreamObject *                 m_stuckStreamObject{nullptr}; // Its transfers didn't end, and may still use the transfer buffers
    WDFWORKITEM                    m_streamRecoveryWorkItem{nullptr};
    volatile LONG                  m_streamRecoveryQueued{FALSE};
    ULONG                          m_streamRecoveriesLeft{c_maxStreamRecoveries};
    bool                           m_resetAsioOnResume{false};
    PVOID                          m_pagedCodeLock{nullptr};
#ifdef UAC_TEST_FAULTS
    volatile LONG                  m_testFaults[static_cast<ULONG>(TestFault::NumOfTestFaults)]{};
#endif
    AUDIO_STREAM_PROPERTY_SET      m_audioStreamPropertySet{};
    SELECTED_INTERFACE_AND_PIPE    m_inputInterfaceAndPipe{};
    SELECTED_INTERFACE_AND_PIPE    m_outputInterfaceAndPipe{};
    SELECTED_INTERFACE_AND_PIPE    m_feedbackInterfaceAndPipe{};
    NTSTATUS                       m_lastActivationStatus{STATUS_UNSUCCESSFUL};
    UAC_USB_LATENCY                m_usbLatency{};
    CStreamEngine **               m_renderStreamEngine{nullptr};
    CStreamEngine **               m_captureStreamEngine{nullptr};
    WDFMEMORY                      m_renderStreamEngineMemory{};
    WDFMEMORY                      m_captureStreamEngineMemory{};
    ULONG                          m_numOfInputDevices{0};
    ULONG                          m_numOfOutputDevices{0};
    volatile LONG                  m_mixingPass{0}; // Odd during a mixing pass
    WDFWAITLOCK                    m_asioWaitLock{nullptr};
    WDFWAITLOCK                    m_streamWaitLock{nullptr};
    WDFWAITLOCK                    m_streamEngineWaitLock{nullptr};
    WDFFILEOBJECT                  m_asioOwner{};
    HANDLE                         m_asioProcessId{nullptr};
    HANDLE                         m_exclusiveProcessId{nullptr};
    ULONG                          m_exclusiveInputStreams{0};
    ULONG                          m_exclusiveOutputStreams{0};
    bool                           m_exclusiveInputFormatSet{false}; // One of the owner's streams has set the format
    bool                           m_exclusiveOutputFormatSet{false};
    ULONG                          m_outputReserveOverride{MAXULONG}; // See SetOutputReserve
    volatile ULONG                 m_startupFillOverride{MAXULONG};   // See SetStartupFill
    ULONG                          m_defaultSampleRate{UAC_DEFAULT_SAMPLE_RATE};
    DEVICE_FORMAT                  m_ordinaryFormat{}; // Valid while the device has an owner
    WDFFILEOBJECT                  m_resetRequestOwner{};
    LONG                           m_startCounterAsio{0};
    LONG                           m_startCounterWdmAudio{0};
    LONG                           m_startCounterIsoStream{0};
    LONG                           m_referenceCounter{0};
    WCHAR                          m_inputAsioChannelName[UAC_MAX_ASIO_CHANNEL][UAC_MAX_CHANNEL_NAME_LENGTH]{};
    WCHAR                          m_outputAsioChannelName[UAC_MAX_ASIO_CHANNEL][UAC_MAX_CHANNEL_NAME_LENGTH]{};
    ACXCIRCUIT                     m_renderCircuit{nullptr};
    ACXCIRCUIT                     m_captureCircuit{nullptr};
};

// Marks the enclosing scope as a mixing pass. See AudioIsochronousEngine::BeginMixingPass.
class MixingPass
{
  public:
    explicit MixingPass(AudioIsochronousEngine * audioIsochronousEngine)
        : m_audioIsochronousEngine(audioIsochronousEngine)
    {
        m_audioIsochronousEngine->BeginMixingPass();
    }

    ~MixingPass()
    {
        m_audioIsochronousEngine->EndMixingPass();
    }

    MixingPass(const MixingPass &) = delete;
    MixingPass & operator=(const MixingPass &) = delete;

  private:
    AudioIsochronousEngine * const m_audioIsochronousEngine;
};

#endif
