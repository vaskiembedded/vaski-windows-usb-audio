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

    USBAsio.h

Abstract:

    TBD

Environment:

    TBD

--*/

#pragma once

#include "asiosys.h"
#include "rpc.h"
#include "rpcndr.h"
#ifndef COM_NO_WINDOWS_H
#include <windows.h>
#include "ole2.h"
#endif
#include <wil/resource.h>

#include "combase.h"
#include "iasiodrv.h"
#include "UAC_User.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <type_traits>

// The IASIO overrides below use the ASIOInt32 type from ASIO SDK 2.3.5.
// If either check fails, put ASIO SDK 2.3.5 or later in src\uac2-asio\asio (see README.md there).
// Older SDKs, such as 2.3.3, don't define ASIOInt32, and their headers use these include guards.
#if defined(__asiosys__) || defined(__ASIO_H)
#error The USB ASIO driver requires Steinberg ASIO SDK 2.3.5 or later.
#endif
static_assert(std::is_same_v<ASIOInt32, std::int32_t>, "The USB ASIO driver requires Steinberg ASIO SDK 2.3.5 or later.");

#ifdef _DEBUG
#define ASIO_THREAD_STATISTICS
#endif

#define ERROR_MESSAGE_LENGTH      128
#define DRIVER_NAME_LENGTH        (32 - 1)
#define CLOCK_SOURCE_NAME_LENGTH  32
#define CHANNEL_INFO_NAME_LENGTH  32
#define SUPPORTED_INPUT_CHANNELS  2
#define SUPPORTED_OUTPUT_CHANNELS 2
#define NOTIFICATION_TIMEOUT      3000

enum
{
    BLOCKFRAMES = UAC_DEFAULT_ASIO_BUFFER_SIZE,
    NUMOFINPUTS = 64,
    NUMOFOUTPUTS = 64
};

class CUSBAsio : public IASIO, public CUnknown
{
  public:
    CUSBAsio(
        _In_ LPUNKNOWN unknown,
        _In_ HRESULT * result
    );

    virtual ~CUSBAsio();

    DECLARE_IUNKNOWN

    // Factory method
    static CUnknown * CreateInstance(
        _In_ LPUNKNOWN unknown,
        _In_ HRESULT * result
    );

    // IUnknown
    virtual HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(
        _In_ REFIID   riid,
        _Out_ void ** object
    );

    // IASIO
    ASIOBool init(
        _In_ void * sysRef
    );
    void getDriverName(
        _Out_writes_z_(32) char * name
    ); // max 32 bytes incl. terminating zero

    ASIOInt32 getDriverVersion();
    void getErrorMessage(
        _Out_writes_bytes_(128) char * errorMessage
    ); // max 128 bytes incl.

    ASIOError start();
    ASIOError stop();

    ASIOError getChannels(
        _Out_ ASIOInt32 * numInputChannels,
        _Out_ ASIOInt32 * numOutpuChannels
    );
    ASIOError getLatencies(
        _Out_ ASIOInt32 * inputLatency,
        _Out_ ASIOInt32 * outputLatency
    );
    ASIOError getBufferSize(
        _Out_ ASIOInt32 * minSize,
        _Out_ ASIOInt32 * maxSize,
        _Out_ ASIOInt32 * rreferredSize,
        _Out_ ASIOInt32 * granularity
    );
    ASIOError canSampleRate(
        _In_ ASIOSampleRate sampleRate
    );
    ASIOError getSampleRate(
        _Out_ ASIOSampleRate * sampleRate
    );
    ASIOError setSampleRate(
        _In_ ASIOSampleRate sampleRate
    );
    ASIOError getClockSources(
        _Out_writes_(*numSources) ASIOClockSource * clocks,
        _Inout_ ASIOInt32 *                         numSources
    );
    ASIOError setClockSource(
        _In_ ASIOInt32 index
    );
    ASIOError getSamplePosition(
        _Out_ ASIOSamples *   samplePosition,
        _Out_ ASIOTimeStamp * timeStamp
    );
    ASIOError getChannelInfo(
        _Inout_ ASIOChannelInfo * info
    );
    ASIOError createBuffers(
        _Inout_updates_(numChannels) ASIOBufferInfo * bufferInfos,
        _In_ ASIOInt32                                numChannels,
        _In_ ASIOInt32                                bufferSize,
        _In_ ASIOCallbacks *                          callbacks
    );
    ASIOError disposeBuffers();
    ASIOError controlPanel();
    ASIOError future(
        _In_ ASIOInt32 selector,
        _Inout_ void * option
    );
    ASIOError outputReady();

  private:
    // What the audio thread shares with the object. The thread keeps it alive, because the host can close the driver while
    // its callback runs: from the callback itself, or when the callback doesn't return in time.
    struct WorkerState
    {
        CUSBAsio *             Self{nullptr};
        std::atomic<bool>      IsAbandoned{false}; // Set while a callback runs. The thread then leaves without using Self.
        ASIOTime               Time{};             // Given to the host
        std::shared_ptr<UCHAR> PlayBuffer;         // The host's callback can still write to them
        std::shared_ptr<UCHAR> RecBuffer;
    };

    // What the thread that passes messages to the host shares with the object. The host can close the driver from inside such
    // a message, or wait there for another thread that does, so no lock is held then and nothing waits for the thread.
    struct MessageState
    {
        wil::critical_section       Lock; // Guards Self and Callbacks
        CUSBAsio *                  Self{nullptr};
        ASIOCallbacks               Callbacks{};
        wil::unique_event_nothrow   Request;
        std::atomic<bool>           IsResetRequired{false};
        std::atomic<bool>           IsSampleRateChanged{false};
        std::atomic<bool>           IsLatencyChanged{false};
        std::atomic<bool>           IsOverloaded{false};
        std::atomic<ASIOSampleRate> NextSampleRate{0.};
        std::atomic<ASIOSampleRate> ReportedSampleRate{0.};
    };

    bool         BufferSwitch(_Inout_ WorkerState & state);
    void         SetCallbacks(_In_opt_ const ASIOCallbacks * callbacks);
    ASIOError    ReleaseBuffers();
    void         RefreshDeviceParameter();
    void         RefreshBlockFrames();
    void         SetErrorMessage(_In_ UINT messageId);
    static ULONG GetBufferCoefficient(_In_ ULONG sampleRate);
    bool         InputOpen();
    bool         ThreadStart();
    void         ThreadStop();
    DWORD        GetBlockPeriodMs() const;
    static ULONG GetSupportedSampleFormats();

    double                        m_samplePosition{0};
    double                        m_sampleRate{UAC_DEFAULT_SAMPLE_RATE};
    ASIOCallbacks                 m_callbacks{}; // A copy, because the structure of the host may not stay
    bool                          m_hasCallbacks{false};
    ASIOTime                      m_asioTime{0};
    ASIOTimeStamp                 m_theSystemTime{0};
    volatile UCHAR *              m_inputBuffers[NUMOFINPUTS * 2]{};
    UCHAR *                       m_outputBuffers[NUMOFOUTPUTS * 2]{};
    DWORD                         m_initialSystemTime{0};
    DWORD                         m_calculatedSystemTime{0};
    ULONGLONG                     m_initialKernelTime{0};
    TCHAR *                       m_desiredPath{nullptr};
    long                          m_inMap[NUMOFINPUTS]{};
    long                          m_outMap[NUMOFOUTPUTS]{};
    long                          m_periodFrames{UAC_DEFAULT_ASIO_BUFFER_SIZE}; // The driver setting, for 44.1 and 48 kHz
    long                          m_blockFrames{UAC_DEFAULT_ASIO_BUFFER_SIZE};  // At the current sample rate
    long                          m_inputLatency{0};
    long                          m_outputLatency{0};
    ULONG                         m_activeInputs{0};
    ULONG                         m_activeOutputs{0};
    long                          m_toggle{0};
    bool                          m_isActive{false};
    bool                          m_isStarted{false};
    bool                          m_isTimeInfoMode{false};
    bool                          m_isTcRead{false};
    TCHAR                         m_errorMessage[ERROR_MESSAGE_LENGTH]{};
    bool                          m_isDropoutDetectionSetting{true};
    bool                          m_isSupportDropoutDetection{false};
    bool                          m_outputReadySeen{false}; // Guarded by m_recBufferCS.
    HANDLE                        m_usbDeviceHandle{INVALID_HANDLE_VALUE};
    UAC_AUDIO_PROPERTY            m_audioProperty{0};
    ASIOIoFormatType              m_requestedSampleFormat{0};
    ULONG                         m_inAvailableChannels{0};
    ULONG                         m_outAvailableChannels{0};
    PUAC_GET_CHANNEL_INFO_CONTEXT m_channelInfo{nullptr};
    PUAC_GET_CLOCK_INFO_CONTEXT   m_clockInfo{nullptr};
    wil::critical_section         m_deviceInfoCS;
    wil::critical_section         m_clientInfoCS;
    wil::critical_section         m_recBufferCS;
    std::shared_ptr<UCHAR>        m_playBufferMemory; // Starts with a KSPROPERTY
    std::shared_ptr<UCHAR>        m_recBufferMemory;
    UCHAR *                       m_driverPlayBuffer{nullptr};
    volatile UCHAR *              m_driverRecBuffer{nullptr};
    LONGLONG                      m_playReadyPosition{0};
    HANDLE                        m_notificationEvent{nullptr};
    HANDLE                        m_outputReadyEvent{nullptr};
    HANDLE                        m_deviceReadyEvent{nullptr};
    HANDLE                        m_stopEvent{nullptr};
    HANDLE                        m_workerThread{nullptr};
    LONG                          m_threadPriority{-2};
    DWORD                         m_workerThreadId{0};
    std::shared_ptr<WorkerState>  m_workerState;
    std::shared_ptr<MessageState> m_messageState;

    static unsigned int __stdcall WorkerThread(
        _In_ void * Param
    );
    static unsigned int __stdcall MessageThread(
        _In_ void * Param
    );

    bool  GetLatency();
    bool  ExecuteControlPanel();
    ULONG CalcInputLatency(
        _In_ ULONG SamplingRate,
        _In_ ULONG PeriodFrames,
        _In_ ULONG ClassicFramesPerIrp,
        _In_ LONG  OutputFrameDelay,
        _In_ LONG  LatencyOffset,
        _In_ ULONG BufferOperationThread,
        _In_ ULONG InBufferOperationOffset,
        _In_ ULONG OutBufferOperationOffset,
        _In_ ULONG PacketsPerMs
    );
    ULONG calcOutputLatency(
        _In_ ULONG SamplingRate,
        _In_ ULONG PeriodFrames,
        _In_ ULONG ClassicFramesPerIrp,
        _In_ LONG  OutputFrameDelay,
        _In_ LONG  LatencyOffset,
        _In_ ULONG BufferOperationThread,
        _In_ ULONG InBufferOperationOffset,
        _In_ ULONG OutBufferOperationOffset,
        _In_ ULONG PacketsPerMs
    );
    LONG m_InstanceIndex;

    bool RequestClockInfoChange();

    bool GetDesiredPath();
    bool ObtainDeviceParameter();
};
