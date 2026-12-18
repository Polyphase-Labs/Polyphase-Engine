# Bluetooth

Polyphase can scan for Bluetooth Low Energy devices: it reports every device
advertising nearby, its signal strength, and what its advert contains. That is
enough for proximity games, beacon triggers, and "hot or cold" finders.

It does not connect to devices or pair with them yet.

## Platforms

| Platform | Support |
|----------|---------|
| Windows | Yes. No permission prompt. |
| Android | Yes. The app must ask for permission (see below). |
| macOS | Yes. macOS asks the user the first time. |
| Linux, GameCube, Wii, 3DS | Not yet. `Bluetooth.GetState()` returns `"unsupported"`. |

## Scanning from Lua

```lua
function MyScanner:Start()
    Bluetooth.RequestPermission()

    Bluetooth.SetAdvertCallback(function(id, rssi, name)
        -- Called on the main thread for every advert heard.
        Log.Debug(id .. "  " .. rssi .. " dBm  " .. name)
    end)

    Bluetooth.StartScan()
end

function MyScanner:Stop()
    Bluetooth.StopScan()
    Bluetooth.SetAdvertCallback(nil)
end
```

`StartScan` can be called before the radio is ready or the permission is
granted on Windows and macOS; the scan begins as soon as it can. On Android,
wait for `Bluetooth.GetState() == "ready"` first.

## States

`Bluetooth.GetState()` returns one of:

| State | Meaning |
|-------|---------|
| `"unknown"` | Not asked yet, or waiting on the user's answer. |
| `"unsupported"` | No Bluetooth LE radio, or no support on this platform. |
| `"unauthorized"` | Permission refused or not granted yet. |
| `"off"` | Bluetooth is switched off. |
| `"ready"` | Scanning works. |

`Bluetooth.SetStateCallback(function(state) end)` fires when it changes.

## Devices

`Bluetooth.GetDevices()` returns every device heard since the scan started (or
since `ClearDevices`), and `Bluetooth.GetDevice(id)` returns one. Each is a table:

| Field | |
|-------|--|
| `id` | Radio address (`"AA:BB:CC:DD:EE:FF"`), or a UUID on macOS. |
| `name` | Advertised name, or `""`. |
| `rssi` | Signal strength in dBm. Closer to 0 is stronger. |
| `txPower` | Advertised transmit power, if the device sends it. |
| `connectable` | Whether the device accepts connections. |
| `companyId`, `manufacturerData` | Manufacturer section, if present. The data is a byte string without the two id bytes. |
| `serviceData` | Table of byte strings keyed by service UUID, e.g. `dev.serviceData["feaa"]`. |
| `serviceUuids` | Array of advertised service UUIDs. |
| `firstSeen`, `lastSeen` | Seconds on the app clock. |
| `advertCount` | Adverts heard from this device. |

Read bytes with `string.byte(data, i)`; `#data` is the length. Standard 16 bit
UUIDs are four lower case hex digits.

`Bluetooth.RemoveStaleDevices(seconds)` drops devices that have gone quiet.

Every function and field is listed in the
[Bluetooth Lua API reference](../Lua/Systems/Bluetooth.md).

## Recognising trackers

Item trackers say what they are in their adverts. These are the layouts tracker
detectors use. Apple and Google do not document them, so they can change.

| Tracker | How to tell |
|---------|-------------|
| Apple Find My (AirTag, AirPods, third-party Find My tags) | `companyId == 0x004C` and the first `manufacturerData` byte is `0x12`. |
| AirTag | Find My as above, and byte 3 (the status byte) has `0x10` in its `0x30` bits: `string.byte(data, 3) & 0x30 == 0x10`. `0x20` is a third-party Find My tag, `0x30` AirPods, `0x00` another Apple device. |
| Google Find Hub tags | `serviceData["feaa"]` whose first byte is `0x40` or `0x41`. Other first bytes are ordinary Eddystone beacons. |
| Tile | Service data or a service UUID `feed`, `feec` or `fd84`. |
| iBeacon | `companyId == 0x004C` and `manufacturerData` starts `0x02 0x15`. |

```lua
local function IsAirTag(dev)
    local data = dev.manufacturerData
    return dev.companyId == 0x004C and data ~= nil and #data >= 3
        and string.byte(data, 1) == 0x12
        and (string.byte(data, 3) & 0x30) == 0x10
end
```

An AirTag sends a long Find My advert (`12 19 ...`) when it is away from its
owner, and a short one (`12 02 ...`) when its owner's iPhone is near. Near its
owner it advertises less often, so it can take a while to appear. Find My, Find
Hub and Tile devices change their address every few minutes to hours, so the same
tag shows up under a new `id`; match it again by kind and by when the old one
went quiet.

## Things to know

- Signal strength gives distance only roughly and gives no direction. Smooth it
  over several readings before showing it.
- Many trackers and phones change their address every few minutes for privacy,
  so the same object shows up under a new `id`.
- Android: every Polyphase Android app now lists the Bluetooth scan and location
  permissions in its manifest. Nothing is asked of the user unless the game
  calls `Bluetooth.RequestPermission()`.
- Android limits an app to 5 scan starts per 30 seconds. Start once.
- macOS does not show iBeacon adverts to apps.
