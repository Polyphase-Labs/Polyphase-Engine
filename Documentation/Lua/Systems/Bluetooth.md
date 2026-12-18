# Bluetooth

Scan for nearby Bluetooth Low Energy devices: who is advertising, how strong
their signal is, and what their adverts contain. Scanning only; it does not
connect or pair.

Works on Windows, Android and macOS. Elsewhere `Bluetooth.GetState()` returns
`"unsupported"` and scanning does nothing. See
[Bluetooth](../../Development/Bluetooth.md) for platform notes, permissions and
how to recognise trackers such as AirTags.

---
### GetState
Get the state of the Bluetooth radio and permission.

Sig: `state = Bluetooth.GetState()`
 - Ret: `string state` One of `"unknown"` (not asked yet, or waiting on the user), `"unsupported"`, `"unauthorized"` (permission refused or not granted yet), `"off"` (Bluetooth switched off) or `"ready"`
---
### IsSupported
Check whether this platform and device can scan at all.

Sig: `supported = Bluetooth.IsSupported()`
 - Ret: `boolean supported` False only when the state is `"unsupported"`
---
### RequestPermission
Ask the user for permission to scan. On Android this shows the system prompt for the Bluetooth scan and location permissions; on macOS the system asks the first time a scan starts; on Windows it does nothing. Nothing is asked of the user unless the game calls this.

Sig: `Bluetooth.RequestPermission()`
---
### StartScan
Start scanning. On Windows and macOS it can be called before the radio is ready or permission is granted, and the scan begins as soon as it can. On Android, wait for `GetState()` to return `"ready"` first. Android allows an app only 5 scan starts per 30 seconds, so start once and leave it running.

Sig: `started = Bluetooth.StartScan(options)`
 - Arg: `table options` Optional. `active` (boolean, default `true`): also ask each device for its scan response, which usually carries its name. A passive scan uses a little less power on both sides. macOS always scans actively and ignores it.
 - Ret: `boolean started` On Windows and macOS, true once the scan is armed, even if it is still waiting for the radio; false when unsupported or unauthorized. On Android, true only if the scan actually started.
---
### StopScan
Stop scanning. The devices already heard stay in the list.

Sig: `Bluetooth.StopScan()`
---
### IsScanning
Check whether a scan is running.

Sig: `scanning = Bluetooth.IsScanning()`
 - Ret: `boolean scanning` Whether a scan is running
---
### GetDevices
Get every device heard since the scan started or since `ClearDevices`. Each is a device table (see below). The table is a copy, so it does not change as new adverts arrive.

Sig: `devices = Bluetooth.GetDevices()`
 - Ret: `table devices` Array of device tables
---
### GetDevice
Get one device by its id.

Sig: `device = Bluetooth.GetDevice(id)`
 - Arg: `string id` The device's `id`
 - Ret: `table device` The device table, or `nil` if it has not been heard (or was removed)
---
### GetDeviceCount
Get the number of devices in the list.

Sig: `count = Bluetooth.GetDeviceCount()`
 - Ret: `integer count` Number of devices
---
### ClearDevices
Empty the device list. Devices still advertising come back as they are heard again.

Sig: `Bluetooth.ClearDevices()`
---
### RemoveStaleDevices
Remove devices that have not been heard for a while.

Sig: `removed = Bluetooth.RemoveStaleDevices(seconds)`
 - Arg: `number seconds` Remove devices silent for longer than this
 - Ret: `integer removed` How many were removed
---
### SetAdvertCallback
Call a function for every advert heard, on the main thread. At most 256 calls are made per frame; the device list is always updated. Pass `nil` to stop.

Sig: `Bluetooth.SetAdvertCallback(func)`
 - Arg: `function func` Called as `func(id, rssi, name)`: `string id`, `integer rssi` in dBm, `string name` (`""` if none). Or `nil`.
---
### SetStateCallback
Call a function when the state changes. Pass `nil` to stop.

Sig: `Bluetooth.SetStateCallback(func)`
 - Arg: `function func` Called as `func(state)` with the new state string, as `GetState` returns it. Or `nil`.
---

## Device table

| Field | Type | |
|-------|------|--|
| `id` | string | Radio address (`"AA:BB:CC:DD:EE:FF"`), or a UUID on macOS. |
| `name` | string | Advertised name, or `""`. |
| `rssi` | integer | Signal strength in dBm of the latest advert. Closer to 0 is stronger. |
| `txPower` | integer | Advertised transmit power, only if the device sends it. |
| `connectable` | boolean | Whether the device accepts connections. |
| `companyId` | integer | Bluetooth SIG company id of the manufacturer section, only if present (Apple is `0x004C`). |
| `manufacturerData` | string | Manufacturer section bytes without the two company id bytes, only if present. |
| `serviceData` | table | Byte strings keyed by service UUID, e.g. `dev.serviceData["feaa"]`. Standard 16 bit UUIDs are four lower case hex digits. |
| `serviceUuids` | table | Array of advertised service UUID strings. |
| `firstSeen`, `lastSeen` | number | Seconds on the app clock. |
| `advertCount` | integer | Adverts heard from this device. |

Byte strings are binary safe: `#data` is the length and `string.byte(data, i)` reads byte `i` (from 1).

## Example

```lua
Finder = {}

function Finder:Start()
    Bluetooth.RequestPermission()
    self.started = false
end

function Finder:Tick(deltaTime)
    if not self.started and Bluetooth.GetState() == "ready" then
        self.started = Bluetooth.StartScan()
    end

    Bluetooth.RemoveStaleDevices(30)
    for _, dev in ipairs(Bluetooth.GetDevices()) do
        if dev.companyId == 0x004C and dev.manufacturerData ~= nil
            and string.byte(dev.manufacturerData, 1) == 0x12 then
            Log.Debug("Find My device " .. dev.id .. " at " .. dev.rssi .. " dBm")
        end
    end
end

function Finder:Stop()
    Bluetooth.StopScan()
end
```
