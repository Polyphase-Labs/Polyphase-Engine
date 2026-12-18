#pragma once

#include "EngineTypes.h"
#include "ScriptFunc.h"
#include "Bluetooth/Bluetooth.h"

#include <string>
#include <vector>

// A device the scanner has heard, with everything it has advertised merged
// into one record (an advert and its scan response arrive separately).
struct BluetoothDevice
{
    BluetoothAdvert mAdvert;
    float           mFirstSeen   = 0.0f;   // GetAppClock()->GetTime()
    float           mLastSeen    = 0.0f;
    uint32_t        mAdvertCount = 0;
};

// Bluetooth Low Energy scanning for games and tools. Scan only: it reports who
// is advertising nearby and how strongly; it does not connect or pair.
// See .llm/Bluetooth.md.
class POLYPHASE_API BluetoothManager
{
public:

    static void              Create();
    static void              Destroy();
    static BluetoothManager* Get();

    void Initialize();
    void Shutdown();
    void PreTickUpdate(float deltaTime);

    BluetoothState GetState() const { return mState; }
    void           RequestPermission();

    bool StartScan(const BluetoothScanConfig& config);
    void StopScan();
    bool IsScanning() const;

    const std::vector<BluetoothDevice>& GetDevices() const { return mDevices; }
    const BluetoothDevice*              FindDevice(const std::string& id) const;
    void                                ClearDevices();
    // Drops devices not heard for maxAgeSeconds. Returns how many went.
    uint32_t                            RemoveStaleDevices(float maxAgeSeconds);

    // callback(id, rssi, name): once per advert, on the main thread.
    void SetScriptAdvertCallback(const ScriptFunc& func) { mScriptOnAdvert = func; }
    // callback(stateName): when the radio or permission state changes.
    void SetScriptStateCallback(const ScriptFunc& func)  { mScriptOnState = func; }

private:

    static BluetoothManager* sInstance;

    BluetoothManager();
    ~BluetoothManager();

    BluetoothDevice* FindDeviceMutable(const std::string& id);
    void             MergeAdvert(BluetoothDevice& device, const BluetoothAdvert& advert);

    std::vector<BluetoothDevice> mDevices;
    std::vector<BluetoothAdvert> mPollBuffer;
    BluetoothState               mState = BluetoothState::Unknown;

    ScriptFunc mScriptOnAdvert;
    ScriptFunc mScriptOnState;
};
