#if PLATFORM_WINDOWS && !defined(POLYPHASE_PLATFORM_ADDON)

// Windows backend: WinRT BluetoothLEAdvertisementWatcher through C++/WinRT.
//
// Every WinRT call happens on one worker thread that owns a multithreaded
// apartment, so nothing here depends on (or changes) how the main thread set up
// COM. The main thread only flips atomics and drains the advert queue.
//
// Keep engine headers out of this file: C++/WinRT and the engine both define
// plenty of short names.

#include "Bluetooth/Bluetooth.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Radios.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

#pragma comment(lib, "windowsapp")

using namespace winrt;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Radios;
using namespace winrt::Windows::Storage::Streams;

namespace
{
    std::thread                   sThread;
    std::atomic<bool>             sQuit{ false };
    std::atomic<bool>             sWantScan{ false };
    std::atomic<bool>             sWantActive{ true };
    std::atomic<bool>             sScanning{ false };
    std::atomic<BluetoothState>   sState{ BluetoothState::Unknown };

    std::mutex                    sQueueMutex;
    std::vector<BluetoothAdvert>  sQueue;

    std::string FormatAddress(uint64_t address)
    {
        char text[18];
        snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X",
            (unsigned)((address >> 40) & 0xFF), (unsigned)((address >> 32) & 0xFF),
            (unsigned)((address >> 24) & 0xFF), (unsigned)((address >> 16) & 0xFF),
            (unsigned)((address >> 8) & 0xFF),  (unsigned)(address & 0xFF));
        return std::string(text);
    }

    void OnReceived(const BluetoothLEAdvertisementReceivedEventArgs& args)
    {
        BluetoothAdvert advert;
        advert.mId = FormatAddress(args.BluetoothAddress());
        advert.mRssi = (int32_t)args.RawSignalStrengthInDBm();

        const BluetoothLEAdvertisementType type = args.AdvertisementType();
        advert.mConnectable =
            type == BluetoothLEAdvertisementType::ConnectableUndirected ||
            type == BluetoothLEAdvertisementType::ConnectableDirected;

        for (const BluetoothLEAdvertisementDataSection& section : args.Advertisement().DataSections())
        {
            IBuffer buffer = section.Data();
            const uint32_t size = buffer ? buffer.Length() : 0;
            const uint8_t* bytes = size > 0 ? buffer.data() : nullptr;
            BLE_ApplyAdStructure(section.DataType(), bytes, size, advert);
        }

        std::lock_guard<std::mutex> lock(sQueueMutex);
        if (sQueue.size() >= BLUETOOTH_MAX_QUEUED_ADVERTS)
            sQueue.erase(sQueue.begin(), sQueue.begin() + (sQueue.size() / 4));
        sQueue.push_back(std::move(advert));
    }

    BluetoothState QueryState()
    {
        try
        {
            BluetoothAdapter adapter = BluetoothAdapter::GetDefaultAsync().get();
            if (!adapter || !adapter.IsLowEnergySupported())
                return BluetoothState::Unsupported;

            Radio radio = adapter.GetRadioAsync().get();
            if (!radio)
                return BluetoothState::Unsupported;

            switch (radio.State())
            {
            case RadioState::On:       return BluetoothState::Ready;
            case RadioState::Off:      return BluetoothState::PoweredOff;
            case RadioState::Disabled: return BluetoothState::Unauthorized;
            default:                   return BluetoothState::Unknown;
            }
        }
        catch (...)
        {
            return BluetoothState::Unsupported;
        }
    }

    void ThreadMain()
    {
        try
        {
            init_apartment(apartment_type::multi_threaded);
        }
        catch (...)
        {
            sState.store(BluetoothState::Unsupported);
            return;
        }

        {
            BluetoothLEAdvertisementWatcher watcher{ nullptr };
            event_token receivedToken{};
            bool watching = false;
            bool watchingActive = true;
            int stateCountdown = 0;

            while (!sQuit.load())
            {
                // The radio can be switched off or on at any time.
                if (stateCountdown <= 0)
                {
                    sState.store(QueryState());
                    stateCountdown = 40;    // about every 2 seconds
                }
                --stateCountdown;

                const bool want = sWantScan.load() && sState.load() == BluetoothState::Ready;
                const bool wantActive = sWantActive.load();

                if (watching && (!want || wantActive != watchingActive))
                {
                    try
                    {
                        watcher.Received(receivedToken);
                        watcher.Stop();
                    }
                    catch (...) {}
                    watcher = nullptr;
                    watching = false;
                    sScanning.store(false);
                }

                if (want && !watching)
                {
                    try
                    {
                        watcher = BluetoothLEAdvertisementWatcher();
                        watcher.ScanningMode(wantActive ? BluetoothLEScanningMode::Active
                                                        : BluetoothLEScanningMode::Passive);
                        receivedToken = watcher.Received(
                            [](const BluetoothLEAdvertisementWatcher&,
                               const BluetoothLEAdvertisementReceivedEventArgs& args)
                            {
                                try { OnReceived(args); } catch (...) {}
                            });
                        watcher.Start();
                        watching = true;
                        watchingActive = wantActive;
                        sScanning.store(true);
                    }
                    catch (...)
                    {
                        watcher = nullptr;
                        sWantScan.store(false);
                        stateCountdown = 0;
                    }
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }

            if (watching)
            {
                try
                {
                    watcher.Received(receivedToken);
                    watcher.Stop();
                }
                catch (...) {}
            }
            sScanning.store(false);
        }

        uninit_apartment();
    }
}

void BLE_Initialize()
{
    if (sThread.joinable())
        return;

    sQuit.store(false);
    sThread = std::thread(ThreadMain);
}

void BLE_Shutdown()
{
    sWantScan.store(false);
    sQuit.store(true);
    if (sThread.joinable())
        sThread.join();

    std::lock_guard<std::mutex> lock(sQueueMutex);
    sQueue.clear();
}

BluetoothState BLE_GetState()
{
    return sState.load();
}

void BLE_RequestPermission()
{
    // Desktop apps need no permission prompt to scan.
}

bool BLE_StartScan(const BluetoothScanConfig& config)
{
    if (!sThread.joinable())
        return false;

    const BluetoothState state = sState.load();
    if (state == BluetoothState::Unsupported || state == BluetoothState::Unauthorized)
        return false;

    // Unknown and PoweredOff still arm the scan: it starts as soon as the
    // radio is ready.
    sWantActive.store(config.mActive);
    sWantScan.store(true);
    return true;
}

void BLE_StopScan()
{
    sWantScan.store(false);
}

bool BLE_IsScanning()
{
    return sWantScan.load();
}

void BLE_PollAdverts(std::vector<BluetoothAdvert>& outAdverts)
{
    std::lock_guard<std::mutex> lock(sQueueMutex);
    if (sQueue.empty())
        return;

    outAdverts.insert(outAdverts.end(), sQueue.begin(), sQueue.end());
    sQueue.clear();
}

#endif
