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
