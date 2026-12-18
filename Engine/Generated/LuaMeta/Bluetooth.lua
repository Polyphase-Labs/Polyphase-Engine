--- @meta

---@class BluetoothDevice
---@field id string
---@field name string
---@field rssi integer
---@field txPower integer?
---@field connectable boolean
---@field companyId integer?
---@field manufacturerData string?
---@field serviceData table<string, string>
---@field serviceUuids string[]
---@field firstSeen number
---@field lastSeen number
---@field advertCount integer

---@class BluetoothModule
Bluetooth = {}

---@return string
function Bluetooth.GetState() end

---@return boolean
function Bluetooth.IsSupported() end

function Bluetooth.RequestPermission() end

---@param config? table
---@return boolean
function Bluetooth.StartScan(config) end

function Bluetooth.StopScan() end

---@return boolean
function Bluetooth.IsScanning() end

---@return BluetoothDevice[]
function Bluetooth.GetDevices() end

---@param id string
---@return BluetoothDevice?
function Bluetooth.GetDevice(id) end

---@return integer
function Bluetooth.GetDeviceCount() end

function Bluetooth.ClearDevices() end

---@param maxAgeSeconds number
---@return integer
function Bluetooth.RemoveStaleDevices(maxAgeSeconds) end

---@param callback? fun(id: string, rssi: integer, name: string)
function Bluetooth.SetAdvertCallback(callback) end

---@param callback? fun(state: string)
function Bluetooth.SetStateCallback(callback) end
