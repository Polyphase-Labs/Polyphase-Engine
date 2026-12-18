#if PLATFORM_ANDROID

// Android backend. The scanner itself is Java (android.bluetooth.le) and lives
// on PolyphaseActivity (Standalone/Android/app/src/main/java/com/you/appname/
// PolyphaseActivity.java, the "Bluetooth LE scan" section), matching the HTTP
// and camera bridges. The contract is poll based so no JNI call ever comes
// from Java into native:
//
//   int     bleGetState()            0 unknown, 1 unsupported, 2 unauthorized, 3 off, 4 ready
//   void    bleRequestPermission()
//   boolean bleStartScan(boolean)
//   void    bleStopScan()
//   byte[]  bleDrain()               packed adverts since the last call, or null
//
// Packed advert: u8 addressLength, address (ASCII), i8 rssi, u8 connectable,
// u16 payloadLength (little endian), payload (the raw advertising bytes).

#include "Bluetooth/Bluetooth.h"
#include "Engine.h"
#include "Log.h"
#include "System/System.h"
#include "System/SystemTypes.h"

#include <jni.h>

namespace
{
    BluetoothState sState = BluetoothState::Unknown;
    bool           sScanning = false;
    uint64_t       sLastPollUs = 0;
    uint64_t       sLastStateUs = 0;

    // Adverts are drained at most this often; the state a little less.
    const uint64_t kPollIntervalUs  = 50 * 1000;
    const uint64_t kStateIntervalUs = 500 * 1000;

    // Attaches the calling thread only when it is not attached already, and
    // only detaches what it attached.
    class ScopedJni
    {
    public:
        ScopedJni()
        {
            ANativeActivity* activity = GetEngineState()->mSystem.mActivity;
            if (activity == nullptr || activity->vm == nullptr)
                return;

            mVm = activity->vm;
            mActivity = activity->clazz;

            if (mVm->GetEnv((void**)&mEnv, JNI_VERSION_1_6) != JNI_OK)
            {
                mEnv = nullptr;
                if (mVm->AttachCurrentThread(&mEnv, nullptr) == JNI_OK)
                    mAttached = true;
                else
                    mEnv = nullptr;
            }

            if (mEnv != nullptr)
                mClass = mEnv->GetObjectClass(mActivity);
        }

        ~ScopedJni()
        {
            if (mEnv != nullptr && mClass != nullptr)
                mEnv->DeleteLocalRef(mClass);
            if (mAttached)
                mVm->DetachCurrentThread();
        }

        bool Valid() const { return mEnv != nullptr && mClass != nullptr; }

        jmethodID Method(const char* name, const char* signature)
        {
            jmethodID id = mEnv->GetMethodID(mClass, name, signature);
            if (id == nullptr)
                mEnv->ExceptionClear();
            return id;
        }

        // Swallows a Java exception so the next JNI call is legal.
        bool CheckException()
        {
            if (mEnv->ExceptionCheck())
            {
                mEnv->ExceptionClear();
                return true;
            }
            return false;
        }

        JNIEnv* mEnv = nullptr;
        jobject mActivity = nullptr;

    private:
        JavaVM* mVm = nullptr;
        jclass  mClass = nullptr;
        bool    mAttached = false;
    };

    BluetoothState StateFromJava(jint value)
    {
        switch (value)
        {
        case 1:  return BluetoothState::Unsupported;
        case 2:  return BluetoothState::Unauthorized;
        case 3:  return BluetoothState::PoweredOff;
        case 4:  return BluetoothState::Ready;
        default: return BluetoothState::Unknown;
        }
    }

    void RefreshState(ScopedJni& jni)
    {
        jmethodID method = jni.Method("bleGetState", "()I");
        if (method == nullptr)
        {
            sState = BluetoothState::Unsupported;
            return;
        }

        jint value = jni.mEnv->CallIntMethod(jni.mActivity, method);
        if (!jni.CheckException())
            sState = StateFromJava(value);
    }

    void Unpack(const uint8_t* data, uint32_t size, std::vector<BluetoothAdvert>& out)
    {
        uint32_t pos = 0;
        while (pos < size)
        {
            const uint32_t addressLength = data[pos++];
            if (pos + addressLength + 4 > size)
                break;

            BluetoothAdvert advert;
            advert.mId.assign((const char*)(data + pos), addressLength);
            pos += addressLength;

            advert.mRssi = (int32_t)(int8_t)data[pos++];
            advert.mConnectable = data[pos++] != 0;

            const uint32_t payloadLength = (uint32_t)data[pos] | ((uint32_t)data[pos + 1] << 8);
            pos += 2;
            if (pos + payloadLength > size)
                break;

            BLE_ParseAdvertPayload(data + pos, payloadLength, advert);
            pos += payloadLength;

            out.push_back(std::move(advert));
        }
    }
}

void BLE_Initialize()
{
    ScopedJni jni;
    if (jni.Valid())
        RefreshState(jni);
}

void BLE_Shutdown()
{
    BLE_StopScan();
}

BluetoothState BLE_GetState()
{
    return sState;
}

void BLE_RequestPermission()
{
    ScopedJni jni;
    if (!jni.Valid())
        return;

    jmethodID method = jni.Method("bleRequestPermission", "()V");
    if (method != nullptr)
    {
        jni.mEnv->CallVoidMethod(jni.mActivity, method);
        jni.CheckException();
    }

    RefreshState(jni);
}

bool BLE_StartScan(const BluetoothScanConfig& config)
{
    ScopedJni jni;
    if (!jni.Valid())
        return false;

    jmethodID method = jni.Method("bleStartScan", "(Z)Z");
    if (method == nullptr)
        return false;

    jboolean ok = jni.mEnv->CallBooleanMethod(jni.mActivity, method, (jboolean)(config.mActive ? JNI_TRUE : JNI_FALSE));
    if (jni.CheckException())
        ok = JNI_FALSE;

    sScanning = (ok == JNI_TRUE);
    RefreshState(jni);

    if (!sScanning)
        LogWarning("Bluetooth scan did not start (state: %s).", BLE_GetStateName(sState));

    return sScanning;
}

void BLE_StopScan()
{
    if (!sScanning)
        return;

    sScanning = false;

    ScopedJni jni;
    if (!jni.Valid())
        return;

    jmethodID method = jni.Method("bleStopScan", "()V");
    if (method != nullptr)
    {
        jni.mEnv->CallVoidMethod(jni.mActivity, method);
        jni.CheckException();
    }
}

bool BLE_IsScanning()
{
    return sScanning;
}

void BLE_PollAdverts(std::vector<BluetoothAdvert>& outAdverts)
{
    const uint64_t now = SYS_GetTimeMicroseconds();
    const bool pollAdverts = sScanning && (now - sLastPollUs >= kPollIntervalUs);
    const bool pollState = (now - sLastStateUs >= kStateIntervalUs);

    if (!pollAdverts && !pollState)
        return;

    ScopedJni jni;
    if (!jni.Valid())
        return;

    if (pollState)
    {
        sLastStateUs = now;
        RefreshState(jni);
    }

    if (!pollAdverts)
        return;

    sLastPollUs = now;

    jmethodID method = jni.Method("bleDrain", "()[B");
    if (method == nullptr)
        return;

    jbyteArray packed = (jbyteArray)jni.mEnv->CallObjectMethod(jni.mActivity, method);
    if (jni.CheckException() || packed == nullptr)
        return;

    const jsize size = jni.mEnv->GetArrayLength(packed);
    if (size > 0)
    {
        jbyte* bytes = jni.mEnv->GetByteArrayElements(packed, nullptr);
        if (bytes != nullptr)
        {
            Unpack((const uint8_t*)bytes, (uint32_t)size, outAdverts);
            jni.mEnv->ReleaseByteArrayElements(packed, bytes, JNI_ABORT);
        }
    }

    jni.mEnv->DeleteLocalRef(packed);
}

#endif
