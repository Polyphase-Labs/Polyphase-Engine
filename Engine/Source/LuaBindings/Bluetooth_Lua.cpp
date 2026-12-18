#include "LuaBindings/Bluetooth_Lua.h"
#include "LuaBindings/LuaUtils.h"

#include "BluetoothManager.h"
#include "Engine.h"

#if LUA_ENABLED

// Byte payloads go to Lua as binary-safe strings: #data is the byte count and
// string.byte(data, i) reads one.
static void PushBytes(lua_State* L, const std::vector<uint8_t>& bytes)
{
    lua_pushlstring(L, bytes.empty() ? "" : (const char*)bytes.data(), bytes.size());
}

static void PushDevice(lua_State* L, const BluetoothDevice& device)
{
    const BluetoothAdvert& a = device.mAdvert;

    lua_newtable(L);
    int t = lua_gettop(L);

    lua_pushstring(L, a.mId.c_str());
    lua_setfield(L, t, "id");

    lua_pushlstring(L, a.mName.data(), a.mName.size());
    lua_setfield(L, t, "name");

    lua_pushinteger(L, (lua_Integer)a.mRssi);
    lua_setfield(L, t, "rssi");

    if (a.mTxPower != BLUETOOTH_NO_TX_POWER)
    {
        lua_pushinteger(L, (lua_Integer)a.mTxPower);
        lua_setfield(L, t, "txPower");
    }

    lua_pushboolean(L, a.mConnectable ? 1 : 0);
    lua_setfield(L, t, "connectable");

    if (a.mCompanyId != BLUETOOTH_NO_COMPANY_ID)
    {
        lua_pushinteger(L, (lua_Integer)a.mCompanyId);
        lua_setfield(L, t, "companyId");

        PushBytes(L, a.mManufacturerData);
        lua_setfield(L, t, "manufacturerData");
    }

    // serviceData[uuid] = bytes
    lua_newtable(L);
    for (uint32_t i = 0; i < a.mServiceData.size(); ++i)
    {
        PushBytes(L, a.mServiceData[i].mData);
        lua_setfield(L, -2, a.mServiceData[i].mUuid.c_str());
    }
    lua_setfield(L, t, "serviceData");

    // serviceUuids = { uuid, ... }
    lua_newtable(L);
    for (uint32_t i = 0; i < a.mServiceUuids.size(); ++i)
    {
        lua_pushstring(L, a.mServiceUuids[i].c_str());
        lua_rawseti(L, -2, (int)(i + 1));
    }
    lua_setfield(L, t, "serviceUuids");

    lua_pushnumber(L, (lua_Number)device.mFirstSeen);
    lua_setfield(L, t, "firstSeen");

    lua_pushnumber(L, (lua_Number)device.mLastSeen);
    lua_setfield(L, t, "lastSeen");

    lua_pushinteger(L, (lua_Integer)device.mAdvertCount);
    lua_setfield(L, t, "advertCount");
}

int Bluetooth_Lua::GetState(lua_State* L)
{
    lua_pushstring(L, BLE_GetStateName(BluetoothManager::Get()->GetState()));
    return 1;
}

int Bluetooth_Lua::IsSupported(lua_State* L)
{
    lua_pushboolean(L, BluetoothManager::Get()->GetState() != BluetoothState::Unsupported ? 1 : 0);
    return 1;
}

int Bluetooth_Lua::RequestPermission(lua_State* L)
{
    BluetoothManager::Get()->RequestPermission();
    return 0;
}

int Bluetooth_Lua::StartScan(lua_State* L)
{
    BluetoothScanConfig config;

    if (lua_istable(L, 1))
    {
        lua_getfield(L, 1, "active");
        if (lua_isboolean(L, -1)) config.mActive = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }

    lua_pushboolean(L, BluetoothManager::Get()->StartScan(config) ? 1 : 0);
    return 1;
}

int Bluetooth_Lua::StopScan(lua_State* L)
{
    BluetoothManager::Get()->StopScan();
    return 0;
}

int Bluetooth_Lua::IsScanning(lua_State* L)
{
    lua_pushboolean(L, BluetoothManager::Get()->IsScanning() ? 1 : 0);
    return 1;
}

int Bluetooth_Lua::GetDevices(lua_State* L)
{
    const std::vector<BluetoothDevice>& devices = BluetoothManager::Get()->GetDevices();

    lua_newtable(L);
    int tableIdx = lua_gettop(L);

    for (uint32_t i = 0; i < devices.size(); ++i)
    {
        PushDevice(L, devices[i]);
        lua_rawseti(L, tableIdx, (int)(i + 1));
    }

    return 1;
}

int Bluetooth_Lua::GetDevice(lua_State* L)
{
    const char* id = CHECK_STRING(L, 1);

    const BluetoothDevice* device = BluetoothManager::Get()->FindDevice(id);
    if (device != nullptr)
        PushDevice(L, *device);
    else
        lua_pushnil(L);

    return 1;
}

int Bluetooth_Lua::GetDeviceCount(lua_State* L)
{
    lua_pushinteger(L, (lua_Integer)BluetoothManager::Get()->GetDevices().size());
    return 1;
}

int Bluetooth_Lua::ClearDevices(lua_State* L)
{
    BluetoothManager::Get()->ClearDevices();
    return 0;
}

int Bluetooth_Lua::RemoveStaleDevices(lua_State* L)
{
    float maxAge = (float)luaL_checknumber(L, 1);
    lua_pushinteger(L, (lua_Integer)BluetoothManager::Get()->RemoveStaleDevices(maxAge));
    return 1;
}

int Bluetooth_Lua::SetAdvertCallback(lua_State* L)
{
    if (lua_isnoneornil(L, 1))
    {
        BluetoothManager::Get()->SetScriptAdvertCallback(ScriptFunc());
        return 0;
    }

    CHECK_FUNCTION(L, 1);
    ScriptFunc func(L, 1);
    BluetoothManager::Get()->SetScriptAdvertCallback(func);
    return 0;
}

int Bluetooth_Lua::SetStateCallback(lua_State* L)
{
    if (lua_isnoneornil(L, 1))
    {
        BluetoothManager::Get()->SetScriptStateCallback(ScriptFunc());
        return 0;
    }

    CHECK_FUNCTION(L, 1);
    ScriptFunc func(L, 1);
    BluetoothManager::Get()->SetScriptStateCallback(func);
    return 0;
}

void Bluetooth_Lua::Bind()
{
    lua_State* L = GetLua();

    lua_newtable(L);
    int tableIdx = lua_gettop(L);

    REGISTER_TABLE_FUNC(L, tableIdx, GetState);
    REGISTER_TABLE_FUNC(L, tableIdx, IsSupported);
    REGISTER_TABLE_FUNC(L, tableIdx, RequestPermission);
    REGISTER_TABLE_FUNC(L, tableIdx, StartScan);
    REGISTER_TABLE_FUNC(L, tableIdx, StopScan);
    REGISTER_TABLE_FUNC(L, tableIdx, IsScanning);
    REGISTER_TABLE_FUNC(L, tableIdx, GetDevices);
    REGISTER_TABLE_FUNC(L, tableIdx, GetDevice);
    REGISTER_TABLE_FUNC(L, tableIdx, GetDeviceCount);
    REGISTER_TABLE_FUNC(L, tableIdx, ClearDevices);
    REGISTER_TABLE_FUNC(L, tableIdx, RemoveStaleDevices);
    REGISTER_TABLE_FUNC(L, tableIdx, SetAdvertCallback);
    REGISTER_TABLE_FUNC(L, tableIdx, SetStateCallback);

    lua_setglobal(L, BLUETOOTH_LUA_NAME);

    OCT_ASSERT(lua_gettop(L) == 0);
}

#endif
