#if PLATFORM_MAC

// macOS backend: CoreBluetooth. The same code is what an iOS / iPadOS target
// needs; nothing here is AppKit.
//
// The central manager is created lazily, on the first permission request or
// scan, never at engine start. Creating it is what makes macOS show the
// Bluetooth prompt, and a bundled app whose Info.plist has no
// NSBluetoothAlwaysUsageDescription is killed by the OS the moment it touches
// CoreBluetooth, so that key is checked first.
//
// Apple hides the radio address. mId is the peripheral's identifier UUID,
// which is stable for this machine only. iBeacon adverts are not delivered to
// apps at all.

#include "Bluetooth/Bluetooth.h"
#include "Log.h"

#import <Foundation/Foundation.h>
#import <CoreBluetooth/CoreBluetooth.h>

#include <mutex>

namespace
{
    std::mutex                   sMutex;
    std::vector<BluetoothAdvert> sQueue;
    BluetoothState               sState = BluetoothState::Unknown;
    bool                         sWantScan = false;
    bool                         sBlocked = false;      // missing usage description
}

@interface PolyphaseBleDelegate : NSObject <CBCentralManagerDelegate>
@end

static CBCentralManager*     sCentral = nil;
static PolyphaseBleDelegate* sDelegate = nil;
static dispatch_queue_t      sBleQueue = nil;

static void StartScanLocked()
{
    // Duplicates on: without it each device is reported once and signal
    // strength can never be followed.
    [sCentral scanForPeripheralsWithServices:nil
                                     options:@{ CBCentralManagerScanOptionAllowDuplicatesKey : @YES }];
}

@implementation PolyphaseBleDelegate

- (void)centralManagerDidUpdateState:(CBCentralManager*)central
{
    BluetoothState state = BluetoothState::Unknown;
    switch (central.state)
    {
    case CBManagerStatePoweredOn:    state = BluetoothState::Ready; break;
    case CBManagerStatePoweredOff:   state = BluetoothState::PoweredOff; break;
    case CBManagerStateUnauthorized: state = BluetoothState::Unauthorized; break;
    case CBManagerStateUnsupported:  state = BluetoothState::Unsupported; break;
    default:                         state = BluetoothState::Unknown; break;
    }

    std::lock_guard<std::mutex> lock(sMutex);
    sState = state;

    // A scan asked for before the radio was ready starts now. Scans do not
    // survive the radio going off, so this also restarts one after it returns.
    if (state == BluetoothState::Ready && sWantScan)
        StartScanLocked();
}

- (void)centralManager:(CBCentralManager*)central
 didDiscoverPeripheral:(CBPeripheral*)peripheral
     advertisementData:(NSDictionary<NSString*, id>*)data
                  RSSI:(NSNumber*)rssi
{
    // 127 means "no reading for this packet".
    const int value = rssi.intValue;
    if (value == 127)
        return;

    BluetoothAdvert advert;
    advert.mId = peripheral.identifier.UUIDString.UTF8String;
    advert.mRssi = value;

    NSString* name = data[CBAdvertisementDataLocalNameKey];
    if (name == nil)
        name = peripheral.name;
    if (name != nil)
        advert.mName = name.UTF8String;

    NSNumber* connectable = data[CBAdvertisementDataIsConnectable];
    advert.mConnectable = (connectable != nil) && connectable.boolValue;

    NSNumber* txPower = data[CBAdvertisementDataTxPowerLevelKey];
    if (txPower != nil)
        advert.mTxPower = txPower.intValue;

    NSData* manufacturer = data[CBAdvertisementDataManufacturerDataKey];
    if (manufacturer != nil && manufacturer.length >= 2)
    {
        const uint8_t* bytes = (const uint8_t*)manufacturer.bytes;
        advert.mCompanyId = (uint16_t)(bytes[0] | (bytes[1] << 8));
        advert.mManufacturerData.assign(bytes + 2, bytes + manufacturer.length);
    }

    NSDictionary<CBUUID*, NSData*>* serviceData = data[CBAdvertisementDataServiceDataKey];
    for (CBUUID* uuid in serviceData)
    {
        NSData* payload = serviceData[uuid];
        BluetoothServiceData sd;
        sd.mUuid = BLE_NormalizeUuid(uuid.UUIDString.UTF8String);
        if (payload != nil && payload.length > 0)
        {
            const uint8_t* bytes = (const uint8_t*)payload.bytes;
            sd.mData.assign(bytes, bytes + payload.length);
        }
        advert.mServiceData.push_back(sd);
    }

    NSArray<CBUUID*>* services = data[CBAdvertisementDataServiceUUIDsKey];
    for (CBUUID* uuid in services)
        advert.mServiceUuids.push_back(BLE_NormalizeUuid(uuid.UUIDString.UTF8String));

    std::lock_guard<std::mutex> lock(sMutex);
    if (sQueue.size() >= BLUETOOTH_MAX_QUEUED_ADVERTS)
        sQueue.erase(sQueue.begin(), sQueue.begin() + (sQueue.size() / 4));
    sQueue.push_back(std::move(advert));
}

@end

// Returns false when touching CoreBluetooth would get the app killed.
static bool EnsureCentral()
{
    if (sCentral != nil)
        return true;
    if (sBlocked)
        return false;

    NSBundle* bundle = [NSBundle mainBundle];
    const bool isAppBundle = [bundle.bundlePath.pathExtension isEqualToString:@"app"];
    if (isAppBundle && [bundle objectForInfoDictionaryKey:@"NSBluetoothAlwaysUsageDescription"] == nil)
    {
        LogError("Bluetooth: this app's Info.plist has no NSBluetoothAlwaysUsageDescription, so macOS will not allow scanning.");
        sBlocked = true;
        std::lock_guard<std::mutex> lock(sMutex);
        sState = BluetoothState::Unauthorized;
        return false;
    }

    sBleQueue = dispatch_queue_create("com.polyphase.bluetooth", DISPATCH_QUEUE_SERIAL);
    sDelegate = [[PolyphaseBleDelegate alloc] init];
    sCentral = [[CBCentralManager alloc] initWithDelegate:sDelegate
                                                    queue:sBleQueue
                                                  options:@{ CBCentralManagerOptionShowPowerAlertKey : @NO }];
    return true;
}

void BLE_Initialize()
{
}

void BLE_Shutdown()
{
    BLE_StopScan();

    if (sCentral != nil)
    {
        sCentral.delegate = nil;
        sCentral = nil;
        sDelegate = nil;
        sBleQueue = nil;
    }

    std::lock_guard<std::mutex> lock(sMutex);
    sQueue.clear();
    sState = BluetoothState::Unknown;
}

BluetoothState BLE_GetState()
{
    std::lock_guard<std::mutex> lock(sMutex);
    return sState;
}

void BLE_RequestPermission()
{
    // Creating the manager is what raises the system prompt.
    EnsureCentral();
}

bool BLE_StartScan(const BluetoothScanConfig& /*config*/)
{
    // CoreBluetooth has no passive mode to choose.
    if (!EnsureCentral())
        return false;

    std::lock_guard<std::mutex> lock(sMutex);
    if (sState == BluetoothState::Unsupported || sState == BluetoothState::Unauthorized)
        return false;

    sWantScan = true;
    if (sState == BluetoothState::Ready)
        StartScanLocked();

    return true;
}

void BLE_StopScan()
{
    {
        std::lock_guard<std::mutex> lock(sMutex);
        if (!sWantScan)
            return;
        sWantScan = false;
    }

    if (sCentral != nil && sCentral.state == CBManagerStatePoweredOn)
        [sCentral stopScan];
}

bool BLE_IsScanning()
{
    std::lock_guard<std::mutex> lock(sMutex);
    return sWantScan;
}

void BLE_PollAdverts(std::vector<BluetoothAdvert>& outAdverts)
{
    std::lock_guard<std::mutex> lock(sMutex);
    if (sQueue.empty())
        return;

    outAdverts.insert(outAdverts.end(), sQueue.begin(), sQueue.end());
    sQueue.clear();
}

#endif
