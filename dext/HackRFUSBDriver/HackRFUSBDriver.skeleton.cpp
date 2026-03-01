#include "HackRFUSBDriver.h"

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
#include "libhackrf_driverkit/driver_contract.h"
#include "libhackrf_driverkit/protocol_helpers.h"
#include "libhackrf_driverkit/ring_buffer.h"
}

#define Log(fmt, ...) os_log(OS_LOG_DEFAULT, "HackRFUSBDriver - " fmt "\n", ##__VA_ARGS__)

static constexpr uint32_t kHackRFRingCapacityBytes = 8u * 1024u * 1024u;
static constexpr uint32_t kHackRFControlTimeoutMs = 1000u;
static constexpr uint32_t kHackRFBulkPacketBytes = 512u;
static constexpr uint32_t kHackRFStatsScalarCount = 5u;

typedef struct TransferActionContext {
    uint32_t transferIndex;
} TransferActionContext;

typedef struct HackRFUSBDriver_IVars {
    IOUSBHostInterface* interface = nullptr;
    bool interfaceOpen = false;

    IOUSBHostPipe* rxPipe = nullptr; /* Endpoint 0x81 */
    IOUSBHostPipe* txPipe = nullptr; /* Endpoint 0x02 */

    IOBufferMemoryDescriptor* rxRingMemory = nullptr;
    IOBufferMemoryDescriptor* txRingMemory = nullptr;
    IOMemoryMap* rxRingMap = nullptr;
    IOMemoryMap* txRingMap = nullptr;
    uint8_t* rxRingBytes = nullptr;
    uint8_t* txRingBytes = nullptr;

    IOBufferMemoryDescriptor* rxTransferBuffer[HACKRFDK_TRANSFER_COUNT] = {};
    IOBufferMemoryDescriptor* txTransferBuffer[HACKRFDK_TRANSFER_COUNT] = {};
    IOMemoryMap* rxTransferMap[HACKRFDK_TRANSFER_COUNT] = {};
    IOMemoryMap* txTransferMap[HACKRFDK_TRANSFER_COUNT] = {};
    uint8_t* rxTransferBytes[HACKRFDK_TRANSFER_COUNT] = {};
    uint8_t* txTransferBytes[HACKRFDK_TRANSFER_COUNT] = {};
    OSAction* rxTransferAction[HACKRFDK_TRANSFER_COUNT] = {};
    OSAction* txTransferAction[HACKRFDK_TRANSFER_COUNT] = {};

    bool opened = false;
    bool rxRunning = false;
    bool txRunning = false;

    uint64_t freqHz = 0u;
    uint32_t sampleRateHz = 0u;
    uint32_t sampleRateDivider = 0u;
    uint32_t lnaGainDb = 0u;
    uint32_t vgaGainDb = 0u;
    uint32_t txvgaGainDb = 0u;
    bool ampEnabled = false;
    bool antennaEnabled = false;

    uint64_t rxBytesWritten = 0u;
    uint64_t txBytesRead = 0u;
} HackRFUSBDriver_IVars;

typedef enum ExternalMethodType {
    kMethodOpen = HACKRFDK_METHOD_OPEN,
    kMethodClose = HACKRFDK_METHOD_CLOSE,
    kMethodSetFreq = HACKRFDK_METHOD_SET_FREQ,
    kMethodSetSampleRate = HACKRFDK_METHOD_SET_SAMPLE_RATE,
    kMethodSetLNAGain = HACKRFDK_METHOD_SET_LNA_GAIN,
    kMethodSetVGAGain = HACKRFDK_METHOD_SET_VGA_GAIN,
    kMethodSetTXVGAGain = HACKRFDK_METHOD_SET_TXVGA_GAIN,
    kMethodSetAmpEnable = HACKRFDK_METHOD_SET_AMP_ENABLE,
    kMethodSetAntennaEnable = HACKRFDK_METHOD_SET_ANTENNA_ENABLE,
    kMethodStartRX = HACKRFDK_METHOD_START_RX,
    kMethodStopRX = HACKRFDK_METHOD_STOP_RX,
    kMethodStartTX = HACKRFDK_METHOD_START_TX,
    kMethodStopTX = HACKRFDK_METHOD_STOP_TX,
    kMethodGetStats = HACKRFDK_METHOD_GET_STATS,
} ExternalMethodType;

static IOUserClientMethodDispatch gHackRFExternalDispatch[HACKRFDK_METHOD_COUNT] = {
    [kMethodOpen] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticOpen,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodClose] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticClose,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetFreq] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetFreq,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetSampleRate] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetSampleRate,
        .checkCompletionExists = false,
        .checkScalarInputCount = 2,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetLNAGain] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetLNAGain,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetVGAGain] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetVGAGain,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetTXVGAGain] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetTXVGAGain,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetAmpEnable] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetAmpEnable,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodSetAntennaEnable] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticSetAntennaEnable,
        .checkCompletionExists = false,
        .checkScalarInputCount = 1,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodStartRX] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticStartRX,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodStopRX] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticStopRX,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodStartTX] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticStartTX,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodStopTX] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticStopTX,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = 0,
        .checkStructureOutputSize = 0,
    },
    [kMethodGetStats] = {
        .function = (IOUserClientMethodFunction)&HackRFUserClient::StaticGetStats,
        .checkCompletionExists = false,
        .checkScalarInputCount = 0,
        .checkStructureInputSize = 0,
        .checkScalarOutputCount = kHackRFStatsScalarCount,
        .checkStructureOutputSize = 0,
    },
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
        return HACKRFDK_TRANSFER_COUNT;
    }

    TransferActionContext* context = reinterpret_cast<TransferActionContext*>(action->GetReference());
    if (context == nullptr) {
        return HACKRFDK_TRANSFER_COUNT;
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

static void SnapshotStats(const HackRFUSBDriver_IVars* ivars, hackrfdk_stream_stats_t* outStats) {
    if (outStats == nullptr) {
        return;
    }

    memset(outStats, 0, sizeof(*outStats));
    if (ivars == nullptr) {
        return;
    }

    outStats->rx_bytes_written = ivars->rxBytesWritten;
    outStats->tx_bytes_read = ivars->txBytesRead;

    if (ivars->rxRingBytes != nullptr) {
        const hackrfdk_ring_layout_t* rxRing = reinterpret_cast<const hackrfdk_ring_layout_t*>(ivars->rxRingBytes);
        outStats->rx_dropped_bytes = atomic_load_explicit(&rxRing->dropped_bytes, memory_order_relaxed);
        outStats->rx_overrun_events = atomic_load_explicit(&rxRing->overrun_events, memory_order_relaxed);
    }

    if (ivars->txRingBytes != nullptr) {
        const hackrfdk_ring_layout_t* txRing = reinterpret_cast<const hackrfdk_ring_layout_t*>(ivars->txRingBytes);
        outStats->tx_underrun_events = atomic_load_explicit(&txRing->underrun_events, memory_order_relaxed);
    }
}

static kern_return_t ReleaseTransportResources(HackRFUSBDriver* owner, HackRFUSBDriver_IVars* ivars) {
    if (owner == nullptr || ivars == nullptr) {
        return kIOReturnSuccess;
    }
    kern_return_t status = kIOReturnSuccess;

    if (ivars->rxPipe != nullptr) {
        RecordError(&status, ivars->rxPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr));
    }
    if (ivars->txPipe != nullptr) {
        RecordError(&status, ivars->txPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr));
    }

    if (ivars->interfaceOpen && ivars->interface != nullptr) {
        RecordError(&status, ivars->interface->AbortDeviceRequests(kIOUSBAbortSynchronous, kIOReturnAborted));
    }

    for (uint32_t i = 0u; i < HACKRFDK_TRANSFER_COUNT; ++i) {
        ReleaseObject(ivars->rxTransferAction[i]);
        ReleaseObject(ivars->txTransferAction[i]);

        ivars->rxTransferBytes[i] = nullptr;
        ivars->txTransferBytes[i] = nullptr;
        ReleaseObject(ivars->rxTransferMap[i]);
        ReleaseObject(ivars->txTransferMap[i]);
        ReleaseObject(ivars->rxTransferBuffer[i]);
        ReleaseObject(ivars->txTransferBuffer[i]);
    }

    ivars->rxRingBytes = nullptr;
    ivars->txRingBytes = nullptr;
    ReleaseObject(ivars->rxRingMap);
    ReleaseObject(ivars->txRingMap);
    ReleaseObject(ivars->rxRingMemory);
    ReleaseObject(ivars->txRingMemory);

    ReleaseObject(ivars->rxPipe);
    ReleaseObject(ivars->txPipe);

    if (ivars->interfaceOpen && ivars->interface != nullptr) {
        RecordError(&status, ivars->interface->Close(owner, 0u));
    }
    ivars->interfaceOpen = false;

    ivars->opened = false;
    ivars->rxRunning = false;
    ivars->txRunning = false;

    return status;
}

static kern_return_t AllocateRingResources(HackRFUSBDriver_IVars* ivars) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }

    size_t ringBytes = hackrfdk_ring_required_bytes(kHackRFRingCapacityBytes);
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

    ret = IOBufferMemoryDescriptor::Create(
        kIOMemoryDirectionInOut,
        static_cast<uint64_t>(ringBytes),
        0u,
        &ivars->txRingMemory);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = ivars->txRingMemory->SetLength(static_cast<uint64_t>(ringBytes));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ret = CreateWritableMapping(ivars->txRingMemory, &ivars->txRingMap, &ivars->txRingBytes);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    hackrfdk_ring_init(ivars->rxRingBytes, kHackRFRingCapacityBytes);
    hackrfdk_ring_init(ivars->txRingBytes, kHackRFRingCapacityBytes);
    return kIOReturnSuccess;
}

static kern_return_t AllocateTransferResources(HackRFUSBDriver* driver, HackRFUSBDriver_IVars* ivars) {
    if (driver == nullptr || ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (ivars->interface == nullptr || !ivars->interfaceOpen) {
        return kIOReturnNotOpen;
    }

    for (uint32_t i = 0u; i < HACKRFDK_TRANSFER_COUNT; ++i) {
        kern_return_t ret = ivars->interface->CreateIOBuffer(
            kIOMemoryDirectionIn,
            HACKRFDK_TRANSFER_BUFFER_SIZE,
            &ivars->rxTransferBuffer[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = ivars->rxTransferBuffer[i]->SetLength(HACKRFDK_TRANSFER_BUFFER_SIZE);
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

        TransferActionContext* rxContext = reinterpret_cast<TransferActionContext*>(ivars->rxTransferAction[i]->GetReference());
        if (rxContext == nullptr) {
            return kIOReturnNoMemory;
        }
        rxContext->transferIndex = i;

        ret = ivars->interface->CreateIOBuffer(
            kIOMemoryDirectionOut,
            HACKRFDK_TRANSFER_BUFFER_SIZE,
            &ivars->txTransferBuffer[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = ivars->txTransferBuffer[i]->SetLength(HACKRFDK_TRANSFER_BUFFER_SIZE);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = CreateWritableMapping(
            ivars->txTransferBuffer[i],
            &ivars->txTransferMap[i],
            &ivars->txTransferBytes[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        ret = driver->CreateActionCompleteTx(sizeof(TransferActionContext), &ivars->txTransferAction[i]);
        if (ret != kIOReturnSuccess) {
            return ret;
        }

        TransferActionContext* txContext = reinterpret_cast<TransferActionContext*>(ivars->txTransferAction[i]->GetReference());
        if (txContext == nullptr) {
            return kIOReturnNoMemory;
        }
        txContext->transferIndex = i;
    }

    return kIOReturnSuccess;
}

static kern_return_t PrepareTransportResources(HackRFUSBDriver* driver, HackRFUSBDriver_IVars* ivars) {
    if (driver == nullptr || ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (ivars->interface == nullptr) {
        return kIOReturnNoDevice;
    }

    if (ivars->interfaceOpen &&
        ivars->rxPipe != nullptr &&
        ivars->txPipe != nullptr &&
        ivars->rxRingBytes != nullptr &&
        ivars->txRingBytes != nullptr) {
        return kIOReturnSuccess;
    }

    if (ivars->interfaceOpen || ivars->rxPipe != nullptr || ivars->txPipe != nullptr ||
        ivars->rxRingMemory != nullptr || ivars->txRingMemory != nullptr) {
        (void)ReleaseTransportResources(driver, ivars);
    }

    kern_return_t ret = ivars->interface->Open(driver, 0u, nullptr);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    ivars->interfaceOpen = true;

    ret = ivars->interface->CopyPipe(HACKRFDK_RX_ENDPOINT, &ivars->rxPipe);
    if (ret != kIOReturnSuccess) {
        (void)ReleaseTransportResources(driver, ivars);
        return ret;
    }

    ret = ivars->interface->CopyPipe(HACKRFDK_TX_ENDPOINT, &ivars->txPipe);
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

static kern_return_t QueueRXTransfer(HackRFUSBDriver_IVars* ivars, uint32_t transferIndex) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (!ivars->rxRunning) {
        return kIOReturnSuccess;
    }
    if (transferIndex >= HACKRFDK_TRANSFER_COUNT) {
        return kIOReturnBadArgument;
    }
    if (ivars->rxPipe == nullptr || ivars->rxTransferBuffer[transferIndex] == nullptr ||
        ivars->rxTransferAction[transferIndex] == nullptr) {
        return kIOReturnNotReady;
    }

    kern_return_t ret = ivars->rxTransferBuffer[transferIndex]->SetLength(HACKRFDK_TRANSFER_BUFFER_SIZE);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    return ivars->rxPipe->AsyncIO(
        ivars->rxTransferBuffer[transferIndex],
        HACKRFDK_TRANSFER_BUFFER_SIZE,
        ivars->rxTransferAction[transferIndex],
        0u);
}

static kern_return_t QueueTXTransfer(HackRFUSBDriver_IVars* ivars, uint32_t transferIndex) {
    if (ivars == nullptr) {
        return kIOReturnBadArgument;
    }
    if (!ivars->txRunning) {
        return kIOReturnSuccess;
    }
    if (transferIndex >= HACKRFDK_TRANSFER_COUNT) {
        return kIOReturnBadArgument;
    }
    if (ivars->txPipe == nullptr || ivars->txTransferBuffer[transferIndex] == nullptr ||
        ivars->txTransferAction[transferIndex] == nullptr || ivars->txTransferBytes[transferIndex] == nullptr) {
        return kIOReturnNotReady;
    }

    size_t pulled = hackrfdk_ring_read(
        ivars->txRingBytes,
        ivars->txTransferBytes[transferIndex],
        HACKRFDK_TRANSFER_BUFFER_SIZE);

    uint32_t submitLength = static_cast<uint32_t>(pulled);
    if (submitLength == 0u) {
        submitLength = kHackRFBulkPacketBytes;
    } else if ((submitLength % kHackRFBulkPacketBytes) != 0u) {
        submitLength = (submitLength + (kHackRFBulkPacketBytes - 1u)) & ~(kHackRFBulkPacketBytes - 1u);
        if (submitLength > HACKRFDK_TRANSFER_BUFFER_SIZE) {
            submitLength = HACKRFDK_TRANSFER_BUFFER_SIZE;
        }
    }

    if (submitLength > pulled) {
        memset(ivars->txTransferBytes[transferIndex] + pulled, 0, static_cast<size_t>(submitLength) - pulled);
    }

    ivars->txBytesRead += static_cast<uint64_t>(pulled);

    kern_return_t ret = ivars->txTransferBuffer[transferIndex]->SetLength(submitLength);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    return ivars->txPipe->AsyncIO(
        ivars->txTransferBuffer[transferIndex],
        submitLength,
        ivars->txTransferAction[transferIndex],
        0u);
}

static kern_return_t IssueVendorRequest(
    HackRFUSBDriver_IVars* ivars,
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
        kHackRFControlTimeoutMs);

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

static kern_return_t SetTransceiverMode(HackRFUSBDriver_IVars* ivars, uint16_t mode) {
    return IssueVendorRequest(
        ivars,
        false,
        HACKRFDK_VENDOR_REQUEST_SET_TRANSCEIVER_MODE,
        mode,
        0u,
        nullptr,
        0u);
}

bool HackRFUSBDriver::init(void) {
    if (!super::init()) {
        return false;
    }

    ivars = IONewZero(HackRFUSBDriver_IVars, 1);
    if (ivars == nullptr) {
        return false;
    }
    return true;
}

kern_return_t HackRFUSBDriver::Start(IOService* provider) {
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
    ivars->txRunning = false;
    ivars->rxBytesWritten = 0u;
    ivars->txBytesRead = 0u;

    return RegisterService();
}

kern_return_t HackRFUSBDriver::Stop(IOService* provider) {
    (void)StopRX();
    (void)StopTX();
    (void)CloseDevice();
    return Stop(provider, SUPERDISPATCH);
}

void HackRFUSBDriver::free(void) {
    if (ivars != nullptr) {
        (void)ReleaseTransportResources(this, ivars);
        IOSafeDeleteNULL(ivars, HackRFUSBDriver_IVars, 1);
    }
    super::free();
}

kern_return_t HackRFUSBDriver::NewUserClient(uint32_t type, IOUserClient** userClient) {
    (void)type;
    return Create(this, "UserClientProperties", userClient);
}

kern_return_t HackRFUSBDriver::OpenDevice(void) {
    if (ivars->opened) {
        return kIOReturnSuccess;
    }

    kern_return_t ret = PrepareTransportResources(this, ivars);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    hackrfdk_ring_init(ivars->rxRingBytes, kHackRFRingCapacityBytes);
    hackrfdk_ring_init(ivars->txRingBytes, kHackRFRingCapacityBytes);
    ivars->rxBytesWritten = 0u;
    ivars->txBytesRead = 0u;

    ret = SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_OFF);
    if (ret != kIOReturnSuccess) {
        (void)ReleaseTransportResources(this, ivars);
        return ret;
    }

    ivars->opened = true;
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::CloseDevice(void) {
    if (!ivars->opened) {
        return ReleaseTransportResources(this, ivars);
    }

    kern_return_t ret = kIOReturnSuccess;

    RecordError(&ret, StopRX());
    RecordError(&ret, StopTX());

    if (ivars->interfaceOpen) {
        RecordError(&ret, SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_OFF));
    }

    ivars->opened = false;
    RecordError(&ret, ReleaseTransportResources(this, ivars));
    return ret;
}

kern_return_t HackRFUSBDriver::SetFreq(uint64_t freqHz) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    hackrfdk_set_freq_params_le_t payload = {};
    if (!hackrfdk_encode_set_freq(freqHz, &payload)) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = IssueVendorRequest(
        ivars,
        false,
        HACKRFDK_VENDOR_REQUEST_SET_FREQ,
        0u,
        0u,
        &payload,
        static_cast<uint16_t>(sizeof(payload)));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->freqHz = freqHz;
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::SetSampleRate(uint32_t freqHz, uint32_t divider) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    hackrfdk_set_sample_rate_params_le_t payload = {};
    if (!hackrfdk_encode_set_sample_rate(freqHz, divider, &payload)) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = IssueVendorRequest(
        ivars,
        false,
        HACKRFDK_VENDOR_REQUEST_SAMPLE_RATE_SET,
        0u,
        0u,
        &payload,
        static_cast<uint16_t>(sizeof(payload)));
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->sampleRateHz = freqHz;
    ivars->sampleRateDivider = divider;
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::SetLNAGain(uint32_t gainDb) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    uint8_t retval = 0u;
    uint32_t normalized = hackrfdk_normalize_lna_gain(gainDb);
    kern_return_t ret = IssueVendorRequest(
        ivars,
        true,
        HACKRFDK_VENDOR_REQUEST_SET_LNA_GAIN,
        0u,
        static_cast<uint16_t>(normalized),
        &retval,
        1u);
    if (ret != kIOReturnSuccess || retval == 0u) {
        return kIOReturnIOError;
    }

    ivars->lnaGainDb = normalized;
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::SetVGAGain(uint32_t gainDb) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    uint8_t retval = 0u;
    uint32_t normalized = hackrfdk_normalize_vga_gain(gainDb);
    kern_return_t ret = IssueVendorRequest(
        ivars,
        true,
        HACKRFDK_VENDOR_REQUEST_SET_VGA_GAIN,
        0u,
        static_cast<uint16_t>(normalized),
        &retval,
        1u);
    if (ret != kIOReturnSuccess || retval == 0u) {
        return kIOReturnIOError;
    }

    ivars->vgaGainDb = normalized;
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::SetTXVGAGain(uint32_t gainDb) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    uint8_t retval = 0u;
    uint32_t normalized = hackrfdk_normalize_txvga_gain(gainDb);
    kern_return_t ret = IssueVendorRequest(
        ivars,
        true,
        HACKRFDK_VENDOR_REQUEST_SET_TXVGA_GAIN,
        0u,
        static_cast<uint16_t>(normalized),
        &retval,
        1u);
    if (ret != kIOReturnSuccess || retval == 0u) {
        return kIOReturnIOError;
    }

    ivars->txvgaGainDb = normalized;
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::SetAmpEnable(uint32_t enabled) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    kern_return_t ret = IssueVendorRequest(
        ivars,
        false,
        HACKRFDK_VENDOR_REQUEST_AMP_ENABLE,
        enabled ? 1u : 0u,
        0u,
        nullptr,
        0u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->ampEnabled = (enabled != 0u);
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::SetAntennaEnable(uint32_t enabled) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }

    kern_return_t ret = IssueVendorRequest(
        ivars,
        false,
        HACKRFDK_VENDOR_REQUEST_ANTENNA_ENABLE,
        enabled ? 1u : 0u,
        0u,
        nullptr,
        0u);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->antennaEnabled = (enabled != 0u);
    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::StartRX(void) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (ivars->txRunning) {
        return kIOReturnBusy;
    }
    if (ivars->rxRunning) {
        return kIOReturnSuccess;
    }

    hackrfdk_ring_init(ivars->rxRingBytes, kHackRFRingCapacityBytes);

    kern_return_t ret = SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_RECEIVE);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->rxRunning = true;
    for (uint32_t i = 0u; i < HACKRFDK_TRANSFER_COUNT; ++i) {
        ret = QueueRXTransfer(ivars, i);
        if (ret != kIOReturnSuccess) {
            ivars->rxRunning = false;
            (void)ivars->rxPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr);
            (void)SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_OFF);
            return ret;
        }
    }

    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::StopRX(void) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (!ivars->rxRunning) {
        return kIOReturnSuccess;
    }

    ivars->rxRunning = false;

    kern_return_t ret = kIOReturnSuccess;
    if (ivars->rxPipe != nullptr) {
        RecordError(&ret, ivars->rxPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr));
    }
    if (!ivars->txRunning) {
        RecordError(&ret, SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_OFF));
    }

    return ret;
}

kern_return_t HackRFUSBDriver::StartTX(void) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (ivars->rxRunning) {
        return kIOReturnBusy;
    }
    if (ivars->txRunning) {
        return kIOReturnSuccess;
    }

    hackrfdk_ring_init(ivars->txRingBytes, kHackRFRingCapacityBytes);

    kern_return_t ret = SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_TRANSMIT);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->txRunning = true;
    for (uint32_t i = 0u; i < HACKRFDK_TRANSFER_COUNT; ++i) {
        ret = QueueTXTransfer(ivars, i);
        if (ret != kIOReturnSuccess) {
            ivars->txRunning = false;
            (void)ivars->txPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr);
            (void)SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_OFF);
            return ret;
        }
    }

    return kIOReturnSuccess;
}

kern_return_t HackRFUSBDriver::StopTX(void) {
    if (!ivars->opened) {
        return kIOReturnNotOpen;
    }
    if (!ivars->txRunning) {
        return kIOReturnSuccess;
    }

    ivars->txRunning = false;

    kern_return_t ret = kIOReturnSuccess;
    if (ivars->txPipe != nullptr) {
        RecordError(&ret, ivars->txPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, nullptr));
    }
    if (!ivars->rxRunning) {
        RecordError(&ret, SetTransceiverMode(ivars, HACKRFDK_TRANSCEIVER_MODE_OFF));
    }

    return ret;
}

kern_return_t HackRFUSBDriver::GetStatsScalar(uint64_t* scalarOutput, uint32_t scalarOutputCount) {
    if (scalarOutput == nullptr || scalarOutputCount < kHackRFStatsScalarCount) {
        return kIOReturnBadArgument;
    }

    hackrfdk_stream_stats_t stats = {};
    SnapshotStats(ivars, &stats);

    scalarOutput[0] = stats.rx_bytes_written;
    scalarOutput[1] = stats.rx_dropped_bytes;
    scalarOutput[2] = stats.rx_overrun_events;
    scalarOutput[3] = stats.tx_bytes_read;
    scalarOutput[4] = stats.tx_underrun_events;
    return kIOReturnSuccess;
}

void HackRFUSBDriver::CompleteRx(
    OSAction* action,
    IOReturn status,
    uint32_t actualByteCount,
    uint64_t completionTimestamp) {
    (void)completionTimestamp;

    if (ivars == nullptr) {
        return;
    }

    uint32_t transferIndex = GetTransferIndex(action);
    if (transferIndex >= HACKRFDK_TRANSFER_COUNT) {
        return;
    }

    if (status == kIOReturnSuccess && actualByteCount > 0u && ivars->rxRingBytes != nullptr &&
        ivars->rxTransferBytes[transferIndex] != nullptr) {
        size_t written = hackrfdk_ring_write(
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

void HackRFUSBDriver::CompleteTx(
    OSAction* action,
    IOReturn status,
    uint32_t actualByteCount,
    uint64_t completionTimestamp) {
    (void)actualByteCount;
    (void)completionTimestamp;

    if (ivars == nullptr) {
        return;
    }

    uint32_t transferIndex = GetTransferIndex(action);
    if (transferIndex >= HACKRFDK_TRANSFER_COUNT) {
        return;
    }

    if (!ivars->txRunning || IsStopStatus(status)) {
        return;
    }

    if (status != kIOReturnSuccess) {
        Log("TX completion status=0x%x idx=%u", status, transferIndex);
    }

    kern_return_t ret = QueueTXTransfer(ivars, transferIndex);
    if (ret != kIOReturnSuccess) {
        Log("TX queue failed status=0x%x idx=%u", ret, transferIndex);
        ivars->txRunning = false;
    }
}

IOMemoryDescriptor* HackRFUSBDriver::CopyMappedMemory(uint64_t type) {
    if (type == HACKRFDK_MEMORY_TYPE_RX_RING) {
        return ivars->rxRingMemory;
    }
    if (type == HACKRFDK_MEMORY_TYPE_TX_RING) {
        return ivars->txRingMemory;
    }
    return nullptr;
}

bool HackRFUserClient::init(void) {
    return super::init();
}

kern_return_t HackRFUserClient::Start(IOService* provider) {
    return Start(provider, SUPERDISPATCH);
}

kern_return_t HackRFUserClient::Stop(IOService* provider) {
    return Stop(provider, SUPERDISPATCH);
}

void HackRFUserClient::free(void) {
    super::free();
}

kern_return_t HackRFUserClient::ExternalMethod(
    uint64_t selector,
    IOUserClientMethodArguments* arguments,
    const IOUserClientMethodDispatch* dispatch,
    OSObject* target,
    void* reference) {
    if (selector >= HACKRFDK_METHOD_COUNT) {
        return kIOReturnBadArgument;
    }

    dispatch = &gHackRFExternalDispatch[selector];
    if (dispatch == nullptr || dispatch->function == nullptr) {
        return kIOReturnUnsupported;
    }
    if (target == nullptr) {
        target = this;
    }

    return super::ExternalMethod(selector, arguments, dispatch, target, reference);
}

kern_return_t HackRFUserClient::CopyClientMemoryForType(
    uint64_t type,
    uint64_t* options,
    IOMemoryDescriptor** memory) {
    HackRFUSBDriver* driver = OSDynamicCast(HackRFUSBDriver, GetProvider());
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

static HackRFUSBDriver* DriverFromTarget(OSObject* target) {
    HackRFUserClient* client = OSDynamicCast(HackRFUserClient, target);
    if (client == nullptr) {
        return nullptr;
    }
    return OSDynamicCast(HackRFUSBDriver, client->GetProvider());
}

kern_return_t HackRFUserClient::StaticOpen(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->OpenDevice() : kIOReturnBadArgument;
}

kern_return_t HackRFUserClient::StaticClose(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->CloseDevice() : kIOReturnBadArgument;
}

kern_return_t HackRFUserClient::StaticSetFreq(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetFreq(arguments->scalarInput[0]);
}

kern_return_t HackRFUserClient::StaticSetSampleRate(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetSampleRate(
        static_cast<uint32_t>(arguments->scalarInput[0]),
        static_cast<uint32_t>(arguments->scalarInput[1]));
}

kern_return_t HackRFUserClient::StaticSetLNAGain(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetLNAGain(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t HackRFUserClient::StaticSetVGAGain(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetVGAGain(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t HackRFUserClient::StaticSetTXVGAGain(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetTXVGAGain(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t HackRFUserClient::StaticSetAmpEnable(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetAmpEnable(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t HackRFUserClient::StaticSetAntennaEnable(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr) {
        return kIOReturnBadArgument;
    }
    return driver->SetAntennaEnable(static_cast<uint32_t>(arguments->scalarInput[0]));
}

kern_return_t HackRFUserClient::StaticStartRX(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->StartRX() : kIOReturnBadArgument;
}

kern_return_t HackRFUserClient::StaticStopRX(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->StopRX() : kIOReturnBadArgument;
}

kern_return_t HackRFUserClient::StaticStartTX(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->StartTX() : kIOReturnBadArgument;
}

kern_return_t HackRFUserClient::StaticStopTX(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;
    (void)arguments;
    HackRFUSBDriver* driver = DriverFromTarget(target);
    return (driver != nullptr) ? driver->StopTX() : kIOReturnBadArgument;
}

kern_return_t HackRFUserClient::StaticGetStats(
    OSObject* target,
    void* reference,
    IOUserClientMethodArguments* arguments) {
    (void)reference;

    HackRFUSBDriver* driver = DriverFromTarget(target);
    if (driver == nullptr || arguments == nullptr || arguments->scalarOutput == nullptr ||
        arguments->scalarOutputCount < kHackRFStatsScalarCount) {
        return kIOReturnBadArgument;
    }

    kern_return_t ret = driver->GetStatsScalar(arguments->scalarOutput, arguments->scalarOutputCount);
    if (ret != kIOReturnSuccess) {
        return ret;
    }
    arguments->scalarOutputCount = kHackRFStatsScalarCount;
    return ret;
}
