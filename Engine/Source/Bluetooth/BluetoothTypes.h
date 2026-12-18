#pragma once

#include <stdint.h>
#include <string>
#include <vector>

// Bluetooth Low Energy scanning. See .llm/Bluetooth.md.

enum class BluetoothState : uint8_t
{
    Unknown,        // Not asked yet, or the answer has not arrived.
    Unsupported,    // No Bluetooth LE radio, or no backend on this platform.
    Unauthorized,   // The user or the OS refused the permission.
    PoweredOff,     // The radio is there but switched off.
    Ready,          // Scanning can start.

    Count
};

static const int32_t  BLUETOOTH_NO_TX_POWER   = 127;
static const uint16_t BLUETOOTH_NO_COMPANY_ID = 0xFFFF;

struct BluetoothServiceData
{
    // Lower case. A UUID on the Bluetooth base is shortened to 4 hex digits
    // ("feaa"), anything else is the full 36 character form.
    std::string          mUuid;
    std::vector<uint8_t> mData;
};

// One advertisement (or scan response) as it came off the radio.
struct BluetoothAdvert
{
    // "AA:BB:CC:DD:EE:FF" on Windows and Android. Apple platforms hide the
    // address and give a per-device UUID string instead. Trackers rotate their
    // address, so never treat the id as a permanent identity.
    std::string mId;
    std::string mName;
    int32_t     mRssi        = -127;
    int32_t     mTxPower     = BLUETOOTH_NO_TX_POWER;
    bool        mConnectable = false;

    // The first manufacturer specific section, without its two id bytes.
    uint16_t             mCompanyId = BLUETOOTH_NO_COMPANY_ID;
    std::vector<uint8_t> mManufacturerData;

    std::vector<BluetoothServiceData> mServiceData;
    std::vector<std::string>          mServiceUuids;
};

struct BluetoothScanConfig
{
    // Active scans also ask each device for its scan response (usually the
    // name). Costs a little more power on both sides.
    bool mActive = true;
};
