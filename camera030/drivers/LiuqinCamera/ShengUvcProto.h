// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-kernel UVC 1.1 Bulk-IN protocol descriptors and packet helpers for sheng.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace sheng_uvc {

// Match the Liuqin camera capture indices, independently of USB port order.
constexpr uint32_t kCamRear  = 1u; // S5KJN1 / CSIPHY3
constexpr uint32_t kCamFront = 0u; // IMX596 / CSIPHY2
constexpr uint32_t kCamCount = 2u;

constexpr uint16_t kUsbVendorId      = 0x2717u; // Xiaomi
constexpr uint16_t kUsbProductFront  = 0x8474u;
constexpr uint16_t kUsbProductRear   = 0x8475u;

constexpr uint32_t kFrameWidth       = 1280u;
constexpr uint32_t kFrameHeight      = 720u;
constexpr uint32_t kFrameBytes       = kFrameWidth * kFrameHeight * 2u; // 1,843,200 B YUY2
constexpr uint32_t kFullBytes=1920u*1080u*2u;
constexpr uint32_t kFullInterval=833333u; // 12 fps, 398.13 Mbit/s YUY2
constexpr uint32_t kMaxPayloadBytes  = 65536u;
constexpr uint32_t kFrameInterval100 = 333333u;   // 30 fps in 100 ns units
constexpr uint32_t kClockHz          = 48000000u; // 48 MHz UVC clock
constexpr uint32_t kHeaderBytes      = 12u;

struct __attribute__((packed)) UsbSetupPacket {
    uint8_t  bmRequestType;
    uint8_t  bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
};
static_assert(sizeof(UsbSetupPacket) == 8, "USB setup packet size");

struct __attribute__((packed)) UvcProbeCommit {
    uint16_t bmHint;
    uint8_t  bFormatIndex;
    uint8_t  bFrameIndex;
    uint32_t dwFrameInterval;
    uint16_t wKeyFrameRate;
    uint16_t wPFrameRate;
    uint16_t wCompQuality;
    uint16_t wCompWindowSize;
    uint16_t wDelay;
    uint32_t dwMaxVideoFrameSize;
    uint32_t dwMaxPayloadTransferSize;
    // UVC 1.1 optional extra 8 bytes (34 bytes total)
    uint32_t dwClockFrequency;
    uint8_t  bmFramingInfo;
    uint8_t  bPreferedVersion;
    uint8_t  bMinVersion;
    uint8_t  bMaxVersion;
};
static_assert(sizeof(UvcProbeCommit) == 34, "UVC 1.1 Probe/Commit struct size");

// Standard USB 2.0 Device Descriptor template (idProduct patched per camera).
inline constexpr uint8_t kDeviceDescTemplate[18] = {
    18,         // bLength
    0x01,       // bDescriptorType = DEVICE
    0x00, 0x02, // bcdUSB = 2.00
    0xEF,       // bDeviceClass = Misc (IAD)
    0x02,       // bDeviceSubClass = Common
    0x01,       // bDeviceProtocol = IAD
    64,         // bMaxPacketSize0
    0x17, 0x27, // idVendor = 0x2717 (Xiaomi)
    0x75, 0x84, // idProduct = 0x8475 (Rear) / 0x8474 (Front)
    0x00, 0x01, // bcdDevice = 1.00
    1,          // iManufacturer
    2,          // iProduct
    3,          // iSerialNumber
    1,          // bNumConfigurations
};

inline constexpr uint8_t kDeviceQualDesc[10] = {
    10, 0x06, 0x00, 0x02, 0xEF, 0x02, 0x01, 64, 1, 0
};

// UVC 1.1, one YUY2 format, two discrete frame sizes. Bulk IN.
inline constexpr uint8_t kConfigDesc[212] = {
    // Configuration Descriptor (9)
    9, 0x02, 212, 0,
    2,          // bNumInterfaces
    1,          // bConfigurationValue
    0,          // iConfiguration
    0x80,       // bmAttributes (bus powered)
    250,        // bMaxPower (500 mA)

    // Interface Association Descriptor (8)
    8, 0x0B,
    0,          // bFirstInterface
    2,          // bInterfaceCount
    0x0E,       // bFunctionClass = CC_VIDEO
    0x03,       // bFunctionSubClass = SC_VIDEO_INTERFACE_COLLECTION
    0x00,       // bFunctionProtocol
    2,          // iFunction

    // --- Interface 0: VideoControl (VC) ---
    9, 0x04, 0, 0, 1, 0x0E, 0x01, 0x00, 2,

    // CS_INTERFACE: VC_HEADER (13), wTotalLength = 51 (0x0033)
    13, 0x24, 0x01,
    0x10, 0x01,             // bcdUVC = 1.10
    51, 0x00,               // wTotalLength = 51
    0x00, 0x6C, 0xDC, 0x02, // dwClockFrequency = 48,000,000 Hz
    1,                      // bInCollection
    1,                      // baInterfaceNr(1) = 1

    // CS_INTERFACE: VC_INPUT_TERMINAL (Camera Terminal, 18)
    18, 0x24, 0x02,
    1,          // bTerminalID = 1
    0x01, 0x02, // wTerminalType = ITT_CAMERA (0x0201)
    0,          // bAssocTerminal
    0,          // iTerminal
    0x00, 0x00, // wObjectiveFocalLengthMin
    0x00, 0x00, // wObjectiveFocalLengthMax
    0x00, 0x00, // wOcularFocalLength
    3,          // bControlSize
    0x00, 0x00, 0x00,

    // CS_INTERFACE: VC_PROCESSING_UNIT (11)
    11, 0x24, 0x05,
    2,          // bUnitID = 2
    1,          // bSourceID = 1
    0x00, 0x00, // wMaxMultiplier
    2,          // bControlSize
    0x00, 0x00, // bmControls
    0,          // iProcessing

    // CS_INTERFACE: VC_OUTPUT_TERMINAL (9)
    9, 0x24, 0x03,
    3,          // bTerminalID = 3
    0x01, 0x01, // wTerminalType = TT_STREAMING (0x0101)
    0,          // bAssocTerminal
    2,          // bSourceID = 2
    0,          // iTerminal

    // Standard Interrupt-IN Endpoint Descriptor EP 0x82 (7)
    7, 0x05, 0x82, 0x03, 16, 0x00, 8,

    // CS_ENDPOINT: EP_INTERRUPT (5)
    5, 0x25, 0x03, 16, 0x00,

    // --- Interface 1: VideoStreaming (VS) Bulk-IN ---
    9, 0x04, 1, 0, 1, 0x0E, 0x02, 0x00, 0,

    // CS_INTERFACE: VS_INPUT_HEADER (14), wTotalLength = 107 (0x006B)
    14, 0x24, 0x01,
    1,          // bNumFormats = 1
    107, 0x00,  // wTotalLength = 107
    0x81,       // bEndpointAddress = 0x81 (Bulk-IN)
    0x00,       // bmInfo
    3,          // bTerminalLink = 3
    0x00,       // bStillCaptureMethod
    0x00,       // bTriggerSupport
    0x00,       // bTriggerUsage
    1,          // bControlSize
    0x00,       // bmaControls(1)

    // CS_INTERFACE: VS_FORMAT_UNCOMPRESSED YUY2 (27)
    27, 0x24, 0x04,
    1,          // bFormatIndex = 1
    2,          // bNumFrameDescriptors = 2
    // GUID YUY2: 32595559-0000-0010-8000-00AA00389B71
    0x59, 0x55, 0x59, 0x32, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
    16,         // bBitsPerPixel = 16
    1,          // bDefaultFrameIndex = 1
    16, 9,      // bAspectRatioX, bAspectRatioY
    0x00,       // bmInterlaceFlags
    0x00,       // bCopyProtect

    // CS_INTERFACE: VS_FRAME_UNCOMPRESSED 1280x720 @ 30fps (30)
    30, 0x24, 0x05,
    1,                      // bFrameIndex = 1
    0x00,                   // bmCapabilities
    0x00, 0x05,             // wWidth = 1280 (0x0500)
    0xD0, 0x02,             // wHeight = 720 (0x02D0)
    0x00, 0x00, 0x5E, 0x1A, // dwMinBitRate = 442,368,000 bps
    0x00, 0x00, 0x5E, 0x1A, // dwMaxBitRate = 442,368,000 bps
    0x00, 0x20, 0x1C, 0x00, // dwMaxVideoFrameBufferSize = 1,843,200 (0x001C2000)
    0x15, 0x16, 0x05, 0x00, // dwDefaultFrameInterval = 333,333 (0x00051615)
    1,                      // bFrameIntervalType = 1 discrete interval
    0x15, 0x16, 0x05, 0x00, // dwFrameInterval(1) = 333,333

    // VS_FRAME_UNCOMPRESSED, frame 2: 1920x1080 @ 12 fps.
    0x1e, 0x24, 0x05, 0x02, 0x00, 0x80, 0x07, 0x38, 0x04, 0x00,
    0x00, 0xbb, 0x17, 0x00, 0x00, 0xbb, 0x17, 0x00, 0x48, 0x3f,
    0x00, 0x35, 0xb7, 0x0c, 0x00, 0x01, 0x35, 0xb7, 0x0c, 0x00,

    // CS_INTERFACE: VS_COLORFORMAT (6)
    6, 0x24, 0x0D,
    1,          // bColorPrimaries = BT.709 / sRGB
    1,          // bTransferCharacteristics = BT.709
    1,          // bMatrixCoefficients = BT.709

    // Standard Bulk-IN Endpoint Descriptor EP 0x81 (7)
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0x00, // wMaxPacketSize = 512, Bulk
};

inline uint32_t buildDeviceDesc(uint32_t camIdx, uint8_t out[18])
{
    memcpy(out, kDeviceDescTemplate, sizeof(kDeviceDescTemplate));
    const uint16_t pid = (camIdx == kCamFront) ? kUsbProductFront : kUsbProductRear;
    out[10] = static_cast<uint8_t>(pid & 0xffu);
    out[11] = static_cast<uint8_t>(pid >> 8);
    return sizeof(kDeviceDescTemplate);
}

inline uint32_t buildStringDesc(uint8_t idx, uint32_t camIdx, uint8_t *out, uint32_t cap)
{
    if (idx == 0) {
        if (cap < 4) return 0;
        out[0] = 4; out[1] = 0x03; out[2] = 0x09; out[3] = 0x04; // en-US
        return 4;
    }
    const char *s = nullptr;
    if (idx == 1)      s = "Xiaomi";
    else if (idx == 2) s = (camIdx == kCamRear) ? "Xiaomi Pad 6 Pro Rear Camera"
                                                : "Xiaomi Pad 6 Pro Front Camera";
    else if (idx == 3) s = (camIdx == kCamRear) ? "LIUQIN-S5KJN1-REAR"
                                                : "LIUQIN-IMX596-FRONT";
    else return 0;

    const size_t len = strlen(s);
    uint32_t total = static_cast<uint32_t>(2 + len * 2);
    if (total > 254u) total = 254u;
    if (total > cap) total = cap;
    if (total < 2u) return 0;
    out[0] = static_cast<uint8_t>(2 + len * 2);
    out[1] = 0x03;
    for (size_t i = 0; i < len && (2 + i * 2 + 1) < total; ++i) {
        out[2 + i * 2]     = static_cast<uint8_t>(s[i]);
        out[2 + i * 2 + 1] = 0;
    }
    return total;
}

inline UvcProbeCommit defaultProbeCommit(uint8_t index=1)
{
    UvcProbeCommit p{};
    p.bmHint = 1u;
    p.bFormatIndex = 1u;
    p.bFrameIndex = index==2?2u:1u;
    p.dwFrameInterval = index==2?kFullInterval:kFrameInterval100;
    p.wDelay = index==2?83u:33u;
    p.dwMaxVideoFrameSize = index==2?kFullBytes:kFrameBytes;
    p.dwMaxPayloadTransferSize = kMaxPayloadBytes;
    p.dwClockFrequency = kClockHz;
    p.bmFramingInfo = 0x03u; // FID + EOF
    p.bPreferedVersion = 1u;
    p.bMinVersion = 1u;
    p.bMaxVersion = 1u;
    return p;
}

inline uint32_t computeChunkSize(uint32_t frameOff, uint32_t reqLen, bool *isEof, uint32_t frameSize=kFrameBytes)
{
    if (reqLen>kMaxPayloadBytes) reqLen=kMaxPayloadBytes;
    const uint32_t maxChunk = (reqLen > kHeaderBytes) ? (reqLen - kHeaderBytes) : 0u;
    const uint32_t rem = (frameOff < frameSize) ? (frameSize - frameOff) : 0u;
    const uint32_t payload = (rem < maxChunk) ? rem : maxChunk;
    if (isEof) *isEof = (frameOff + payload >= frameSize);
    return payload;
}

inline void buildPayloadHeader(uint8_t hdr[12], uint8_t fid, bool isEof, uint32_t framePts, uint16_t sof)
{
    hdr[0] = static_cast<uint8_t>(kHeaderBytes);
    hdr[1] = static_cast<uint8_t>((fid & 1u) | 0x80u | 0x04u | 0x08u | (isEof ? 0x02u : 0x00u));
    memcpy(hdr + 2, &framePts, 4);
    memcpy(hdr + 6, &framePts, 4);
    memcpy(hdr + 10, &sof, 2);
}

} // namespace sheng_uvc
