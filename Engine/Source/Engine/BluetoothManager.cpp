#include "BluetoothManager.h"

#include "Engine.h"
#include "Clock.h"
#include "Log.h"
#include "Assertion.h"
#include "Datum.h"

#include <string.h>

// A crowded room can produce hundreds of adverts a second. Past this many in
// one frame the rest still update the device table but skip the script call.
static const uint32_t kMaxScriptCallsPerFrame = 256;

BluetoothManager* BluetoothManager::sInstance = nullptr;

void BluetoothManager::Create()
{
    Destroy();
    sInstance = new BluetoothManager();
}

void BluetoothManager::Destroy()
{
    if (sInstance != nullptr)
    {
        delete sInstance;
        sInstance = nullptr;
    }
}

BluetoothManager* BluetoothManager::Get()
{
    return sInstance;
}

BluetoothManager::BluetoothManager()
{
}

BluetoothManager::~BluetoothManager()
{
}

void BluetoothManager::Initialize()
{
    BLE_Initialize();
    mState = BLE_GetState();
}

void BluetoothManager::Shutdown()
{
    BLE_StopScan();
    BLE_Shutdown();
    mDevices.clear();
    mScriptOnAdvert = ScriptFunc();
    mScriptOnState = ScriptFunc();
}

void BluetoothManager::RequestPermission()
{
    BLE_RequestPermission();
}

bool BluetoothManager::StartScan(const BluetoothScanConfig& config)
{
    return BLE_StartScan(config);
}

void BluetoothManager::StopScan()
{
    BLE_StopScan();
}

bool BluetoothManager::IsScanning() const
{
    return BLE_IsScanning();
}

const BluetoothDevice* BluetoothManager::FindDevice(const std::string& id) const
{
    for (uint32_t i = 0; i < mDevices.size(); ++i)
    {
        if (mDevices[i].mAdvert.mId == id)
            return &mDevices[i];
    }
    return nullptr;
}

BluetoothDevice* BluetoothManager::FindDeviceMutable(const std::string& id)
{
    return const_cast<BluetoothDevice*>(FindDevice(id));
}

void BluetoothManager::ClearDevices()
{
    mDevices.clear();
}

uint32_t BluetoothManager::RemoveStaleDevices(float maxAgeSeconds)
{
    const float now = GetAppClock()->GetTime();
    uint32_t removed = 0;

    for (int32_t i = (int32_t)mDevices.size() - 1; i >= 0; --i)
    {
        if (now - mDevices[i].mLastSeen > maxAgeSeconds)
        {
            mDevices.erase(mDevices.begin() + i);
            ++removed;
        }
    }

    return removed;
}

void BluetoothManager::MergeAdvert(BluetoothDevice& device, const BluetoothAdvert& advert)
{
    BluetoothAdvert& dst = device.mAdvert;

    dst.mRssi = advert.mRssi;
    dst.mConnectable = dst.mConnectable || advert.mConnectable;

    if (!advert.mName.empty())
        dst.mName = advert.mName;

    if (advert.mTxPower != BLUETOOTH_NO_TX_POWER)
        dst.mTxPower = advert.mTxPower;

    if (advert.mCompanyId != BLUETOOTH_NO_COMPANY_ID)
    {
        dst.mCompanyId = advert.mCompanyId;
        dst.mManufacturerData = advert.mManufacturerData;
    }

    for (uint32_t i = 0; i < advert.mServiceData.size(); ++i)
    {
        const BluetoothServiceData& src = advert.mServiceData[i];
        bool found = false;
        for (uint32_t j = 0; j < dst.mServiceData.size(); ++j)
        {
            if (dst.mServiceData[j].mUuid == src.mUuid)
            {
                dst.mServiceData[j].mData = src.mData;
                found = true;
                break;
            }
        }
        if (!found)
            dst.mServiceData.push_back(src);
    }

    for (uint32_t i = 0; i < advert.mServiceUuids.size(); ++i)
    {
        bool found = false;
        for (uint32_t j = 0; j < dst.mServiceUuids.size(); ++j)
        {
            if (dst.mServiceUuids[j] == advert.mServiceUuids[i])
            {
                found = true;
                break;
            }
        }
        if (!found)
            dst.mServiceUuids.push_back(advert.mServiceUuids[i]);
    }
}

void BluetoothManager::PreTickUpdate(float /*deltaTime*/)
{
    BluetoothState state = BLE_GetState();
    if (state != mState)
    {
        mState = state;
        LogDebug("Bluetooth state: %s", BLE_GetStateName(state));

        if (mScriptOnState.IsValid())
        {
            Datum params[1];
            params[0] = Datum(std::string(BLE_GetStateName(state)));
            mScriptOnState.Call(1, params);
        }
    }

    mPollBuffer.clear();
    BLE_PollAdverts(mPollBuffer);

    if (mPollBuffer.empty())
        return;

    const float now = GetAppClock()->GetTime();
    uint32_t scriptCalls = 0;

    for (uint32_t i = 0; i < mPollBuffer.size(); ++i)
    {
        const BluetoothAdvert& advert = mPollBuffer[i];
        if (advert.mId.empty())
            continue;

        BluetoothDevice* device = FindDeviceMutable(advert.mId);
        if (device == nullptr)
        {
            mDevices.push_back(BluetoothDevice());
            device = &mDevices.back();
            device->mAdvert.mId = advert.mId;
            device->mFirstSeen = now;
        }

        MergeAdvert(*device, advert);
        device->mLastSeen = now;
        device->mAdvertCount++;

        if (mScriptOnAdvert.IsValid() && scriptCalls < kMaxScriptCallsPerFrame)
        {
            ++scriptCalls;

            // Copy what the script gets first: the callback may clear the table.
            Datum params[3];
            params[0] = Datum(advert.mId);
            params[1] = Datum((int32_t)advert.mRssi);
            params[2] = Datum(device->mAdvert.mName);
            mScriptOnAdvert.Call(3, params);
        }
    }
}

// ---- Shared helpers --------------------------------------------------------

const char* BLE_GetStateName(BluetoothState state)
{
    switch (state)
    {
    case BluetoothState::Unsupported:  return "unsupported";
    case BluetoothState::Unauthorized: return "unauthorized";
    case BluetoothState::PoweredOff:   return "off";
    case BluetoothState::Ready:        return "ready";
    default:                           return "unknown";
    }
}

std::string BLE_NormalizeUuid(const std::string& uuid)
{
    std::string s;
    s.reserve(uuid.size());
    for (uint32_t i = 0; i < uuid.size(); ++i)
    {
        char c = uuid[i];
        if (c == '{' || c == '}')
            continue;
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        s.push_back(c);
    }

    // 0000xxxx-0000-1000-8000-00805f9b34fb is the 16 bit UUID xxxx.
    static const char* kBaseTail = "-0000-1000-8000-00805f9b34fb";
    if (s.size() == 36 && s.compare(8, 28, kBaseTail) == 0)
    {
        if (s.compare(0, 4, "0000") == 0)
            return s.substr(4, 4);
        return s.substr(0, 8);
    }

    if (s.size() == 8 && s.compare(0, 4, "0000") == 0)
        return s.substr(4, 4);

    return s;
}

std::string BLE_UuidFromBytesLE(const uint8_t* bytes, uint32_t size)
{
    static const char* kHex = "0123456789abcdef";
    std::string s;

    if (size == 2 || size == 4)
    {
        for (int32_t i = (int32_t)size - 1; i >= 0; --i)
        {
            s.push_back(kHex[bytes[i] >> 4]);
            s.push_back(kHex[bytes[i] & 0x0F]);
        }
        return BLE_NormalizeUuid(s);
    }

    if (size == 16)
    {
        for (int32_t i = 15; i >= 0; --i)
        {
            s.push_back(kHex[bytes[i] >> 4]);
            s.push_back(kHex[bytes[i] & 0x0F]);
            if (i == 12 || i == 10 || i == 8 || i == 6)
                s.push_back('-');
        }
        return BLE_NormalizeUuid(s);
    }

    return s;
}

static void AddServiceUuid(BluetoothAdvert& advert, const std::string& uuid)
{
    if (uuid.empty())
        return;
    for (uint32_t i = 0; i < advert.mServiceUuids.size(); ++i)
    {
        if (advert.mServiceUuids[i] == uuid)
            return;
    }
    advert.mServiceUuids.push_back(uuid);
}

void BLE_ApplyAdStructure(uint8_t type, const uint8_t* data, uint32_t size, BluetoothAdvert& advert)
{
    switch (type)
    {
    case 0x02: case 0x03:   // 16 bit service UUIDs
        for (uint32_t i = 0; i + 2 <= size; i += 2)
            AddServiceUuid(advert, BLE_UuidFromBytesLE(data + i, 2));
        break;

    case 0x04: case 0x05:   // 32 bit service UUIDs
        for (uint32_t i = 0; i + 4 <= size; i += 4)
            AddServiceUuid(advert, BLE_UuidFromBytesLE(data + i, 4));
        break;

    case 0x06: case 0x07:   // 128 bit service UUIDs
        for (uint32_t i = 0; i + 16 <= size; i += 16)
            AddServiceUuid(advert, BLE_UuidFromBytesLE(data + i, 16));
        break;

    case 0x08:              // shortened name
        if (advert.mName.empty())
            advert.mName.assign((const char*)data, size);
        break;

    case 0x09:              // complete name
        advert.mName.assign((const char*)data, size);
        break;

    case 0x0A:              // TX power
        if (size >= 1)
            advert.mTxPower = (int32_t)(int8_t)data[0];
        break;

    case 0x16: case 0x20: case 0x21:    // service data, 16 / 32 / 128 bit UUID
    {
        const uint32_t uuidSize = (type == 0x16) ? 2 : (type == 0x20) ? 4 : 16;
        if (size >= uuidSize)
        {
            BluetoothServiceData sd;
            sd.mUuid = BLE_UuidFromBytesLE(data, uuidSize);
            sd.mData.assign(data + uuidSize, data + size);
            advert.mServiceData.push_back(sd);
        }
        break;
    }

    case 0xFF:              // manufacturer specific
        if (size >= 2 && advert.mCompanyId == BLUETOOTH_NO_COMPANY_ID)
        {
            advert.mCompanyId = (uint16_t)(data[0] | (data[1] << 8));
            advert.mManufacturerData.assign(data + 2, data + size);
        }
        break;

    default:
        break;
    }
}

void BLE_ParseAdvertPayload(const uint8_t* data, uint32_t size, BluetoothAdvert& advert)
{
    uint32_t pos = 0;
    while (pos < size)
    {
        const uint32_t len = data[pos];
        if (len == 0 || pos + 1 + len > size)
            break;

        BLE_ApplyAdStructure(data[pos + 1], data + pos + 2, len - 1, advert);
        pos += 1 + len;
    }
}

// ---- Stub backend ----------------------------------------------------------
// Platforms with no backend yet (Linux, GameCube/Wii, 3DS, addon build
// targets). It lives in this file so those builds need no new source folder.

#if !(PLATFORM_WINDOWS || PLATFORM_ANDROID || PLATFORM_MAC) || defined(POLYPHASE_PLATFORM_ADDON)

void BLE_Initialize() {}
void BLE_Shutdown() {}

BluetoothState BLE_GetState()
{
    return BluetoothState::Unsupported;
}

void BLE_RequestPermission() {}

bool BLE_StartScan(const BluetoothScanConfig& /*config*/)
{
    static bool sWarned = false;
    if (!sWarned)
    {
        LogWarning("Bluetooth scanning is not supported on this platform.");
        sWarned = true;
    }
    return false;
}

void BLE_StopScan() {}

bool BLE_IsScanning()
{
    return false;
}

void BLE_PollAdverts(std::vector<BluetoothAdvert>& /*outAdverts*/) {}

#endif
