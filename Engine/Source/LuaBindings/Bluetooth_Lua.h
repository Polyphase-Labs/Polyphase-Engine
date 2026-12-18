#pragma once

#include "BluetoothManager.h"
#include "EngineTypes.h"

#if LUA_ENABLED

#define BLUETOOTH_LUA_NAME "Bluetooth"

struct Bluetooth_Lua
{
    static int GetState(lua_State* L);
    static int IsSupported(lua_State* L);
    static int RequestPermission(lua_State* L);

    static int StartScan(lua_State* L);
    static int StopScan(lua_State* L);
    static int IsScanning(lua_State* L);

    static int GetDevices(lua_State* L);
    static int GetDevice(lua_State* L);
    static int GetDeviceCount(lua_State* L);
    static int ClearDevices(lua_State* L);
    static int RemoveStaleDevices(lua_State* L);

    static int SetAdvertCallback(lua_State* L);
    static int SetStateCallback(lua_State* L);

    static void Bind();
};

#endif
