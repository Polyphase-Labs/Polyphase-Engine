#pragma once

#include "Bluetooth/BluetoothTypes.h"

#include <vector>

// Platform layer for Bluetooth Low Energy scanning. Backends live in
// Bluetooth/<Platform>/; every other platform gets the stub at the bottom of
// Engine/BluetoothManager.cpp. Game code should go through BluetoothManager.
//
// All functions are called from the main thread. A backend collects adverts on
// whatever thread the OS delivers them and hands them over in BLE_PollAdverts.

void BLE_Initialize();
void BLE_Shutdown();

BluetoothState BLE_GetState();

// Asks the OS for whatever permission scanning needs. Returns at once; watch
// BLE_GetState() for the answer. Safe to call when already granted.
void BLE_RequestPermission();

bool BLE_StartScan(const BluetoothScanConfig& config);
void BLE_StopScan();
bool BLE_IsScanning();

// Appends every advert received since the last call, oldest first.
void BLE_PollAdverts(std::vector<BluetoothAdvert>& outAdverts);

// ---- Shared helpers (BluetoothManager.cpp) ---------------------------------

// Applies one advertising data structure (type byte + payload) to an advert.
void BLE_ApplyAdStructure(uint8_t type, const uint8_t* data, uint32_t size, BluetoothAdvert& advert);

// Walks a raw advertising payload (length, type, data, ...) and applies each structure.
void BLE_ParseAdvertPayload(const uint8_t* data, uint32_t size, BluetoothAdvert& advert);

// Lower cases a UUID string and shortens it to 4 hex digits when it sits on
// the Bluetooth base UUID. Accepts 4, 8 and 36 character forms.
std::string BLE_NormalizeUuid(const std::string& uuid);

// 16 little-endian bytes, as they appear in an advert, to a normalised string.
std::string BLE_UuidFromBytesLE(const uint8_t* bytes, uint32_t size);

const char* BLE_GetStateName(BluetoothState state);

// Cap on adverts a backend holds between polls; the oldest are dropped first.
static const uint32_t BLUETOOTH_MAX_QUEUED_ADVERTS = 1024;
