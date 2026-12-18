# Bluetooth LE Scanning

Scan-only Bluetooth Low Energy: who is advertising nearby, how strongly, and
what is in the advert. No connecting, pairing or GATT yet. Built on the same
shape as Serial I/O (see Serial.md).

## Layers

```
Lua `Bluetooth` module            LuaBindings/Bluetooth_Lua.{h,cpp}
        |
BluetoothManager (singleton)      Engine/BluetoothManager.{h,cpp}
  - device table, advert merge, script callbacks, all on the main thread
        |
BLE_* free functions              Bluetooth/Bluetooth.h, BluetoothTypes.h
  - one backend per platform in Bluetooth/<Platform>/
  - stub + shared advert parsing at the bottom of BluetoothManager.cpp
```

## Backends

| Platform | File | How |
|----------|------|-----|
| Windows | `Bluetooth/Windows/Bluetooth_Windows.cpp` | C++/WinRT `BluetoothLEAdvertisementWatcher`. Every WinRT call is on one worker thread with its own MTA; links `windowsapp.lib` by pragma. Keep engine headers out of this file. |
| Android | `Bluetooth/Android/Bluetooth_Android.cpp` + the "Bluetooth LE scan" section of `Standalone/Android/.../PolyphaseActivity.java` | Java `BluetoothLeScanner` packs results into a byte queue; native drains it by polling (`bleDrain`) at most every 50 ms. Nothing calls from Java into native. Permissions are in the shared `AndroidManifest.xml`. |
| macOS | `Bluetooth/Mac/Bluetooth_Mac.mm` | CoreBluetooth on its own dispatch queue. The central manager is created lazily. Needs `NSBluetoothAlwaysUsageDescription` in Info.plist (`MacBundlePackager.cpp`, `Installers/build_app_mac.sh`); a bundled app without it is refused instead of being killed by the OS. iOS / iPadOS can reuse this file. |
| Everything else | stub in `Engine/BluetoothManager.cpp` | State is `unsupported`, `StartScan` returns false with one warning. Living in `Source/Engine` means console and addon build targets need no new source folder. |

Adding a backend: implement the eight `BLE_*` functions in `Bluetooth.h`, guard
the file with its `PLATFORM_*` macro, and add that macro to the stub's `#if`.
Collect adverts on whatever thread the OS uses, queue them under a lock (cap:
`BLUETOOTH_MAX_QUEUED_ADVERTS`), hand them over in `BLE_PollAdverts`. Use
`BLE_ParseAdvertPayload` when the OS gives raw advertising bytes.

## Lifecycle

`Engine.cpp`, each right after the matching `SerialManager` call: `Create`,
`Initialize`, `PreTickUpdate` (frame stat `BluetoothPre`), `Shutdown`, `Destroy`.
`Bluetooth_Lua::Bind()` follows `Serial_Lua::Bind()` in `LuaBindings.cpp`.

`PreTickUpdate` polls the backend, merges each advert into the device table
(an advert and its scan response arrive separately, so name, manufacturer data
and service data are merged per device id), then calls the script callback, at
most 256 times a frame.

## Data

`BluetoothAdvert`: `mId`, `mName`, `mRssi`, `mTxPower` (127 = absent),
`mConnectable`, `mCompanyId` (0xFFFF = absent) + `mManufacturerData` (without the
two id bytes), `mServiceData` (uuid + bytes), `mServiceUuids`.

UUIDs are lower case; those on the Bluetooth base are shortened to 4 hex digits
(`"feaa"`), others keep the 36 character form.

`mId` is the radio address on Windows and Android, and a per-machine UUID on
Apple platforms. Trackers rotate their address every few minutes, so an id is
not a permanent identity.

## Lua

```lua
Bluetooth.GetState()            -- "unknown" | "unsupported" | "unauthorized" | "off" | "ready"
Bluetooth.IsSupported()
Bluetooth.RequestPermission()   -- returns at once; watch GetState or the state callback
Bluetooth.StartScan({ active = true })   -- bool
Bluetooth.StopScan()
Bluetooth.IsScanning()
Bluetooth.GetDevices()          -- array of device tables
Bluetooth.GetDevice(id)         -- device table or nil
Bluetooth.GetDeviceCount()
Bluetooth.ClearDevices()
Bluetooth.RemoveStaleDevices(seconds)    -- count removed
Bluetooth.SetAdvertCallback(function(id, rssi, name) end)   -- nil clears
Bluetooth.SetStateCallback(function(state) end)
```

Device table: `id`, `name`, `rssi`, `txPower?`, `connectable`, `companyId?`,
`manufacturerData?`, `serviceData[uuid]`, `serviceUuids[]`, `firstSeen`,
`lastSeen`, `advertCount`. Byte payloads are binary-safe strings.

## Gotchas

- Android needs location permission as well as the scan permission, or the OS
  hides beacons from results. On Android 11 and older, location services must
  also be switched on. The app must call `Bluetooth.RequestPermission()`.
- Android throttles apps that start more than 5 scans in 30 seconds. Start once
  and leave it running.
- A scan keeps running until `StopScan`, including after play stops in the editor.
- Windows reports the advert and the scan response as separate events; read the
  merged record with `GetDevice(id)` rather than relying on the callback's name.
- Not yet done: node graph nodes, connecting / GATT, Linux (BlueZ), consoles.
