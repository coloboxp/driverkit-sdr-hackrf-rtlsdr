#include "RTLSDRUSBDriver.h"

#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IOLib.h>
#include <DriverKit/IOMemoryDescriptor.h>
#include <DriverKit/IOMemoryMap.h>
#include <DriverKit/IOUserClient.h>
#include <USBDriverKit/AppleUSBDefinitions.h>
#include <USBDriverKit/IOUSBHostInterface.h>
#include <USBDriverKit/IOUSBHostPipe.h>
#include <USBDriverKit/USBDriverKitDefs.h>
#include <os/log.h>

#include <stdatomic.h>
#include <string.h>

extern "C" {
#include "librtlsdr_driverkit/driver_contract.h"
#include "librtlsdr_driverkit/protocol_helpers.h"
#include "librtlsdr_driverkit/ring_buffer.h"
}

#define Log(fmt, ...) os_log(OS_LOG_DEFAULT, "RTLSDRUSBDriver - " fmt "\n", ##__VA_ARGS__)

static constexpr uint32_t kRTLSDRRingCapacityBytes = 8u * 1024u * 1024u;
static constexpr uint32_t kRTLSDRControlTimeoutMs = 1000u;
static constexpr uint32_t kRTLSDRStatsScalarCount = 3u;
static constexpr uint8_t kR82xxRegShadowStart = 5u;
static constexpr uint8_t kR82xxRegCount = 30u;
static constexpr uint8_t kR82xxCheckReg = 0x00u;
static constexpr uint8_t kR82xxCheckVal = 0x69u;
static constexpr uint8_t kR82xxI2CAddrR820T = 0x34u;
static constexpr uint8_t kR82xxI2CAddrR828D = 0x74u;
static constexpr uint8_t kR82xxMaxI2CMessageLen = 8u;
static constexpr uint32_t kR82xxIFFreqHz = 3570000u;

typedef enum RTLR82xxTunerType {
    kR82xxTunerUnknown = 0,
    kR82xxTunerR820T = 1,
    kR82xxTunerR828D = 2,
} RTLR82xxTunerType;

typedef enum R82xxXtalCap {
    kR82xxXtalLow30p = 0,
    kR82xxXtalLow20p = 1,
    kR82xxXtalLow10p = 2,
    kR82xxXtalLow0p = 3,
    kR82xxXtalHigh0p = 4,
} R82xxXtalCap;

typedef struct R82xxFreqRange {
    uint32_t startMHz;
    uint8_t openDrain;
    uint8_t rfMuxPoly;
    uint8_t tfBand;
    uint8_t xtalCap20p;
    uint8_t xtalCap10p;
    uint8_t xtalCap0p;
} R82xxFreqRange;

typedef struct TransferActionContext {
    uint32_t transferIndex;
} TransferActionContext;

typedef struct RTLSDRUSBDriver_IVars {
    IOUSBHostInterface* interface = nullptr;
    bool interfaceOpen = false;

    IOUSBHostPipe* rxPipe = nullptr; /* Endpoint 0x81 */

    IOBufferMemoryDescriptor* rxRingMemory = nullptr;
    IOMemoryMap* rxRingMap = nullptr;
    uint8_t* rxRingBytes = nullptr;

    IOBufferMemoryDescriptor* rxTransferBuffer[RTLSDRDK_TRANSFER_COUNT] = {};
    IOMemoryMap* rxTransferMap[RTLSDRDK_TRANSFER_COUNT] = {};
    uint8_t* rxTransferBytes[RTLSDRDK_TRANSFER_COUNT] = {};
    OSAction* rxTransferAction[RTLSDRDK_TRANSFER_COUNT] = {};

    bool opened = false;
    bool rxRunning = false;
    uint32_t centerFreqHz = 0u;
    uint32_t requestedSampleRateHz = 0u;
    uint32_t sampleRateHz = 0u;
    uint32_t tunerGainMode = 0u;
    uint32_t tunerGainTenthDb = 0u;

    RTLR82xxTunerType tunerType = kR82xxTunerUnknown;
    uint8_t tunerI2CAddress = 0u;
    bool tunerInitialized = false;
    bool tunerHasPllLock = false;
    uint8_t tunerInputSelect = 0xffu;
    R82xxXtalCap tunerXtalCap = kR82xxXtalHigh0p;
    uint32_t tunerIFFreqHz = kR82xxIFFreqHz;
    uint8_t tunerShadowRegs[kR82xxRegCount] = {};
    uint8_t tunerI2CBuffer[kR82xxRegCount + 1u] = {};

    uint64_t rxBytesWritten = 0u;
} RTLSDRUSBDriver_IVars;

typedef enum ExternalMethodType {
    kMethodOpen = RTLSDRDK_METHOD_OPEN,
    kMethodClose = RTLSDRDK_METHOD_CLOSE,
    kMethodSetCenterFreq = RTLSDRDK_METHOD_SET_CENTER_FREQ,
    kMethodSetSampleRate = RTLSDRDK_METHOD_SET_SAMPLE_RATE,
    kMethodSetTunerGainMode = RTLSDRDK_METHOD_SET_TUNER_GAIN_MODE,
    kMethodSetTunerGain = RTLSDRDK_METHOD_SET_TUNER_GAIN,
    kMethodResetBuffer = RTLSDRDK_METHOD_RESET_BUFFER,
    kMethodStartRX = RTLSDRDK_METHOD_START_RX,
    kMethodStopRX = RTLSDRDK_METHOD_STOP_RX,
    kMethodGetStats = RTLSDRDK_METHOD_GET_STATS,
} ExternalMethodType;

static IOUserClientMethodDispatch gRTLSDRExternalDispatch[RTLSDRDK_METHOD_COUNT] = {
    [kMethodOpen] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticOpen,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodClose] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticClose,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetCenterFreq] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticSetCenterFreq,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetSampleRate] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticSetSampleRate,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetTunerGainMode] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticSetTunerGainMode,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetTunerGain] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticSetTunerGain,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodResetBuffer] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticResetBuffer,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodStartRX] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticStartRX,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodStopRX] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticStopRX,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodGetStats] = {
        .function = (IOUserClientMethodFunction)&RTLSDRUserClient::StaticGetStats,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = kRTLSDRStatsScalarCount,
        .checkStructureOutputSize = 0,
    },
};

static const uint8_t kR82xxInitArray[kR82xxRegCount] = {
    0x83u, 0x32u, 0x75u, 0xc0u, 0x40u, 0xd6u, 0x6cu, 0xf5u, 0x63u, 0x75u,
    0x68u, 0x6cu, 0x83u, 0x80u, 0x00u, 0x0fu, 0x00u, 0xc0u, 0x30u, 0x48u,
    0xccu, 0x60u, 0x00u, 0x54u, 0xaeu, 0x4au, 0xc0u, 0x00u, 0x00u, 0x00u,
};

static const R82xxFreqRange kR82xxFreqRanges[] = {
    {0u, 0x08u, 0x02u, 0xdfu, 0x02u, 0x01u, 0x00u},
    {50u, 0x08u, 0x02u, 0xbeu, 0x02u, 0x01u, 0x00u},
    {55u, 0x08u, 0x02u, 0x8bu, 0x02u, 0x01u, 0x00u},
    {60u, 0x08u, 0x02u, 0x7bu, 0x02u, 0x01u, 0x00u},
    {65u, 0x08u, 0x02u, 0x69u, 0x02u, 0x01u, 0x00u},
    {70u, 0x08u, 0x02u, 0x58u, 0x02u, 0x01u, 0x00u},
    {75u, 0x00u, 0x02u, 0x44u, 0x02u, 0x01u, 0x00u},
    {80u, 0x00u, 0x02u, 0x44u, 0x02u, 0x01u, 0x00u},
    {90u, 0x00u, 0x02u, 0x34u, 0x01u, 0x01u, 0x00u},
    {100u, 0x00u, 0x02u, 0x34u, 0x01u, 0x01u, 0x00u},
    {110u, 0x00u, 0x02u, 0x24u, 0x01u, 0x01u, 0x00u},
    {120u, 0x00u, 0x02u, 0x24u, 0x01u, 0x01u, 0x00u},
    {140u, 0x00u, 0x02u, 0x14u, 0x01u, 0x01u, 0x00u},
    {180u, 0x00u, 0x02u, 0x13u, 0x00u, 0x00u, 0x00u},
    {220u, 0x00u, 0x02u, 0x13u, 0x00u, 0x00u, 0x00u},
    {250u, 0x00u, 0x02u, 0x11u, 0x00u, 0x00u, 0x00u},
    {280u, 0x00u, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u},
    {310u, 0x00u, 0x41u, 0x00u, 0x00u, 0x00u, 0x00u},
    {450u, 0x00u, 0x41u, 0x00u, 0x00u, 0x00u, 0x00u},
    {588u, 0x00u, 0x40u, 0x00u, 0x00u, 0x00u, 0x00u},
    {650u, 0x00u, 0x40u, 0x00u, 0x00u, 0x00u, 0x00u},
};

static const int kR82xxLnaGainSteps[16] = {
    0, 9, 13, 40, 38, 13, 31, 22, 26, 31, 26, 14, 19, 5, 35, 13,
};

static const int kR82xxMixerGainSteps[16] = {
    0, 5, 10, 10, 19, 9, 10, 25, 17, 10, 8, 16, 13, 6, 3, -8,
};

template <typename T>
static inline void ReleaseObject(T*& object) {
    if (object != nullptr) {
        object->release();
        object = nullptr;
    }
}

static inline void RecordError(kern_return_t* primary, kern_return_t next) {
    if (primary != nullptr && *primary == kIOReturnSuccess && next != kIOReturnSuccess) {
        *primary = next;
    }
}

static uint32_t GetTransferIndex(OSAction* action) {
    if (action == nullptr) {
        return RTLSDRDK_TRANSFER_COUNT;
    }

    TransferActionContext* context = reinterpret_cast<TransferActionContext*>(action->GetReference());
    if (context == nullptr) {
        return RTLSDRDK_TRANSFER_COUNT;
    }
    return context->transferIndex;
}

static bool IsStopStatus(IOReturn status) {
    return status == kIOReturnAborted || status == kIOReturnNotOpen || status == kIOReturnNoDevice;
}

static kern_return_t CreateWritableMapping(
    IOMemoryDescriptor* descriptor,
    IOMemoryMap** map,
    uint8_t** bytes) {
    if (descriptor == nullptr || map == nullptr || bytes == nullptr) {
        return kIOReturnBadArgument;
    }

    *map = nullptr;
    *bytes = nullptr;

    kern_return_t ret = descriptor->CreateMapping(0u, 0u, 0u, 0u, 0u, map);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint64_t address = (*map)->GetAddress();
    uint64_t length = (*map)->GetLength();
    if (address == 0u || length == 0u) {
        ReleaseObject(*map);
        return kIOReturnNoMemory;
    }

    *bytes = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(address));
    return kIOReturnSuccess;
}

static void ResetRxRing(RTLSDRUSBDriver_IVars* ivars) {
    if (ivars == nullptr || ivars->rxRingBytes == nullptr) {
        return;
    }
    rtlsdrdk_ring_init(ivars->rxRingBytes, kRTLSDRRingCapacityBytes);
    ivars->rxBytesWritten = 0u;
}

static void SnapshotStats(const RTLSDRUSBDriver_IVars* ivars, rtlsdrdk_stream_stats_t* outStats) {
    if (outStats == nullptr) {
        return;
    }

    memset(outStats, 0, sizeof(*outStats));
    if (ivars == nullptr) {
        return;
    }

    outStats->rx_bytes_written = ivars->rxBytesWritten;
    if (ivars->rxRingBytes != nullptr) {
        const rtlsdrdk_ring_layout_t* ring = reinterpret_cast<const rtlsdrdk_ring_layout_t*>(ivars->rxRingBytes);
        outStats->rx_dropped_bytes = atomic_load_explicit(&ring->dropped_bytes, memory_order_relaxed);
        outStats->rx_overrun_events = atomic_load_explicit(&ring->overrun_events, memory_order_relaxed);
    }
}

static kern_return_t ReleaseTransportResources(RTLSDRUSBDriver* owner, RTLSDRUSBDriver_IVars* ivars) {
    if (owner == nullptr || ivars == nullptr) {
        return kIOReturnSuccess;
    }
    kern_return_t status = kIOReturnSuccess;

    if (ivars->rxPipe != nullptr) {
        RecordError(&status, ivars->rxPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr));
    }

    if (ivars->interfaceOpen && ivars->interface != nullptr) {
        RecordError(&status, ivars->interface->AbortDeviceRequests(kIOUSBAbortSynchronous, kIOReturnAborted));
    }

    for (uint32_t i = 0u; i < RTLSDRDK_TRANSFER_COUNT; ++i) {
        ReleaseObject(ivars->rxTransferAction[i]);

        ivars->rxTransferBytes[i] = nullptr;
        ReleaseObject(ivars->rxTransferMap[i]);
        ReleaseObject(ivars->rxTransferBuffer[i]);
    }

    ivars->rxRingBytes = nullptr;
    ReleaseObject(ivars->rxRingMap);
    ReleaseObject(ivars->rxRingMemory);

    ReleaseObject(ivars->rxPipe);

    if (ivars->interfaceOpen && ivars->interface != nullptr) {
        RecordError(&status, ivars->interface->Close(owner, 0u));
    }
    ivars->interfaceOpen = false;

    ivars->opened = false;
    ivars->rxRunning = false;
    ivars->tunerType = kR82xxTunerUnknown;
    ivars->tunerI2CAddress = 0u;
    ivars->tunerInitialized = false;
    ivars->tunerHasPllLock = false;
    ivars->tunerInputSelect = 0xffu;
    memset(ivars->tunerShadowRegs, 0, sizeof(ivars->tunerShadowRegs));

    return status;
}

static kern_return_t AllocateRingResources(RTLSDRUSBDriver_IVars* ivars) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    size_t ringBytes = rtlsdrdk_ring_required_bytes(kRTLSDRRingCapacityBytes);
    if (ringBytes == 0u) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = IOBufferMemoryDescriptor::Create(
        kIOMemoryDirectionInOut,
        static_cast<uint64_t>(ringBytes),
        0u,
        &ivars->rxRingMemory);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = ivars->rxRingMemory->SetLength(static_cast<uint64_t>(ringBytes));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = CreateWritableMapping(ivars->rxRingMemory, &ivars->rxRingMap, &ivars->rxRingBytes);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ResetRxRing(ivars);
    return kIOReturnSuccess;
}

static kern_return_t AllocateTransferResources(RTLSDRUSBDriver* driver, RTLSDRUSBDriver_IVars* ivars) {
    if (driver == nullptr || ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (ivars->interface == nullptr || !ivars->interfaceOpen) {
        return kIOReturnNotOpen;
    }

    for (uint32_t i = 0u; i < RTLSDRDK_TRANSFER_COUNT; ++i) {
        kern_return_t ret = ivars->interface->CreateIOBuffer(
            kIOMemoryDirectionIn,
            RTLSDRDK_TRANSFER_BUFFER_SIZE,
            &ivars->rxTransferBuffer[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = ivars->rxTransferBuffer[i]->SetLength(RTLSDRDK_TRANSFER_BUFFER_SIZE);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = CreateWritableMapping(
            ivars->rxTransferBuffer[i],
            &ivars->rxTransferMap[i],
            &ivars->rxTransferBytes[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = driver->CreateActionCompleteRx(sizeof(TransferActionContext), &ivars->rxTransferAction[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        TransferActionContext* context = reinterpret_cast<TransferActionContext*>(ivars->rxTransferAction[i]->GetReference());
        if (context == nullptr) {
            return kIOReturnNoMemory;
        }
        context->transferIndex = i;
    }

    return kIOReturnSuccess;
}

static kern_return_t PrepareTransportResources(RTLSDRUSBDriver* driver, RTLSDRUSBDriver_IVars* ivars) {
    if (driver == nullptr || ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (ivars->interface == nullptr) {
        return kIOReturnNoDevice;
    }

    if (ivars->interfaceOpen &&
        ivars->rxPipe != nullptr &&
        ivars->rxRingBytes != nullptr &&
        ivars->rxTransferBuffer[0] != nullptr &&
        ivars->rxTransferAction[0] != nullptr) {
        return kIOReturnSuccess;
    }

    if (ivars->interfaceOpen || ivars->rxPipe != nullptr || ivars->rxRingMemory != nullptr) {
        (void)ReleaseTransportResources(driver, ivars);
    }

    kern_return_t ret = ivars->interface->Open(driver, 0u, nullptr);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ivars->interfaceOpen = true;

    ret = ivars->interface->CopyPipe(RTLSDRDK_RX_ENDPOINT, &ivars->rxPipe);
    if (ret != kIOReturnSuccess) {
        (void)ReleaseTransportResources(driver, ivars);
        return ret;
    }

    ret = AllocateRingResources(ivars);
    if (ret != kIOReturnSuccess) {
        (void)ReleaseTransportResources(driver, ivars);
        return ret;
    }

    ret = AllocateTransferResources(driver, ivars);
    if (ret != kIOReturnSuccess) {
        (void)ReleaseTransportResources(driver, ivars);
        return ret;
    }

    return kIOReturnSuccess;
}

static kern_return_t QueueRXTransfer(RTLSDRUSBDriver_IVars* ivars, uint32_t transferIndex) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (!ivars->rxRunning) {
        return kIOReturnSuccess;
    }
    if (transferIndex >= RTLSDRDK_TRANSFER_COUNT) {
        return kIOReturnBadArgument;
    }
    if (ivars->rxPipe == nullptr || ivars->rxTransferBuffer[transferIndex] == nullptr ||
        ivars->rxTransferAction[transferIndex] == nullptr) {
        return kIOReturnNotReady;
    }

    kern_return_t ret = ivars->rxTransferBuffer[transferIndex]->SetLength(RTLSDRDK_TRANSFER_BUFFER_SIZE);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    return ivars->rxPipe->AsyncIO(
        ivars->rxTransferBuffer[transferIndex],
        RTLSDRDK_TRANSFER_BUFFER_SIZE,
        ivars->rxTransferAction[transferIndex],
        0u);
}

static kern_return_t IssueVendorRequest(
    RTLSDRUSBDriver_IVars* ivars,
    bool directionIn,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length) {
    if (ivars == nullptr || ivars->interface == nullptr || !ivars->interfaceOpen) {
        return kIOReturnNotOpen;
    }
    if (length > 0u && data == nullptr) {
        return kIOReturnBadArgument;
    }

    IOBufferMemoryDescriptor* transferBuffer = nullptr;
    IOMemoryMap* transferMap = nullptr;
    uint8_t* transferBytes = nullptr;

    kern_return_t ret = kIOReturnSuccess;
    if (length > 0u) {
        ret = IOBufferMemoryDescriptor::Create(
            kIOMemoryDirectionInOut,
            static_cast<uint64_t>(length),
            0u,
            &transferBuffer);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = transferBuffer->SetLength(length);
        if (ret != kIOReturnSuccess) {
            ReleaseObject(transferBuffer);
            return ret;
        }

        ret = CreateWritableMapping(transferBuffer, &transferMap, &transferBytes);
        if (ret != kIOReturnSuccess) {
            ReleaseObject(transferBuffer);
            return ret;
        }

        if (!directionIn) {
            memcpy(transferBytes, data, length);
        }
    }

    uint16_t bytesTransferred = 0u;
    uint8_t bmRequestType = static_cast<uint8_t>(
        (directionIn ? kIOUSBDeviceRequestDirectionIn : kIOUSBDeviceRequestDirectionOut) |
        kIOUSBDeviceRequestTypeVendor |
        kIOUSBDeviceRequestRecipientDevice);

    ret = ivars->interface->DeviceRequest(
        bmRequestType,
        request,
        value,
        index,
        length,
        transferBuffer,
        &bytesTransferred,
        kRTLSDRControlTimeoutMs);

    if (ret == kIOReturnSuccess) {
        if (bytesTransferred != length) {
            ret = kIOReturnIOError;
        } else if (directionIn && length > 0u) {
            memcpy(data, transferBytes, length);
        }
    }

    ReleaseObject(transferMap);
    ReleaseObject(transferBuffer);
    return ret;
}

static kern_return_t WriteBlockReg(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t block,
    uint16_t addr,
    uint16_t value,
    uint8_t len) {
    uint8_t data[2] = {0u, 0u};
    rtlsdrdk_encode_register_value(value, len, data);
    return IssueVendorRequest(
        ivars,
        false,
        0u,
        addr,
        rtlsdrdk_make_block_index(block, true),
        data,
        len);
}

static kern_return_t DemodReadReg(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t page,
    uint16_t addr,
    uint8_t len,
    uint8_t* outData) {
    return IssueVendorRequest(
        ivars,
        true,
        0u,
        rtlsdrdk_make_demod_address(addr),
        rtlsdrdk_make_demod_index(page, false),
        outData,
        len);
}

static kern_return_t DemodWriteReg(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t page,
    uint16_t addr,
    uint16_t value,
    uint8_t len) {
    uint8_t data[2] = {0u, 0u};
    rtlsdrdk_encode_register_value(value, len, data);

    kern_return_t ret = IssueVendorRequest(
        ivars,
        false,
        0u,
        rtlsdrdk_make_demod_address(addr),
        rtlsdrdk_make_demod_index(page, true),
        data,
        len);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint8_t flush = 0u;
    return DemodReadReg(ivars, 0x0au, 0x01u, 1u, &flush);
}

static kern_return_t WriteBlockArray(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t block,
    uint16_t addr,
    const uint8_t* data,
    uint16_t len) {
    if (len > 0u && data == nullptr) {
        return kIOReturnBadArgument;
    }
    return IssueVendorRequest(
        ivars,
        false,
        0u,
        addr,
        rtlsdrdk_make_block_index(block, true),
        const_cast<uint8_t*>(data),
        len);
}

static kern_return_t ReadBlockArray(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t block,
    uint16_t addr,
    uint8_t* data,
    uint16_t len) {
    if (len > 0u && data == nullptr) {
        return kIOReturnBadArgument;
    }
    return IssueVendorRequest(
        ivars,
        true,
        0u,
        addr,
        rtlsdrdk_make_block_index(block, false),
        data,
        len);
}

static kern_return_t SetI2CRepeater(RTLSDRUSBDriver_IVars* ivars, bool on) {
    return DemodWriteReg(ivars, 1u, 0x01u, on ? 0x18u : 0x10u, 1u);
}

template <typename F>
static kern_return_t WithI2CRepeater(RTLSDRUSBDriver_IVars* ivars, F&& operation) {
    kern_return_t ret = SetI2CRepeater(ivars, true);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    kern_return_t opRet = operation();
    kern_return_t offRet = SetI2CRepeater(ivars, false);
    if (opRet != kIOReturnSuccess) {
        return opRet;
    }
    return offRet;
}

static kern_return_t I2CWrite(RTLSDRUSBDriver_IVars* ivars, uint8_t i2cAddr, const uint8_t* data, uint16_t len) {
    return WriteBlockArray(ivars, RTLSDRDK_BLOCK_IIC, i2cAddr, data, len);
}

static kern_return_t I2CRead(RTLSDRUSBDriver_IVars* ivars, uint8_t i2cAddr, uint8_t* data, uint16_t len) {
    return ReadBlockArray(ivars, RTLSDRDK_BLOCK_IIC, i2cAddr, data, len);
}

static kern_return_t I2CReadReg(RTLSDRUSBDriver_IVars* ivars, uint8_t i2cAddr, uint8_t reg, uint8_t* outValue) {
    kern_return_t ret = I2CWrite(ivars, i2cAddr, &reg, 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    return I2CRead(ivars, i2cAddr, outValue, 1u);
}

static uint8_t BitReverse4(uint8_t value) {
    static const uint8_t lut[16] = {
        0x0u, 0x8u, 0x4u, 0xcu, 0x2u, 0xau, 0x6u, 0xeu,
        0x1u, 0x9u, 0x5u, 0xdu, 0x3u, 0xbu, 0x7u, 0xfu,
    };
    return lut[value & 0x0fu];
}

static uint8_t BitReverse8(uint8_t value) {
    return static_cast<uint8_t>((BitReverse4(value) << 4u) | BitReverse4(static_cast<uint8_t>(value >> 4u)));
}

static bool R82xxShadowEqual(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t reg,
    const uint8_t* values,
    uint8_t len) {
    if (ivars == nullptr || values == nullptr || len == 0u || reg < kR82xxRegShadowStart) {
        return false;
    }
    uint8_t offset = static_cast<uint8_t>(reg - kR82xxRegShadowStart);
    if (offset >= kR82xxRegCount || len > static_cast<uint8_t>(kR82xxRegCount - offset)) {
        return false;
    }
    return memcmp(&ivars->tunerShadowRegs[offset], values, len) == 0;
}

static void R82xxShadowStore(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t reg,
    const uint8_t* values,
    uint8_t len) {
    if (ivars == nullptr || values == nullptr || len == 0u || reg < kR82xxRegShadowStart) {
        return;
    }
    uint8_t offset = static_cast<uint8_t>(reg - kR82xxRegShadowStart);
    if (offset >= kR82xxRegCount) {
        return;
    }
    if (len > static_cast<uint8_t>(kR82xxRegCount - offset)) {
        len = static_cast<uint8_t>(kR82xxRegCount - offset);
    }
    memcpy(&ivars->tunerShadowRegs[offset], values, len);
}

static int R82xxReadCacheReg(const RTLSDRUSBDriver_IVars* ivars, uint8_t reg) {
    if (ivars == nullptr || reg < kR82xxRegShadowStart) {
        return -1;
    }
    uint8_t offset = static_cast<uint8_t>(reg - kR82xxRegShadowStart);
    if (offset >= kR82xxRegCount) {
        return -1;
    }
    return ivars->tunerShadowRegs[offset];
}

static kern_return_t R82xxWrite(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t reg,
    const uint8_t* values,
    uint8_t len) {
    if (ivars == nullptr || values == nullptr || len == 0u) {
        return kIOReturnBadArgument;
    }

    if (R82xxShadowEqual(ivars, reg, values, len)) {
        return kIOReturnSuccess;
    }

    R82xxShadowStore(ivars, reg, values, len);

    uint8_t remaining = len;
    uint8_t position = 0u;
    while (remaining > 0u) {
        uint8_t chunk = remaining;
        if (chunk > static_cast<uint8_t>(kR82xxMaxI2CMessageLen - 1u)) {
            chunk = static_cast<uint8_t>(kR82xxMaxI2CMessageLen - 1u);
        }

        ivars->tunerI2CBuffer[0] = reg;
        memcpy(&ivars->tunerI2CBuffer[1], &values[position], chunk);

        kern_return_t ret = I2CWrite(
            ivars,
            ivars->tunerI2CAddress,
            ivars->tunerI2CBuffer,
            static_cast<uint16_t>(chunk + 1u));
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        reg = static_cast<uint8_t>(reg + chunk);
        position = static_cast<uint8_t>(position + chunk);
        remaining = static_cast<uint8_t>(remaining - chunk);
    }

    return kIOReturnSuccess;
}

static kern_return_t R82xxWriteReg(RTLSDRUSBDriver_IVars* ivars, uint8_t reg, uint8_t value) {
    return R82xxWrite(ivars, reg, &value, 1u);
}

static kern_return_t R82xxWriteRegMask(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t reg,
    uint8_t value,
    uint8_t bitMask) {
    int cached = R82xxReadCacheReg(ivars, reg);
    if (cached < 0) {
        return kIOReturnBadArgument;
    }
    uint8_t merged = static_cast<uint8_t>((static_cast<uint8_t>(cached) & ~bitMask) | (value & bitMask));
    return R82xxWrite(ivars, reg, &merged, 1u);
}

static kern_return_t R82xxRead(
    RTLSDRUSBDriver_IVars* ivars,
    uint8_t reg,
    uint8_t* outValues,
    uint8_t len) {
    if (ivars == nullptr || outValues == nullptr || len == 0u) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = I2CWrite(ivars, ivars->tunerI2CAddress, &reg, 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = I2CRead(ivars, ivars->tunerI2CAddress, ivars->tunerI2CBuffer, len);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    for (uint8_t i = 0u; i < len; ++i) {
        outValues[i] = BitReverse8(ivars->tunerI2CBuffer[i]);
    }
    return kIOReturnSuccess;
}

static kern_return_t SetIFFreq(RTLSDRUSBDriver_IVars* ivars, uint32_t freqHz) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    int32_t ifFreq = static_cast<int32_t>(
        ((static_cast<int64_t>(freqHz) << 22u) / RTLSDRDK_DEF_RTL_XTAL_FREQ) * -1ll);

    kern_return_t ret = DemodWriteReg(ivars, 1u, 0x19u, static_cast<uint16_t>((ifFreq >> 16u) & 0x3f), 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = DemodWriteReg(ivars, 1u, 0x1au, static_cast<uint16_t>((ifFreq >> 8u) & 0xff), 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    return DemodWriteReg(ivars, 1u, 0x1bu, static_cast<uint16_t>(ifFreq & 0xff), 1u);
}

static kern_return_t DetectR82xxTuner(RTLSDRUSBDriver_IVars* ivars) {
    uint8_t value = 0u;
    kern_return_t ret = I2CReadReg(ivars, kR82xxI2CAddrR820T, kR82xxCheckReg, &value);
    if (ret == kIOReturnSuccess && value == kR82xxCheckVal) {
        ivars->tunerType = kR82xxTunerR820T;
        ivars->tunerI2CAddress = kR82xxI2CAddrR820T;
        return kIOReturnSuccess;
    }

    ret = I2CReadReg(ivars, kR82xxI2CAddrR828D, kR82xxCheckReg, &value);
    if (ret == kIOReturnSuccess && value == kR82xxCheckVal) {
        ivars->tunerType = kR82xxTunerR828D;
        ivars->tunerI2CAddress = kR82xxI2CAddrR828D;
        return kIOReturnSuccess;
    }

    ivars->tunerType = kR82xxTunerUnknown;
    ivars->tunerI2CAddress = 0u;
    return kIOReturnUnsupported;
}

static kern_return_t R82xxSetMux(RTLSDRUSBDriver_IVars* ivars, uint32_t loFreqHz) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    uint32_t loFreqMHz = loFreqHz / 1000000u;
    const R82xxFreqRange* range = &kR82xxFreqRanges[0];
    for (size_t i = 0u; i + 1u < sizeof(kR82xxFreqRanges) / sizeof(kR82xxFreqRanges[0]); ++i) {
        if (loFreqMHz < kR82xxFreqRanges[i + 1u].startMHz) {
            range = &kR82xxFreqRanges[i];
            break;
        }
        range = &kR82xxFreqRanges[i + 1u];
    }

    kern_return_t ret = R82xxWriteRegMask(ivars, 0x17u, range->openDrain, 0x08u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = R82xxWriteRegMask(ivars, 0x1au, range->rfMuxPoly, 0xc3u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = R82xxWriteReg(ivars, 0x1bu, range->tfBand);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint8_t xtalCap = 0u;
    switch (ivars->tunerXtalCap) {
        case kR82xxXtalLow30p:
        case kR82xxXtalLow20p:
            xtalCap = static_cast<uint8_t>(range->xtalCap20p | 0x08u);
            break;
        case kR82xxXtalLow10p:
            xtalCap = static_cast<uint8_t>(range->xtalCap10p | 0x08u);
            break;
        case kR82xxXtalHigh0p:
            xtalCap = static_cast<uint8_t>(range->xtalCap0p | 0x00u);
            break;
        case kR82xxXtalLow0p:
        default:
            xtalCap = static_cast<uint8_t>(range->xtalCap0p | 0x08u);
            break;
    }

    ret = R82xxWriteRegMask(ivars, 0x10u, xtalCap, 0x0bu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x08u, 0x00u, 0x3fu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    return R82xxWriteRegMask(ivars, 0x09u, 0x00u, 0x3fu);
}

static kern_return_t R82xxSetPLL(RTLSDRUSBDriver_IVars* ivars, uint32_t loFreqHz) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = R82xxWriteRegMask(ivars, 0x1au, 0x00u, 0x0cu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint8_t regs[7] = {0u};
    for (uint8_t i = 0u; i < 7u; ++i) {
        int cached = R82xxReadCacheReg(ivars, static_cast<uint8_t>(0x10u + i));
        if (cached < 0) {
            return kIOReturnBadArgument;
        }
        regs[i] = static_cast<uint8_t>(cached);
    }

    uint8_t mixDiv = 2u;
    uint8_t divNum = 0u;
    const uint32_t loFreqKHz = static_cast<uint32_t>((loFreqHz + 500u) / 1000u);
    while (mixDiv <= 64u) {
        uint32_t vco = loFreqKHz * mixDiv;
        if (vco >= 1770000u && vco < 3540000u) {
            uint8_t divBuf = mixDiv;
            while (divBuf > 2u) {
                divBuf >>= 1u;
                ++divNum;
            }
            break;
        }
        mixDiv <<= 1u;
    }
    if (mixDiv > 64u) {
        return kIOReturnBadArgument;
    }

    uint8_t data[5] = {0u};
    ret = R82xxRead(ivars, 0x00u, data, static_cast<uint8_t>(sizeof(data)));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint8_t vcoPowerRef = (ivars->tunerType == kR82xxTunerR828D) ? 1u : 2u;
    uint8_t vcoFineTune = static_cast<uint8_t>((data[4] & 0x30u) >> 4u);
    if (vcoFineTune > vcoPowerRef && divNum > 0u) {
        --divNum;
    } else if (vcoFineTune < vcoPowerRef && divNum < 15u) {
        ++divNum;
    }

    regs[0] = static_cast<uint8_t>((regs[0] & ~0xe0u) | ((divNum << 5u) & 0xe0u));

    const uint64_t pllRefHz = RTLSDRDK_DEF_RTL_XTAL_FREQ;
    const uint64_t vcoFreqHz = static_cast<uint64_t>(loFreqHz) * static_cast<uint64_t>(mixDiv);
    const uint64_t vcoDiv = (pllRefHz + (65536ull * vcoFreqHz)) / (2ull * pllRefHz);
    const uint32_t nInt = static_cast<uint32_t>(vcoDiv / 65536ull);
    const uint32_t sdm = static_cast<uint32_t>(vcoDiv % 65536ull);

    if (nInt > ((128u / vcoPowerRef) - 1u) || nInt < 13u) {
        return kIOReturnBadArgument;
    }

    const uint8_t ni = static_cast<uint8_t>((nInt - 13u) / 4u);
    const uint8_t si = static_cast<uint8_t>(nInt - (4u * ni) - 13u);
    regs[4] = static_cast<uint8_t>(ni + (si << 6u));
    regs[2] = static_cast<uint8_t>((regs[2] & ~0x08u) | ((sdm == 0u) ? 0x08u : 0x00u));
    regs[5] = static_cast<uint8_t>(sdm & 0xffu);
    regs[6] = static_cast<uint8_t>((sdm >> 8u) & 0xffu);

    ret = R82xxWrite(ivars, 0x10u, regs, static_cast<uint8_t>(sizeof(regs)));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->tunerHasPllLock = false;
    for (uint8_t i = 0u; i < 2u; ++i) {
        ret = R82xxRead(ivars, 0x00u, data, 3u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        if ((data[2] & 0x40u) != 0u) {
            ivars->tunerHasPllLock = true;
            break;
        }
        if (i == 0u) {
            ret = R82xxWriteRegMask(ivars, 0x12u, 0x60u, 0xe0u);
            if (ret != kIOReturnSuccess) {
                return ret;
            }
        }
    }

    ret = R82xxWriteRegMask(ivars, 0x1au, 0x08u, 0x08u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    return kIOReturnSuccess;
}

static kern_return_t R82xxSetFreq(RTLSDRUSBDriver_IVars* ivars, uint32_t freqHz) {
    if (ivars == nullptr || freqHz == 0u) {
        return kIOReturnBadArgument;
    }

    uint32_t loFreqHz = freqHz + ivars->tunerIFFreqHz;
    kern_return_t ret = R82xxSetMux(ivars, loFreqHz);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxSetPLL(ivars, loFreqHz);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    if (ivars->tunerType == kR82xxTunerR828D) {
        uint8_t airCable1 = (freqHz > 345000000u) ? 0x00u : 0x60u;
        if (airCable1 != ivars->tunerInputSelect) {
            ivars->tunerInputSelect = airCable1;
            ret = R82xxWriteRegMask(ivars, 0x05u, airCable1, 0x60u);
            if (ret != kIOReturnSuccess) {
                return ret;
            }
        }
    }

    return kIOReturnSuccess;
}

static kern_return_t R82xxSetGain(RTLSDRUSBDriver_IVars* ivars, bool manualMode, int gainTenthDb) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = kIOReturnSuccess;
    if (manualMode) {
        ret = R82xxWriteRegMask(ivars, 0x05u, 0x10u, 0x10u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxWriteRegMask(ivars, 0x07u, 0x00u, 0x10u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxWriteRegMask(ivars, 0x0cu, 0x08u, 0x9fu);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        uint8_t lnaIndex = 0u;
        uint8_t mixIndex = 0u;
        int totalGain = 0;
        for (int i = 0; i < 15; ++i) {
            if (totalGain >= gainTenthDb) {
                break;
            }
            totalGain += kR82xxLnaGainSteps[++lnaIndex];
            if (totalGain >= gainTenthDb) {
                break;
            }
            totalGain += kR82xxMixerGainSteps[++mixIndex];
        }

        ret = R82xxWriteRegMask(ivars, 0x05u, lnaIndex, 0x0fu);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        return R82xxWriteRegMask(ivars, 0x07u, mixIndex, 0x0fu);
    }

    ret = R82xxWriteRegMask(ivars, 0x05u, 0x00u, 0x10u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x07u, 0x10u, 0x10u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    return R82xxWriteRegMask(ivars, 0x0cu, 0x0bu, 0x9fu);
}

static kern_return_t R82xxInit(RTLSDRUSBDriver_IVars* ivars) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    ivars->tunerIFFreqHz = kR82xxIFFreqHz;
    ivars->tunerInputSelect = 0u;
    ivars->tunerHasPllLock = false;
    ivars->tunerXtalCap = kR82xxXtalHigh0p;

    memset(ivars->tunerShadowRegs, 0, sizeof(ivars->tunerShadowRegs));
    kern_return_t ret = R82xxWrite(ivars, 0x05u, kR82xxInitArray, static_cast<uint8_t>(sizeof(kR82xxInitArray)));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    /* Minimal digital-TV standard calibration path from upstream r82xx logic. */
    ret = R82xxWriteRegMask(ivars, 0x0cu, 0x00u, 0x0fu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x13u, 49u, 0x3fu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint8_t filCalCode = 0u;
    for (uint8_t i = 0u; i < 2u; ++i) {
        ret = R82xxWriteRegMask(ivars, 0x0bu, 0x6bu, 0x60u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxWriteRegMask(ivars, 0x0fu, 0x04u, 0x04u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxWriteRegMask(ivars, 0x10u, 0x00u, 0x03u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxSetPLL(ivars, 56000000u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = R82xxWriteRegMask(ivars, 0x0bu, 0x10u, 0x10u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxWriteRegMask(ivars, 0x0bu, 0x00u, 0x10u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = R82xxWriteRegMask(ivars, 0x0fu, 0x00u, 0x04u);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        uint8_t data[5] = {0u};
        ret = R82xxRead(ivars, 0x00u, data, static_cast<uint8_t>(sizeof(data)));
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        filCalCode = static_cast<uint8_t>(data[4] & 0x0fu);
        if (filCalCode != 0u && filCalCode != 0x0fu) {
            break;
        }
    }
    if (filCalCode == 0x0fu) {
        filCalCode = 0u;
    }

    ret = R82xxWriteRegMask(ivars, 0x0au, static_cast<uint8_t>(0x10u | filCalCode), 0x1fu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x0bu, 0x6bu, 0xefu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x07u, 0x00u, 0x80u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x06u, 0x10u, 0x30u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1eu, 0x60u, 0x60u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x05u, 0x01u, 0x80u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1fu, 0x00u, 0x80u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x0fu, 0x00u, 0x80u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x19u, 0x60u, 0x60u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = R82xxWriteRegMask(ivars, 0x1du, 0xe5u, 0xc7u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1cu, 0x24u, 0xf8u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteReg(ivars, 0x0du, 0x53u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteReg(ivars, 0x0eu, 0x75u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x05u, 0x00u, 0x60u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x06u, 0x00u, 0x08u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x11u, 0x38u, 0x38u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x17u, 0x30u, 0x30u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x0au, 0x40u, 0x60u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1du, 0x00u, 0x38u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1cu, 0x00u, 0x04u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x06u, 0x00u, 0x40u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1au, 0x30u, 0x30u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1du, 0x18u, 0x38u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1cu, 0x24u, 0x04u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1eu, 14u, 0x1fu);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = R82xxWriteRegMask(ivars, 0x1au, 0x20u, 0x30u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    return R82xxSetGain(ivars, false, 0);
}

static kern_return_t R82xxStandby(RTLSDRUSBDriver_IVars* ivars) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = kIOReturnSuccess;
    RecordError(&ret, R82xxWriteReg(ivars, 0x06u, 0xb1u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x05u, 0xa0u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x07u, 0x3au));
    RecordError(&ret, R82xxWriteReg(ivars, 0x08u, 0x40u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x09u, 0xc0u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x0au, 0x36u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x0cu, 0x35u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x0fu, 0x68u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x11u, 0x03u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x17u, 0xf4u));
    RecordError(&ret, R82xxWriteReg(ivars, 0x19u, 0x0cu));
    return ret;
}

static kern_return_t InitTuner(RTLSDRUSBDriver_IVars* ivars) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    ivars->tunerInitialized = false;
    kern_return_t ret = WithI2CRepeater(ivars, [&]() -> kern_return_t {
        kern_return_t localRet = DetectR82xxTuner(ivars);
        if (localRet != kIOReturnSuccess) {
            return localRet;
        }
        return R82xxInit(ivars);
    });
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = SetIFFreq(ivars, ivars->tunerIFFreqHz);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ret = DemodWriteReg(ivars, 1u, 0x15u, 0x01u, 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->tunerInitialized = true;
    return kIOReturnSuccess;
}

static kern_return_t DeinitTuner(RTLSDRUSBDriver_IVars* ivars) {
    if (ivars == nullptr || !ivars->tunerInitialized) {
        return kIOReturnSuccess;
    }

    kern_return_t ret = WithI2CRepeater(ivars, [&]() -> kern_return_t {
        return R82xxStandby(ivars);
    });

    ivars->tunerInitialized = false;
    ivars->tunerHasPllLock = false;
    ivars->tunerInputSelect = 0xffu;
    return ret;
}

static kern_return_t InitBaseband(RTLSDRUSBDriver_IVars* ivars) {
    kern_return_t ret = kIOReturnSuccess;

    RecordError(&ret, WriteBlockReg(ivars, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_SYSCTL, 0x09u, 1u));
    RecordError(&ret, WriteBlockReg(ivars, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_MAXPKT, 0x0002u, 2u));
    RecordError(&ret, WriteBlockReg(ivars, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x1002u, 2u));

    RecordError(&ret, WriteBlockReg(ivars, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL_1, 0x22u, 1u));
    RecordError(&ret, WriteBlockReg(ivars, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL, 0xe8u, 1u));

    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x01u, 0x14u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x01u, 0x10u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x15u, 0x00u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x16u, 0x0000u, 2u));

    for (uint16_t i = 0u; i < 6u && ret == kIOReturnSuccess; ++i) {
        ret = DemodWriteReg(ivars, 1u, static_cast<uint16_t>(0x16u + i), 0x00u, 1u);
    }

    RecordError(&ret, DemodWriteReg(ivars, 0u, 0x19u, 0x05u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x93u, 0xf0u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x94u, 0x0fu, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x11u, 0x00u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0x04u, 0x00u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 0u, 0x61u, 0x60u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 0u, 0x06u, 0x80u, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 1u, 0xb1u, 0x1bu, 1u));
    RecordError(&ret, DemodWriteReg(ivars, 0u, 0x0du, 0x83u, 1u));

    return ret;
}

static kern_return_t DeinitBaseband(RTLSDRUSBDriver_IVars* ivars) {
    return WriteBlockReg(ivars, RTLSDRDK_BLOCK_SYS, RTLSDRDK_SYS_DEMOD_CTL, 0x20u, 1u);
}

bool RTLSDRUSBDriver::init(void) {
    if (!super::init()) {
        return false;
    }

    ivars = IONewZero(RTLSDRUSBDriver_IVars, 1);
    if (ivars == nullptr) {
        return false;
    }
    return true;
}

kern_return_t RTLSDRUSBDriver::Start(IOService* provider) {
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->interface = OSDynamicCast(IOUSBHostInterface, provider);
    if (ivars->interface == nullptr) {
        return kIOReturnNoDevice;
    }

    ivars->interfaceOpen = false;
    ivars->opened = false;
    ivars->rxRunning = false;
    ivars->rxBytesWritten = 0u;

    return RegisterService();
}

kern_return_t RTLSDRUSBDriver::Stop(IOService* provider) {
    (void)StopRX();
    (void)CloseDevice();
    return Stop(provider, SUPERDISPATCH);
}

void RTLSDRUSBDriver::free(void) {
    if (ivars != nullptr) {
        (void)ReleaseTransportResources(this, ivars);
        IOSafeDeleteNULL(ivars, RTLSDRUSBDriver_IVars, 1);
    }
    super::free();
}

kern_return_t RTLSDRUSBDriver::NewUserClient(uint32_t type, IOUserClient** userClient) {
    (void)type;
    return Create(this, "UserClientProperties", userClient);
}

kern_return_t RTLSDRUSBDriver::OpenDevice(void) {
    if (ivars->opened) {
        return kIOReturnSuccess;
    }

    kern_return_t ret = PrepareTransportResources(this, ivars);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = InitBaseband(ivars);
    if (ret != kIOReturnSuccess) {
        (void)ReleaseTransportResources(this, ivars);
        return ret;
    }

    ret = InitTuner(ivars);
    if (ret != kIOReturnSuccess) {
        Log("tuner init failed status=0x%x", ret);
        (void)ReleaseTransportResources(this, ivars);
        return ret;
    }

    ResetRxRing(ivars);
    ivars->opened = true;
    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::CloseDevice(void) {
    kern_return_t ret = kIOReturnSuccess;

    RecordError(&ret, StopRX());
    if (ivars->interfaceOpen) {
        RecordError(&ret, DeinitTuner(ivars));
        RecordError(&ret, DeinitBaseband(ivars));
    }

    ivars->opened = false;
    RecordError(&ret, ReleaseTransportResources(this, ivars));
    return ret;
}

kern_return_t RTLSDRUSBDriver::SetCenterFreq(uint32_t freqHz) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (!ivars->tunerInitialized) {
        return kIOReturnUnsupported;
    }

    kern_return_t ret = WithI2CRepeater(ivars, [&]() -> kern_return_t {
        return R82xxSetFreq(ivars, freqHz);
    });
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->centerFreqHz = freqHz;
    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::SetSampleRate(uint32_t sampleRateHz) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    rtlsdrdk_sample_rate_config_t cfg = {};
    if (!rtlsdrdk_compute_sample_rate(RTLSDRDK_DEF_RTL_XTAL_FREQ, sampleRateHz, &cfg)) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = DemodWriteReg(ivars, 1u, 0x9fu, cfg.register_9f, 2u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = DemodWriteReg(ivars, 1u, 0xa1u, cfg.register_a1, 2u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = DemodWriteReg(ivars, 1u, 0x01u, 0x14u, 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = DemodWriteReg(ivars, 1u, 0x01u, 0x10u, 1u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->requestedSampleRateHz = sampleRateHz;
    ivars->sampleRateHz = cfg.actual_hz;
    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::SetTunerGainMode(uint32_t manualMode) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (!ivars->tunerInitialized) {
        return kIOReturnUnsupported;
    }

    uint32_t normalizedMode = (manualMode != 0u) ? 1u : 0u;
    kern_return_t ret = WithI2CRepeater(ivars, [&]() -> kern_return_t {
        return R82xxSetGain(ivars, normalizedMode != 0u, static_cast<int>(ivars->tunerGainTenthDb));
    });
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->tunerGainMode = normalizedMode;
    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::SetTunerGain(uint32_t gainTenthDb) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (!ivars->tunerInitialized) {
        return kIOReturnUnsupported;
    }

    kern_return_t ret = WithI2CRepeater(ivars, [&]() -> kern_return_t {
        return R82xxSetGain(ivars, true, static_cast<int>(gainTenthDb));
    });
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->tunerGainMode = 1u;
    ivars->tunerGainTenthDb = gainTenthDb;
    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::ResetBuffer(void) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    kern_return_t ret = WriteBlockReg(ivars, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x1002u, 2u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = WriteBlockReg(ivars, RTLSDRDK_BLOCK_USB, RTLSDRDK_USB_EPA_CTL, 0x0000u, 2u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ResetRxRing(ivars);
    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::StartRX(void) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (ivars->rxRunning) {
        return kIOReturnSuccess;
    }

    kern_return_t ret = ResetBuffer();
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->rxRunning = true;
    for (uint32_t i = 0u; i < RTLSDRDK_TRANSFER_COUNT; ++i) {
        ret = QueueRXTransfer(ivars, i);
        if (ret != kIOReturnSuccess) {
            ivars->rxRunning = false;
            if (ivars->rxPipe != nullptr) {
                (void)ivars->rxPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr);
            }
            return ret;
        }
    }

    return kIOReturnSuccess;
}

kern_return_t RTLSDRUSBDriver::StopRX(void) {
    if (!ivars->rxRunning) {
        return kIOReturnSuccess;
    }

    ivars->rxRunning = false;

    kern_return_t ret = kIOReturnSuccess;
    if (ivars->rxPipe != nullptr) {
        RecordError(&ret, ivars->rxPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr));
    }
    return ret;
}

kern_return_t RTLSDRUSBDriver::GetStatsScalar(uint64_t* scalarOutput, uint32_t scalarOutputCount) {
    if (scalarOutput == nullptr || scalarOutputCount < kRTLSDRStatsScalarCount) {
        return kIOReturnBadArgument;
    }

    rtlsdrdk_stream_stats_t stats = {};
    SnapshotStats(ivars, &stats);

    scalarOutput[0] = stats.rx_bytes_written;
    scalarOutput[1] = stats.rx_dropped_bytes;
    scalarOutput[2] = stats.rx_overrun_events;
    return kIOReturnSuccess;
}

void RTLSDRUSBDriver::CompleteRx(
    OSAction* action,
    IOReturn status,
    uint32_t actualByteCount,
    uint64_t completionTimestamp) {
    (void)completionTimestamp;

    if (ivars == nullptr) {
        return;
    }

    uint32_t transferIndex = GetTransferIndex(action);
    if (transferIndex >= RTLSDRDK_TRANSFER_COUNT) {
        return;
    }

    if (status == kIOReturnSuccess && actualByteCount > 0u && ivars->rxRingBytes != nullptr &&
        ivars->rxTransferBytes[transferIndex] != nullptr) {
        size_t written = rtlsdrdk_ring_write(
            ivars->rxRingBytes,
            ivars->rxTransferBytes[transferIndex],
            static_cast<size_t>(actualByteCount));
        ivars->rxBytesWritten += static_cast<uint64_t>(written);
    }

    if (!ivars->rxRunning || IsStopStatus(status)) {
        return;
    }

    if (status != kIOReturnSuccess) {
        Log("RX completion status=0x%x idx=%u", status, transferIndex);
    }

    kern_return_t ret = QueueRXTransfer(ivars, transferIndex);
    if (ret != kIOReturnSuccess) {
        Log("RX queue failed status=0x%x idx=%u", ret, transferIndex);
        ivars->rxRunning = false;
    }
}

IOMemoryDescriptor* RTLSDRUSBDriver::CopyMappedMemory(uint64_t type) {
    if (type == RTLSDRDK_MEMORY_TYPE_RX_RING) {
        return ivars->rxRingMemory;
    }
    return nullptr;
}

bool RTLSDRUserClient::init(void) {
    return super::init();
}

kern_return_t RTLSDRUserClient::Start(IOService* provider) {
    return Start(provider, SUPERDISPATCH);
}

kern_return_t RTLSDRUserClient::Stop(IOService* provider) {
    return Stop(provider, SUPERDISPATCH);
}

void RTLSDRUserClient::free(void) {
    super::free();
}

kern_return_t RTLSDRUserClient::ExternalMethod(
    uint64_t selector,
    IOUserClientMethodArguments* arguments,
    const IOUserClientMethodDispatch* dispatch,
    OSObject* target,
    void* reference) {
    if (selector >= RTLSDRDK_METHOD_COUNT) {
        return kIOReturnBadArgument;
    }

    dispatch = &gRTLSDRExternalDispatch[selector];
    if (dispatch == nullptr || dispatch->function == nullptr) {
        return kIOReturnUnsupported;
    }
    if (target == nullptr) {
        target = this;
    }

    return super::ExternalMethod(selector, arguments, dispatch, target, reference);
}

kern_return_t RTLSDRUserClient::CopyClientMemoryForType(
    uint64_t type,
    uint64_t* options,
    IOMemoryDescriptor** memory) {
    RTLSDRUSBDriver* driver = OSDynamicCast(RTLSDRUSBDriver, GetProvider());
    if (driver == nullptr || memory == nullptr) {
        return kIOReturnBadArgument;
    }
    if (options != nullptr) {
        *options = 0u;
    }

    *memory = driver->CopyMappedMemory(type);
    if (*memory == nullptr) {
        return kIOReturnUnsupported;
    }
    return kIOReturnSuccess;
}

static RTLSDRUSBDriver* DriverFromTarget(OSObject* target) {
    RTLSDRUserClient* client = OSDynamicCast(RTLSDRUserClient, target);
    if (client == nullptr) {
        return nullptr;
    }
    return OSDynamicCast(RTLSDRUSBDriver, client->GetProvider());
}

kern_return_t RTLSDRUserClient::StaticOpen(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->OpenDevice() : kIOReturnBadArgument;
}

kern_return_t RTLSDRUserClient::StaticClose(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->CloseDevice() : kIOReturnBadArgument;
}

kern_return_t RTLSDRUserClient::StaticSetCenterFreq(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetCenterFreq(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t RTLSDRUserClient::StaticSetSampleRate(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetSampleRate(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t RTLSDRUserClient::StaticSetTunerGainMode(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetTunerGainMode(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t RTLSDRUserClient::StaticSetTunerGain(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetTunerGain(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t RTLSDRUserClient::StaticResetBuffer(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->ResetBuffer() : kIOReturnBadArgument;
}

kern_return_t RTLSDRUserClient::StaticStartRX(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->StartRX() : kIOReturnBadArgument;
}

kern_return_t RTLSDRUserClient::StaticStopRX(OSObject* target, void* reference, IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->StopRX() : kIOReturnBadArgument;
}

kern_return_t RTLSDRUserClient::StaticGetStats(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;

    RTLSDRUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr || arguments->scalarOutput == nullptr ||
        arguments->scalarOutputCount < kRTLSDRStatsScalarCount) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = driver->GetStatsScalar(arguments->scalarOutput, arguments->scalarOutputCount);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    arguments->scalarOutputCount = kRTLSDRStatsScalarCount;
    return ret;
}
