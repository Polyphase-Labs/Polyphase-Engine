#if EDITOR

#include "BuildProfile.h"

void BuildProfile::LoadFromJson(const rapidjson::Value& value)
{
    if (value.HasMember("id") && value["id"].IsUint())
    {
        mId = value["id"].GetUint();
    }

    if (value.HasMember("name") && value["name"].IsString())
    {
        mName = value["name"].GetString();
    }

    if (value.HasMember("platform") && value["platform"].IsInt())
    {
        mTargetPlatform = static_cast<Platform>(value["platform"].GetInt());
    }

    if (value.HasMember("targetId") && value["targetId"].IsString())
    {
        mTargetId = value["targetId"].GetString();
    }
    else
    {
        mTargetId.clear();
    }

    mTargetOptions.clear();
    if (value.HasMember("targetOptions") && value["targetOptions"].IsObject())
    {
        const rapidjson::Value& opts = value["targetOptions"];
        for (auto it = opts.MemberBegin(); it != opts.MemberEnd(); ++it)
        {
            if (it->name.IsString() && it->value.IsString())
            {
                mTargetOptions[it->name.GetString()] = it->value.GetString();
            }
        }
    }

    if (value.HasMember("embedded") && value["embedded"].IsBool())
    {
        mEmbedded = value["embedded"].GetBool();
    }

    // Absent in profiles saved before Static Content existed -- those keep
    // building Moddable, which is the pre-existing behaviour.
    if (value.HasMember("staticContent") && value["staticContent"].IsBool())
    {
        mStaticContent = value["staticContent"].GetBool();
    }

    if (value.HasMember("contentPak") && value["contentPak"].IsBool())
    {
        mContentPak = value["contentPak"].GetBool();
    }

    if (value.HasMember("outputDirectory") && value["outputDirectory"].IsString())
    {
        mOutputDirectory = value["outputDirectory"].GetString();
    }

    if (value.HasMember("useDocker") && value["useDocker"].IsBool())
    {
        mUseDocker = value["useDocker"].GetBool();
    }

    if (value.HasMember("openDirectoryOnFinish") && value["openDirectoryOnFinish"].IsBool())
    {
        mOpenDirectoryOnFinish = value["openDirectoryOnFinish"].GetBool();
    }
}

void BuildProfile::SaveToJson(rapidjson::Document& doc, rapidjson::Value& value) const
{
    rapidjson::Document::AllocatorType& allocator = doc.GetAllocator();

    value.SetObject();
    value.AddMember("id", mId, allocator);
    value.AddMember("name", rapidjson::Value(mName.c_str(), allocator), allocator);
    value.AddMember("platform", static_cast<int>(mTargetPlatform), allocator);
    if (!mTargetId.empty())
    {
        value.AddMember("targetId", rapidjson::Value(mTargetId.c_str(), allocator), allocator);
    }
    if (!mTargetOptions.empty())
    {
        rapidjson::Value opts(rapidjson::kObjectType);
        for (const auto& kv : mTargetOptions)
        {
            opts.AddMember(rapidjson::Value(kv.first.c_str(), allocator),
                           rapidjson::Value(kv.second.c_str(), allocator),
                           allocator);
        }
        value.AddMember("targetOptions", opts, allocator);
    }
    value.AddMember("embedded", mEmbedded, allocator);
    value.AddMember("staticContent", mStaticContent, allocator);
    value.AddMember("contentPak", mContentPak, allocator);
    value.AddMember("outputDirectory", rapidjson::Value(mOutputDirectory.c_str(), allocator), allocator);
    value.AddMember("useDocker", mUseDocker, allocator);
    value.AddMember("openDirectoryOnFinish", mOpenDirectoryOnFinish, allocator);
}

const char* GetPlatformOutputExtension(Platform platform)
{
    switch (platform)
    {
        case Platform::Windows:  return ".exe";
        case Platform::Linux:    return ".elf";
        case Platform::Android:  return ".apk";
        case Platform::GameCube: return ".dol";
        case Platform::Wii:      return ".dol";
        case Platform::N3DS:     return ".3dsx";
        case Platform::Mac:      return ".macho"; // loose Mach-O; the .app is built by PostPackage
        default:                 return "";
    }
}

bool PlatformRequiresDockerOnWindows(Platform platform)
{
    return false;
    switch (platform)
    {
        case Platform::GameCube:
        case Platform::Wii:
            return true;
        default:
            return false;
    }
}

bool PlatformUsesShaderFiles(Platform platform)
{
    switch (platform)
    {
        case Platform::Windows:
        case Platform::Linux:
        case Platform::Mac:
        case Platform::Android:
            return true;
        default:
            return false;
    }
}

bool PlatformSupportsRun(Platform platform)
{
    switch (platform)
    {
        case Platform::GameCube:
        case Platform::Wii:
        case Platform::N3DS:
        case Platform::Android:
            return true;
        // A desktop build runs when it is for the computer the editor is on.
#if PLATFORM_WINDOWS
        case Platform::Windows:
            return true;
#elif PLATFORM_LINUX
        case Platform::Linux:
            return true;
#elif PLATFORM_MAC
        case Platform::Mac:
            return true;
#endif
        default:
            return false;
    }
}

#endif
