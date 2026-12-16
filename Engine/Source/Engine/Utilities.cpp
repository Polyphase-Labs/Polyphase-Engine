#include "Utilities.h"
#include "Log.h"
#include "Constants.h"
#include "Renderer.h"
#include "Maths.h"
#include "Engine.h"
#include "TableDatum.h"
#include "AssetManager.h"
#include "NodePath.h"
#include "Assets/Scene.h"
#include "Nodes/3D/StaticMesh3d.h"

#include <algorithm>
#include <iostream>
#include <fstream>
#include <ctype.h>

#include <sys/types.h>
#include <sys/stat.h>

#include "System/System.h"
#include "Input/Input.h"

#include <btBulletDynamicsCommon.h>

#include "Script.h"

#if LUA_ENABLED
#include "LuaBindings/Vector_Lua.h"
#include "LuaBindings/Asset_Lua.h"
#include "LuaBindings/Node_Lua.h"
#include "LuaBindings/Widget_Lua.h"
#endif

using namespace std;

Platform GetPlatform()
{
#if PLATFORM_WINDOWS
    return Platform::Windows;
#elif PLATFORM_LINUX
    return Platform::Linux;
#elif PLATFORM_ANDROID
    return Platform::Android;
#elif PLATFORM_GAMECUBE
    return Platform::GameCube;
#elif PLATFORM_WII
    return Platform::Wii;
#elif PLATFORM_3DS
    return Platform::N3DS;
#elif PLATFORM_MAC
    return Platform::Mac;
#else
    return Platform::Count;
#endif
}

bool IsPlatformConsole(Platform platform)
{
    return platform == Platform::GameCube ||
        platform == Platform::Wii ||
        platform == Platform::N3DS;
}

std::string StringToLower(const std::string& str)
{
    std::string ret;
    for (uint32_t i = 0; i < str.size(); ++i)
    {
        ret.push_back(tolower(str[i]));
    }

    return ret;
}

std::string StringToUpper(const std::string& str)
{
    std::string ret;
    for (uint32_t i = 0; i < str.size(); ++i)
    {
        ret.push_back(toupper(str[i]));
    }

    return ret;
}

std::string GetCurrentDirectoryPath()
{
    return SYS_GetCurrentDirectoryPath();
}

void SetWorkingDirectory(const std::string& dirPath)
{
    SYS_SetWorkingDirectory(dirPath);
}

bool DoesDirExist(const char* dirPath)
{
    struct stat info;
    bool isDir = false;

    int32_t retStatus = stat(dirPath, &info);

    if (retStatus == 0)
    {
        isDir = info.st_mode & S_IFDIR;
    }

    return isDir;
}

void CreateDir(const char* dirPath)
{
    SYS_CreateDirectory(dirPath);
}

void RemoveDir(const char* dirPath)
{
    SYS_RemoveDirectory(dirPath);
}

std::string GetDirShortName(const std::string& dirName)
{
    std::string shortName = dirName;
    size_t slash1 = shortName.find_last_of("/\\", shortName.size() - 2);
    size_t slash2 = shortName.find_last_of("/\\");

    if (slash1 != std::string::npos &&
        slash2 != std::string::npos)
    {
        shortName = shortName.substr(slash1 + 1, (slash2 - slash1 - 1));
    }

    return shortName;
}

void CreateSymLink(const std::string& original, const std::string& link)
{
#if PLATFORM_WINDOWS
    std::string absOriginal = SYS_GetAbsolutePath(original);
    std::string linkOriginal = SYS_GetAbsolutePath(link);
    SYS_Exec(std::string("mklink /J " + linkOriginal + " " + absOriginal).c_str());
#else
    SYS_Exec(std::string("ln -s " + original + " " + link).c_str());
#endif
}

btCollisionShape* CloneCollisionShape(const btCollisionShape* srcShape)
{
    btCollisionShape* retShape = nullptr;

    if (srcShape != nullptr)
    {
        uint32_t numShapes = 0;
        std::vector<btCollisionShape*> dstShapes;
        std::vector<const btCollisionShape*> srcShapes;

        const btCompoundShape* compoundShape = nullptr;

        // Determine number of shapes we need to copy
        if (srcShape->isCompound())
        {
            compoundShape = static_cast<const btCompoundShape*>(srcShape);
            numShapes = compoundShape->getNumChildShapes();

            for (uint32_t i = 0; i < numShapes; ++i)
            {
                srcShapes.push_back(compoundShape->getChildShape(i));
            }
        }
        else
        {
            numShapes = 1;
            srcShapes.push_back(srcShape);
        }

        OCT_ASSERT(srcShapes.size() == numShapes);
        dstShapes.resize(numShapes);

        // Copy shapes
        for (uint32_t i = 0; i < numShapes; ++i)
        {
            switch (srcShapes[i]->getShapeType())
            {
            case BOX_SHAPE_PROXYTYPE:
            {
                const btBoxShape* srcBox = (const btBoxShape*)srcShapes[i];
                dstShapes[i] = new btBoxShape(srcBox->getHalfExtentsWithMargin());
                break;
            }
            case SPHERE_SHAPE_PROXYTYPE:
            {
                const btSphereShape* srcSphere = (const btSphereShape*)srcShapes[i];
                dstShapes[i] = new btSphereShape(srcSphere->getRadius());
                break;
            }
            case CONVEX_HULL_SHAPE_PROXYTYPE:
            {
                const btConvexHullShape* srcHull = (const btConvexHullShape*)srcShapes[i];
                dstShapes[i] = new btConvexHullShape((const btScalar*)srcHull->getPoints(), srcHull->getNumPoints(), sizeof(btVector3));
                break;
            }
            case EMPTY_SHAPE_PROXYTYPE:
            {
                dstShapes[i] = new btEmptyShape();
                break;
            }

            case COMPOUND_SHAPE_PROXYTYPE:
            {
                dstShapes[i] = CloneCollisionShape(srcShapes[i]);
                break;
            }
            }
        }

        // If num shapes > 1, create a new compound shape and add all shapes to it.
        if (compoundShape != nullptr)
        {
            retShape = new btCompoundShape();
            for (uint32_t i = 0; i < numShapes; ++i)
            {
                static_cast<btCompoundShape*>(retShape)->addChildShape(compoundShape->getChildTransform(i), dstShapes[i]);
            }
        }
        else
        {
            retShape = dstShapes[0];
        }
    }
    else
    {
        retShape = new btEmptyShape();
    }

    return retShape;
}

void DestroyCollisionShape(btCollisionShape* shape)
{
    if (shape != nullptr)
    {
        if (shape->isCompound())
        {
            btCompoundShape* compoundShape = static_cast<btCompoundShape*>(shape);
            uint32_t numShape = compoundShape->getNumChildShapes();

            for (uint32_t i = 0; i < numShape; ++i)
            {
                DestroyCollisionShape(compoundShape->getChildShape(i));
            }
        }
        
        delete shape;
    }
}

static int32_t sDebugConvexCollisionMeshIndex = 0;

void DebugDrawCollisionShape(btCollisionShape* collisionShape, Node3D* node, const glm::mat4& parentTransform, std::vector<DebugDraw>* inoutDraws)
{
    std::vector<btCollisionShape*> collisionShapes;
    std::vector<glm::mat4> collisionTransforms;

    Primitive3D* prim3d = node ? node->As<Primitive3D>() : nullptr;
    StaticMesh3D* mesh3d = node ? node->As<StaticMesh3D>() : nullptr;
    StaticMesh* staticMesh = mesh3d ? mesh3d->GetStaticMesh() : nullptr;

    glm::vec3 invScale = 1.0f / BulletToGlm(collisionShape->getLocalScaling()); // GetWorldScale();

    int shapeType = collisionShape->getShapeType();

    if (shapeType == EMPTY_SHAPE_PROXYTYPE)
        return;

    if (shapeType == COMPOUND_SHAPE_PROXYTYPE)
    {
        sDebugConvexCollisionMeshIndex = 0;
    }

    DebugDraw debugDraw;
    glm::mat4 shapeTransform = glm::mat4(1);

    switch (shapeType)
    {
    case BOX_SHAPE_PROXYTYPE:
    {
        // Assuming that default cube mesh has half extents equal to 1,1,1
        btBoxShape* boxShape = static_cast<btBoxShape*>(collisionShape);
        btVector3 halfExtents = boxShape->getHalfExtentsWithMargin();

        shapeTransform = glm::scale(shapeTransform, invScale);
        shapeTransform = glm::scale(shapeTransform, { halfExtents.x(), halfExtents.y(), halfExtents.z() });

        debugDraw.mMesh = LoadAsset<StaticMesh>("SM_Cube");
        break;
    }
    case SPHERE_SHAPE_PROXYTYPE:
    {
        // Assuming that default sphere mesh has a radius of 1
        btSphereShape* sphereShape = static_cast<btSphereShape*>(collisionShape);
        float radius = sphereShape->getRadius();

        shapeTransform = glm::scale(shapeTransform, invScale);
        shapeTransform = glm::scale(shapeTransform, { radius, radius, radius });

        debugDraw.mMesh = LoadAsset<StaticMesh>("SM_Sphere");
        break;
    }
    case CONVEX_HULL_SHAPE_PROXYTYPE:
    {
#if CREATE_CONVEX_COLLISION_MESH
        if (sDebugConvexCollisionMeshIndex < staticMesh->mCollisionMeshes.size())
        {
            // We only create StaticMesh objects for convex hulls when in editor.
            debugDraw.mMesh = staticMesh->mCollisionMeshes[sDebugConvexCollisionMeshIndex];
            staticMesh->mCollisionMeshes[sDebugConvexCollisionMeshIndex]->GetBounds();
            ++sDebugConvexCollisionMeshIndex;
        }
#endif
        break;
    }
    case SCALED_TRIANGLE_MESH_SHAPE_PROXYTYPE:
    {
        debugDraw.mMesh = staticMesh;

        break;
    }
    case COMPOUND_SHAPE_PROXYTYPE:
    {
        btCompoundShape* compoundShape = static_cast<btCompoundShape*>(collisionShape);

        for (int32_t i = 0; i < compoundShape->getNumChildShapes(); ++i)
        {
            btCollisionShape* childShape = compoundShape->getChildShape(i);
            collisionShapes.push_back(childShape);
            const btTransform& bTransform = compoundShape->getChildTransform(i);
            btQuaternion bRotation = bTransform.getRotation();
            btVector3 bPosition = bTransform.getOrigin();

            glm::quat rotation = glm::quat(bRotation.w(), bRotation.x(), bRotation.y(), bRotation.z());
            glm::vec3 position = { bPosition.x(), bPosition.y(), bPosition.z() };
            glm::vec3 scale = glm::vec3(1.0f, 1.0f, 1.0f);

            // Compound shapes scale their children immediately??
            // I mean, setLocalScale() on a compound shape will iterate through children and 
            // call setLocalScale() on them... This is not what I would expect.
            //if (childShape->getShapeType() == SCALED_TRIANGLE_MESH_SHAPE_PROXYTYPE)
            {
                scale = BulletToGlm(childShape->getLocalScaling());
            }

            glm::mat4 colTransform = glm::mat4(1);
            colTransform = glm::scale(invScale);
            colTransform = glm::translate(colTransform, position);
            colTransform *= glm::toMat4(rotation);
            colTransform = glm::scale(colTransform, scale);
            collisionTransforms.push_back(colTransform);

            DebugDrawCollisionShape(childShape, node, parentTransform * colTransform, inoutDraws);
        }
        break;
    }
    }

    if (shapeType != COMPOUND_SHAPE_PROXYTYPE)
    {
        debugDraw.mTransform = parentTransform * shapeTransform;
        debugDraw.mColor = prim3d->GetCollisionDebugColor();

        if (inoutDraws)
        {
            inoutDraws->push_back(debugDraw);
        }
        else
        {
            Renderer::Get()->AddDebugDraw(debugDraw);
        }
    }
}

uint32_t OctHashString(const char* key)
{
    // Using the "CRC" variant from this website:
    // https://www.cs.hmc.edu/~geoff/classes/hmc.cs070.200101/homework10/hashfuncs.html
    OCT_ASSERT(key != nullptr);

    uint32_t h = 0;
    const char* keyChar = key;

    while (*keyChar != 0)
    {
        uint32_t ki = uint32_t(*keyChar);
        uint32_t highOrder = h & 0xf8000000;
        h = h << 5;
        h = h ^ (highOrder >> 27);
        h = h ^ ki;

        ++keyChar;
    }

    return h;
}

void GatherAllNodeNames(std::vector<std::string>& outNames)
{
    outNames.clear();
    const std::vector<Factory*>& nodeFactories = Node::GetFactoryList();

    for (uint32_t i = 0; i < nodeFactories.size(); ++i)
    {
        outNames.push_back(nodeFactories[i]->GetClassName());
    }
}

Property* FindProperty(std::vector<Property>& props, const std::string& name)
{
    Property* prop = nullptr;

    for (uint32_t i = 0; i < props.size(); ++i)
    {
        if (props[i].mName == name)
        {
            prop = &props[i];
            break;
        }
    }

    return prop;
}

void CopyPropertyValues(std::vector<Property>& dstProps, const std::vector<Property>& srcProps)
{
    for (uint32_t i = 0; i < srcProps.size(); ++i)
    {
        const Property* srcProp = &srcProps[i];
        Property* dstProp = nullptr;

        for (uint32_t j = 0; j < dstProps.size(); ++j)
        {
            if (dstProps[j].mName == srcProp->mName &&
                dstProps[j].mType == srcProp->mType)
            {
                dstProp = &dstProps[j];
                break;
            }
        }

        if (dstProp != nullptr)
        {
            if (dstProp->IsVector())
            {
                dstProp->ResizeVector(srcProp->GetCount());
            }
            else if (dstProp->mCount != srcProp->mCount)
            {
                // Count mismatch on a non-vector property — skip copy and keep default.
                continue;
            }

            dstProp->SetValue(srcProp->mData.vp, 0, srcProp->mCount);

            // Copy extra data (needed for node paths). Require IsValid() to
            // match the Property copy-ctor / DeepCopy / WriteStream guards --
            // an allocated-but-empty mExtra can produce a Datum with mType ==
            // Count that later serialization paths choke on.
            if (srcProp->mExtra != nullptr && srcProp->mExtra->IsValid())
            {
                dstProp->CreateExtraData();
                *dstProp->mExtra = *srcProp->mExtra;
            }
        }
    }
}

uint32_t GetStringSerializationSize(const std::string& str)
{
    return uint32_t(STREAM_STRING_LEN_BYTES + str.length());
}

const char* GetPlatformString(Platform platform)
{
    const char* retString = "Unknown";

    switch (platform)
    {
    case Platform::Windows: retString = "Windows"; break;
    case Platform::Linux: retString = "Linux"; break;
    case Platform::Android: retString = "Android"; break;
    case Platform::GameCube: retString = "GameCube"; break;
    case Platform::Wii: retString = "Wii"; break;
    case Platform::N3DS: retString = "3DS"; break;
    case Platform::Psp: retString = "PSP"; break;
    case Platform::Mac: retString = "Mac"; break;
    default: break;
    }

    return retString;
}

uint8_t ConvertKeyCodeToChar(uint8_t keyCode, bool shiftDown)
{
    uint8_t retChar = 0;
    retChar = INP_ConvertKeyCodeToChar(keyCode);

    if (retChar >= 'A' &&
        retChar <= 'Z' &&
        !shiftDown)
    {
        // If not shifted, make the character lower-case.
        // TODO: handle caps lock state.
        retChar += 32;
    }
    else if (shiftDown)
    {
        switch (retChar)
        {
        case '`': retChar = '~'; break;
        case '1': retChar = '!'; break;
        case '2': retChar = '@'; break;
        case '3': retChar = '#'; break;
        case '4': retChar = '$'; break;
        case '5': retChar = '%'; break;
        case '6': retChar = '^'; break;
        case '7': retChar = '&'; break;
        case '8': retChar = '*'; break;
        case '9': retChar = '('; break;
        case '0': retChar = ')'; break;
        case '-': retChar = '_'; break;
        case '=': retChar = '+'; break;
        case '[': retChar = '{'; break;
        case ']': retChar = '}'; break;
        case '\\': retChar = '|'; break;
        case ';': retChar = ':'; break;
        case '\'': retChar = '\"'; break;
        case ',': retChar = '<'; break;
        case '.': retChar = '>'; break;
        case '/': retChar = '?'; break;
        }
    }

    return retChar;
}


glm::mat4 MakeTransform(glm::vec3 translation, glm::vec3 rotation, glm::vec3 scale)
{
    glm::mat4 transform = glm::mat4(1);

    glm::quat rotQuat = glm::quat(rotation * DEGREES_TO_RADIANS);

    transform = glm::translate(transform, translation);
    transform *= glm::toMat4(rotQuat);
    transform = glm::scale(transform, scale);

    return transform;
}

btTransform MakeBulletTransform(glm::vec3 translation, glm::vec3 rotationDegrees)
{
    btTransform retTransform;

    glm::quat rotQuat = glm::quat(rotationDegrees * DEGREES_TO_RADIANS);
    glm::vec3 pos = translation;

    btQuaternion bRotation = btQuaternion(rotQuat.x, rotQuat.y, rotQuat.z, rotQuat.w);
    btVector3 bPosition = { pos.x, pos.y, pos.z };
    retTransform = btTransform(bRotation, bPosition);

    return retTransform;
}

void GatherNonDefaultProperties(Node* node, std::vector<Property>& props, NodePtr refNode)
{
    bool existingRefNode = refNode.IsValid();

    std::vector<Property> extProps;
    node->GatherProperties(extProps);

    Scene* scene = node->IsSceneLinked(false) ? node->GetScene() : nullptr;

    {
        // For native nodes, determine which properties are different than the defaults
        // and only save those to reduce storage/memory of the scene.
        if (refNode == nullptr)
        {
            refNode = scene ? scene->Instantiate() : Node::Construct(node->GetType());
        }

        OCT_ASSERT(refNode != nullptr);

        std::vector<Property> defaultProps;
        refNode->GatherProperties(defaultProps);

        props.reserve(extProps.size());
        for (uint32_t i = 0; i < extProps.size(); ++i)
        {
            Property* defaultProp = FindProperty(defaultProps, extProps[i].mName);

            // Function properties are editor-only buttons with no data — skip serialization.
            if (extProps[i].mType == DatumType::Function)
            {
                continue;
            }

            // Skip Asset properties where both values are transient. Transient assets
            // (e.g. inline MaterialLite overrides) can't be serialized by reference — they
            // get written as null. Their data is already preserved through ExtraData/LoadStream,
            // so saving them as property overrides would incorrectly null out the asset on load.
            // Vector-of-asset properties (e.g. SpriteAnimator's Animations) skip this check —
            // GetAsset() asserts when the vector is empty, and the transient-shortcut here is
            // only meaningful for single-asset slots like inline material overrides anyway.
            //
            // Both Asset pointers are validated via AssetManager::IsAssetLive before
            // dereferencing. A subscene-linked node with a stale AssetRef pointing at
            // freed memory would otherwise AV inside IsTransient() (Asset::mTransient
            // read against a 0xDD-filled block). Same guard applies to the Datum
            // inequality below because operator!= for Asset Datums compares pointers
            // but downstream save code will still deref survivors — safer to treat
            // dangling-vs-anything as "no override needed" and move on.
            if (extProps[i].mType == DatumType::Asset && defaultProp != nullptr
                && !extProps[i].IsVector() && !defaultProp->IsVector()
                && extProps[i].GetCount() > 0 && defaultProp->GetCount() > 0)
            {
                Asset* curAsset = extProps[i].GetAsset();
                Asset* defAsset = defaultProp->GetAsset();

                AssetManager* am = AssetManager::Get();
                bool curLive = (curAsset == nullptr) || (am && am->IsAssetLive(curAsset));
                bool defLive = (defAsset == nullptr) || (am && am->IsAssetLive(defAsset));

                if (!curLive || !defLive)
                {
                    LogWarning("GatherNonDefaultProperties: dangling Asset* on '%s' (%s%s); skipping",
                               extProps[i].mName.c_str(),
                               curLive ? "" : "cur ",
                               defLive ? "" : "def");
                    continue;
                }

                if (curAsset != nullptr && curAsset->IsTransient() &&
                    defAsset != nullptr && defAsset->IsTransient())
                {
                    continue;
                }
            }

            if (defaultProp == nullptr ||
                (extProps[i].mType == DatumType::Asset && scene == nullptr && !existingRefNode) ||
                extProps[i] != *defaultProp)
            {
                props.push_back(Property());
                Property& prop = props.back();
                prop.DeepCopy(extProps[i], true);

                if (IsNodeDatumType(prop.mType))
                {
                    prop.CreateExtraData();
                    prop.mExtra->Destroy();

                    for (uint32_t index = 0; index < prop.GetCount(); ++index)
                    {
                        std::string path = FindRelativeNodePath(node, prop.GetNode(index).Get());
                        prop.mExtra->PushBack(path);
                    }
                }
            }
        }
    }
}

static uint64_t MixNodeIds(uint64_t outer, uint64_t inner)
{
    uint64_t x = outer ^ (inner + 0x9E3779B97F4A7C15ull + (outer << 6) + (outer >> 2));
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x != 0 ? x : 1;
}

uint64_t GetSubSceneNodeKey(Node* sceneRoot, Node* node)
{
    if (sceneRoot == nullptr || node == nullptr || node == sceneRoot)
        return 0;

    uint64_t key = node->GetPersistentUuid();
    if (key == 0)
        return 0;

    for (Node* parent = node->GetParent(); parent != nullptr && parent != sceneRoot; parent = parent->GetParent())
    {
        if (parent->GetScene() != nullptr)
        {
            if (parent->GetPersistentUuid() == 0)
                return 0;
            key = MixNodeIds(parent->GetPersistentUuid(), key);
        }
    }
    return key;
}

// chain holds the ids of the nested instance roots above `current`, outermost first.
static Node* FindSubSceneNodeByKey(Node* current, uint64_t key, std::vector<uint64_t>& chain)
{
    for (uint32_t i = 0; i < current->GetNumChildren(); ++i)
    {
        Node* child = current->GetChild(i);
        uint64_t childKey = child->GetPersistentUuid();
        if (childKey != 0)
        {
            for (size_t c = chain.size(); c-- > 0;)
                childKey = MixNodeIds(chain[c], childKey);
            if (childKey == key)
                return child;
        }

        const bool nested = child->GetScene() != nullptr && child->GetPersistentUuid() != 0;
        if (nested)
            chain.push_back(child->GetPersistentUuid());
        Node* found = FindSubSceneNodeByKey(child, key, chain);
        if (nested)
            chain.pop_back();
        if (found != nullptr)
            return found;
    }
    return nullptr;
}

Node* FindSubSceneNode(Node* sceneRoot, uint64_t key, const std::string& path)
{
    if (sceneRoot == nullptr)
        return nullptr;

    if (key != 0)
    {
        std::vector<uint64_t> chain;
        if (Node* found = FindSubSceneNodeByKey(sceneRoot, key, chain))
            return found;
    }

    return path.empty() ? nullptr : ResolveNodePath(sceneRoot, path);
}

#if EDITOR
std::vector<std::string>& GetUnresolvedSubSceneOverrides()
{
    static std::vector<std::string> sUnresolved;
    return sUnresolved;
}

// "<instance>\t<path under it of the node to look at>\t<what went wrong, for a person>"
static std::string DescribeLostSubSceneOverride(Node* sceneRoot, const std::string& path)
{
    Scene* scene = sceneRoot->GetScene();
    const std::string sceneName = scene != nullptr ? scene->GetName() : std::string("the linked scene");

    Node* parent = sceneRoot;
    std::string missing;
    std::string lookAt;
    size_t start = 0;
    while (start <= path.size())
    {
        size_t end = path.find('/', start);
        if (end == std::string::npos)
            end = path.size();
        const std::string token = path.substr(start, end - start);
        start = end + 1;
        if (token.empty())
            continue;

        Node* child = parent->FindChild(token, false);
        if (child == nullptr)
        {
            missing = token;
            break;
        }
        parent = child;
        lookAt += (lookAt.empty() ? "" : "/") + token;
    }

    std::string text = sceneRoot->GetName() + ": changes saved for \"" + path + "\" are not applied. ";
    if (missing.empty())
    {
        text += "That node is no longer in " + sceneName + ".";
    }
    else
    {
        text += sceneName + " has no \"" + missing + "\"";
        if (parent != sceneRoot)
            text += " under \"" + parent->GetName() + "\"";

        std::string renamed;
        int32_t matches = 0;
        for (uint32_t i = 0; i < parent->GetNumChildren(); ++i)
        {
            const std::string& name = parent->GetChild((int32_t)i)->GetName();
            const size_t common = name.size() < missing.size() ? name.size() : missing.size();
            if (common >= 3 && name.compare(0, common, missing, 0, common) == 0)
            {
                renamed = name;
                ++matches;
            }
        }

        if (matches == 1)
            lookAt += (lookAt.empty() ? "" : "/") + renamed;

        if (matches == 1)
            text += ". It looks renamed to \"" + renamed + "\": name it \"" + missing + "\" again in " + sceneName + " to get them back.";
        else
            text += ": it was renamed or deleted there.";
    }
    text += " Saving this scene discards them.";
    return sceneRoot->GetName() + "\t" + lookAt + "\t" + text;
}
#endif

// Pure structural walk from sceneRoot down to target, building a "/"-joined
// child-name path. Bypasses FindRelativeNodePath/GetSubRoot entirely so it's
// resilient to addon nodes with custom sub-root semantics. Returns "" only
// when target is not actually a descendant of sceneRoot.
static bool BuildDescendantPath(Node* current, Node* target, std::string& outPath)
{
    if (current == nullptr || target == nullptr)
        return false;

    for (uint32_t i = 0; i < current->GetNumChildren(); ++i)
    {
        Node* child = current->GetChild(i);
        if (child == target)
        {
            outPath = child->GetName();
            return true;
        }

        std::string sub;
        if (BuildDescendantPath(child, target, sub))
        {
            outPath = child->GetName() + "/" + sub;
            return true;
        }
    }
    return false;
}

void GatherSubSceneOverrides(Node* node, Node* sceneRoot, std::vector<SubSceneOverride>& overs,
                             Node* defaultSceneRoot)
{
    OCT_ASSERT(sceneRoot);

    if (node == nullptr)
        return;

    OCT_ASSERT(node != sceneRoot);

    // One default instance serves this node and every descendant. This used
    // to be re-instantiated per visited node, which made a save or open of a
    // scene containing a large linked scene instantiate that scene once for
    // each of its nodes (hundreds of full tree builds, each pumping the
    // "Instantiating scene tree..." progress bar).
    NodePtr ownedDefaultRoot;
    if (defaultSceneRoot == nullptr)
    {
        Scene* srcScene = sceneRoot->GetScene();
        ownedDefaultRoot = srcScene ? srcScene->Instantiate() : nullptr;
        defaultSceneRoot = ownedDefaultRoot.Get();
    }
    if (defaultSceneRoot == nullptr)
        return;

    SubSceneOverride over;
    over.mNodeKey = GetSubSceneNodeKey(sceneRoot, node);
    over.mPath = FindRelativeNodePath(sceneRoot, node);

    // FindRelativeNodePath can return "" inside a scene-linked sub-tree when
    // the SubRoot/parent linkage trips up the path walker (e.g. addon-
    // provided nodes whose GetSubRoot semantics differ from stock nodes).
    // For direct children of sceneRoot we can recover by using the child's
    // own name as the path.
    if (over.mPath == "" && node->GetParent() == sceneRoot)
    {
        over.mPath = node->GetName();
    }

    // Deeper-descendant fallback: walk sceneRoot's tree by pointer identity
    // and build the child-name path. Without this, overrides on any
    // grandchild of an "exotic" sub-root are silently dropped — the
    // inspector edit lives in memory but isn't recorded, so the next
    // refresh reverts the value to the linked scene's default.
    if (over.mPath == "")
    {
        BuildDescendantPath(sceneRoot, node, over.mPath);
    }

    if (over.mPath == "" && over.mNodeKey == 0)
    {
        // node really isn't a descendant of sceneRoot (e.g. a transient node
        // not yet parented). Still recurse so we don't miss its children.
        for (uint32_t i = 0; i < node->GetNumChildren(); ++i)
        {
            GatherSubSceneOverrides(node->GetChild(i), sceneRoot, overs, defaultSceneRoot);
        }
        return;
    }

    // By id first, so a node renamed in the instance or in the linked scene is still
    // matched to its counterpart; by path for scenes whose nodes predate ids.
    NodePtr defaultNode = ResolvePtr(FindSubSceneNode(defaultSceneRoot, over.mNodeKey, over.mPath));

    if (defaultNode == nullptr)
    {
        // Node exists in the instance but not in the base scene (e.g. added
        // as an extra child of the sub-scene root). No default to compare
        // against — the parent Scene's SceneNodeDef serializer will pick up
        // this node's state. Still recurse so we capture overrides on any
        // descendants that DO have source counterparts.
        for (uint32_t i = 0; i < node->GetNumChildren(); ++i)
        {
            GatherSubSceneOverrides(node->GetChild(i), sceneRoot, overs, defaultSceneRoot);
        }
        return;
    }

    GatherNonDefaultProperties(node, over.mProperties, defaultNode);

    // Record node-reference paths, mirroring what Scene::AddNodeDef does for
    // ordinary (non-override) node defs.
    //
    // A Node property stores a raw weak pointer, which cannot be serialized;
    // the path string recorded into Property::mExtra is what actually persists.
    // Without this call, every node reference on a node inside a scene instance
    // is silently dropped on save -- Scene::Instantiate's override loop guards
    // on `prop.mExtra != nullptr` and simply skips the property, so the
    // reference comes back null after a reload or on leaving PIE.
    //
    // Property::WriteStream / ReadStream already persist mExtra, and
    // ResolvePendingNodePaths already consumes it; only this producer side was
    // missing.
    RecordNodePaths(node, over.mProperties);

    if (node->As<StaticMesh3D>() && defaultNode->As<StaticMesh3D>())
    {
        // Check if we have overridden instance colors
        StaticMesh3D* mesh = node->As<StaticMesh3D>();
        StaticMesh3D* defaultMesh = defaultNode->As<StaticMesh3D>();

        if (mesh->GetInstanceColors() != defaultMesh->GetInstanceColors() ||
            mesh->HasBakedLighting() != defaultMesh->HasBakedLighting())
        {
            over.mOverrideColors = true;
            over.mInstanceColors = mesh->GetInstanceColors();
            over.mBakedLighting = mesh->HasBakedLighting();
        }
    }

    if (over.mProperties.size() > 0 ||
        over.mOverrideColors == true)
    {
        overs.push_back(over);
    }

    for (uint32_t i = 0; i < node->GetNumChildren(); ++i)
    {
        GatherSubSceneOverrides(node->GetChild(i), sceneRoot, overs, defaultSceneRoot);
    }
}

void ApplySubSceneOverride(Node* sceneRoot, const SubSceneOverride& over)
{
    OCT_ASSERT(sceneRoot != nullptr);

    if (over.mPath == "" && over.mNodeKey == 0)
    {
        LogWarning("Invalid subscene override path");
        return;
    }

    Node* dst = FindSubSceneNode(sceneRoot, over.mNodeKey, over.mPath);

    if (dst == nullptr)
    {
#if EDITOR
        std::vector<std::string>& unresolved = GetUnresolvedSubSceneOverrides();
        const std::string entry = DescribeLostSubSceneOverride(sceneRoot, over.mPath);
        if (unresolved.size() < 256 && std::find(unresolved.begin(), unresolved.end(), entry) == unresolved.end())
        {
            unresolved.push_back(entry);
            LogWarning("%s", entry.c_str() + entry.rfind('\t') + 1);
        }
#else
        LogWarning("Sub-scene override for '%s' in '%s' has no target: the node no longer exists in the linked scene",
                   over.mPath.c_str(), sceneRoot->GetName().c_str());
#endif
        return;
    }

    std::vector<Property> dstProps;
    dst->GatherProperties(dstProps);

    // Remember transient asset properties before applying overrides. Legacy scene files
    // may have incorrectly saved transient material overrides as null references
    // (see GatherNonDefaultProperties fix). We need to restore them if they get nulled out.
    // Vector-of-asset and empty-asset datums skip — GetAsset()/GetAssetRef()
    // both OCT_ASSERT(index < mCount), and the transient-shortcut here only
    // makes sense for single-asset slots like inline material overrides.
    // (Match the guard pattern in GatherNonDefaultProperties around line 604.)
    std::vector<std::pair<std::string, AssetRef>> transientAssets;
    for (uint32_t i = 0; i < dstProps.size(); ++i)
    {
        if (dstProps[i].mType == DatumType::Asset && dstProps[i].GetCount() > 0)
        {
            Asset* asset = dstProps[i].GetAsset();
            if (asset != nullptr && asset->IsTransient())
            {
                transientAssets.push_back({ dstProps[i].mName, dstProps[i].GetAssetRef() });
            }
        }
    }

    CopyPropertyValues(dstProps, over.mProperties);

    // Resolve node paths for node reference properties.
    // GatherNonDefaultProperties stores relative paths in mExtra, we need to resolve them
    // relative to the destination node so cloned scenes reference their own internal nodes.
    for (uint32_t i = 0; i < over.mProperties.size(); ++i)
    {
        const Property& srcProp = over.mProperties[i];
        if (IsNodeDatumType(srcProp.mType) && srcProp.mExtra != nullptr)
        {
            Property* dstProp = FindProperty(dstProps, srcProp.mName);
            if (dstProp != nullptr)
            {
                for (uint32_t j = 0; j < srcProp.mExtra->GetCount(); ++j)
                {
                    std::string path = srcProp.mExtra->GetString(j);
                    if (!path.empty())
                    {
                        Node* resolvedNode = ResolveNodePath(dst, path);
                        dstProp->SetNode(ResolveWeakPtr(resolvedNode), j);
                    }
                }
            }
        }
    }

    // Restore any transient assets that were incorrectly nulled out by legacy overrides.
    // CopyPropertyValues can leave the destination with mCount==0 if the override
    // dropped this slot — GetAsset()/SetAsset() would assert in that case, so skip.
    for (auto& saved : transientAssets)
    {
        Property* prop = FindProperty(dstProps, saved.first);
        if (prop != nullptr && prop->GetCount() > 0 && prop->GetAsset() == nullptr)
        {
            prop->SetAsset(saved.second.Get());
        }
    }

    if (over.mOverrideColors &&
        dst->As<StaticMesh3D>())
    {
        StaticMesh3D* dstMesh = dst->As<StaticMesh3D>();
        dstMesh->SetInstanceColors(over.mInstanceColors, over.mBakedLighting);
    }

    // A script filename may have possibly been set.
    // Need to copy properties a second time to change newly created script properties.
    if (dst->GetScript() != nullptr)
    {
        std::vector<Property>& scriptDstProps = dst->GetScript()->GetScriptProperties();
        CopyPropertyValues(scriptDstProps, over.mProperties);
    }
}

void RemoveSpacesFromString(std::string& str)
{
    for (int32_t i = int32_t(str.size()) - 1; i >= 0; --i)
    {
        if (str[i] == ' ')
        {
            str.erase(str.begin() + i);
        }
    }
}

void AddDebugDraw(const DebugDraw& draw)
{
#if DEBUG_DRAW_ENABLED
    Renderer::Get()->AddDebugDraw(draw);
#endif
}

void AddDebugDraw(
    StaticMesh* mesh,
    glm::vec3 position,
    glm::quat rotation,
    glm::vec3 scale,
    glm::vec4 color ,
    float life,
    Material* material)
{
#if DEBUG_DRAW_ENABLED
    DebugDraw debugDraw;
    debugDraw.mMesh = mesh;
    debugDraw.mMaterial = material;
    debugDraw.mLife = life;
    debugDraw.mColor = color;

    // Compute transform
    debugDraw.mTransform = glm::translate(debugDraw.mTransform, position);
    debugDraw.mTransform *= glm::toMat4(rotation);
    debugDraw.mTransform = glm::scale(debugDraw.mTransform, scale);

    AddDebugDraw(debugDraw);
#endif
}

void AddDebugDraw(
    StaticMesh* mesh,
    glm::vec3 position,
    glm::vec3 rotation,
    glm::vec3 scale,
    glm::vec4 color,
    float life,
    Material* material)
{
#if DEBUG_DRAW_ENABLED
    glm::quat quat = glm::quat(rotation * DEGREES_TO_RADIANS);
    AddDebugDraw(mesh, position, quat, scale, color, life, material);
#endif
}

#if LUA_ENABLED
void CreateTableLua(lua_State* L, const Datum& datum)
{
    OCT_ASSERT(datum.GetType() == DatumType::Table);
    if (datum.GetType() == DatumType::Table)
    {
        lua_newtable(L);

        // Add all children to the table 
        for (uint32_t i = 0; i < datum.GetCount(); ++i)
        {
            const TableDatum& tableDatum = datum.GetTableDatum(i);

            // Push key first
            if (tableDatum.IsStringKey())
            {
                lua_pushstring(L, tableDatum.GetStringKey());
            }
            else
            {
                lua_pushinteger(L, tableDatum.GetIntegerKey());
            }

            // Then push value
            LuaPushDatum(L, tableDatum);

            // [-1] Value
            // [-2] Key
            // [-3] Table
            lua_settable(L, -3);
        }
    }
    else
    {
        lua_pushnil(L);
    }
}

void CreateTableCpp(lua_State* L, int tableIdx, Datum& datum)
{
    OCT_ASSERT(datum.GetType() == DatumType::Count ||
           datum.GetType() == DatumType::Table);

    if (lua_istable(L, tableIdx))
    {
        // Push a copy so that we can accept positive/negative indices for tableIdx
        lua_pushvalue(L, tableIdx); // -1 = table

        // Update tableIdx to be a positive index (needed for recursion)
        tableIdx = lua_gettop(L);

        // Push the first key to start iterating at, in this case nil
        lua_pushnil(L); // -1 = nil, -2 = table

        datum.SetType(DatumType::Table);

        while (lua_next(L, -2))
        {
            // Stack is now: -1 = value, -2 = key, -3 = table
            
            datum.PushBackTableDatum(TableDatum());
            TableDatum& tableDatum = datum.GetTableDatum(datum.GetCount() - 1);

            // Initialize key first
            if (lua_isinteger(L, -2))
            {
                tableDatum.SetIntegerKey(lua_tointeger(L, -2));
            }
            else if (lua_isstring(L, -2))
            {
                tableDatum.SetStringKey(lua_tostring(L, -2));
            }

            // Initialize value
            LuaObjectToDatum(L, -1, tableDatum);

            // Pop the value, but leave the key on top of the stack, so it can be
            // used as the argument for the next lua_next() call.
            lua_pop(L, 1);
        }

        // Pop the copy of table
        lua_pop(L, 1);
    }
    else
    {
        LogError("CreateTableCpp(): tableIdx is not a table");
    }
}

void LuaPushDatum(lua_State* L, const Datum& arg)
{
    uint32_t count = arg.GetCount();

    if (arg.GetType() == DatumType::Table)
    {
        CreateTableLua(L, arg);
        return;
    }

    if (count == 0 && !arg.mForceScriptArray)
    {
        lua_pushnil(L);
        return;
    }

    int32_t arrIdx = -1;

    if (count > 1 || arg.mForceScriptArray)
    {
        lua_newtable(L);
        arrIdx = lua_gettop(L);
    }

    for (uint32_t i = 0; i < count; ++i)
    {
        switch (arg.mType)
        {
        case DatumType::Integer: lua_pushinteger(L, arg.GetInteger(i)); break;
        case DatumType::Short: lua_pushinteger(L, (int)arg.GetShort(i)); break;
        case DatumType::Byte: lua_pushinteger(L, (int)arg.GetByte(i)); break;
        case DatumType::Float: lua_pushnumber(L, arg.GetFloat(i)); break;
        case DatumType::Bool: lua_pushboolean(L, arg.GetBool(i)); break;
        case DatumType::String: lua_pushstring(L, arg.GetString(i).c_str()); break;
        case DatumType::Vector2D: Vector_Lua::Create(L, arg.GetVector2D(i)); break;
        case DatumType::Vector: Vector_Lua::Create(L, arg.GetVector(i)); break;
        case DatumType::Color: Vector_Lua::Create(L, arg.GetColor(i)); break;
        case DatumType::Asset: Asset_Lua::Create(L, arg.GetAsset(i)); break;
        case DatumType::Table: 
            // This should be handled by CreateTableLua().
            OCT_ASSERT(0);
            break;
        case DatumType::Function:
            arg.GetFunction(i).Push(L);
            break;
        case DatumType::Node:
        {
            Node* node = arg.GetNode(i).Get();
            if (node == nullptr)
            {
                lua_pushnil(L);
            }
            else
            {
                Node_Lua::Create(L, (Node*)node);
            }
            break;
        }

        default: lua_pushnil(L); break;
        }
    }

    // Need to insert elements into array table
    if (arrIdx != -1)
    {
        // The last element in the array is at the top of the stack, 
        // so go backwards to set the the integer indexes (otherwise the vector will be reversed).
        for (int32_t i = count - 1; i >= 0; --i)
        {
            lua_seti(L, arrIdx, i + 1);
        }

        // The array table should be top on the stack, now that has lua_seti has removed count elements.
        OCT_ASSERT(lua_gettop(L) == arrIdx);
    }
}

Datum LuaObjectToDatum(lua_State* L, int idx)
{
    // Hope return value optimization saves unnecessary copies/alloc/free?
    Datum ret;
    LuaObjectToDatum(L, idx, ret);
    return ret;
}

void LuaObjectToDatum(lua_State* L, int idx, Datum& datum)
{
    int luaType = lua_type(L, idx);

    switch (luaType)
    {
    case LUA_TNUMBER:
        if (lua_isinteger(L, idx))
        {
            datum.PushBack((int32_t)lua_tointeger(L, idx));
        }
        else
        {
            datum.PushBack(lua_tonumber(L, idx));
        }
        break;
    case LUA_TBOOLEAN:
        datum.PushBack((bool)lua_toboolean(L, idx));
        break;
    case LUA_TSTRING:
        datum.PushBack(lua_tostring(L, idx));
        break;
    case LUA_TUSERDATA:
        // 3 main possibilities: Vector, Node, Asset
        if (luaL_testudata(L, idx, VECTOR_LUA_NAME))
        {
            glm::vec4 vect = CHECK_VECTOR(L, idx);
            datum.PushBack(vect);
        }
        else if (CheckClassFlag(L, idx, NODE_LUA_FLAG))
        {
            Node* node = CHECK_NODE(L, idx);
            datum.PushBack(node);
        }
        else if (CheckClassFlag(L, idx, ASSET_LUA_FLAG))
        {
            // If the type check failed here, then an unsupported userdata is being received.
            Asset* asset = CHECK_ASSET(L, idx);
            datum.PushBack(asset);
        }
        else
        {
            luaL_error(L, "Error: Arg #%d: Unknown userdata type. LuaToDatum only supports Vector, Node, and Asset.", idx);
        }
        break;
    case LUA_TTABLE:
        CreateTableCpp(L, idx, datum);
        break;
    case LUA_TFUNCTION:
        datum.PushBack(ScriptFunc(L, idx));
        break;

    default:
        // If nil, then the datum is initialized as a Byte type with 0
        // Actually... Leave as DatumType::Count?
        //datum.PushBack((uint8_t)0);
        break;
    }
}
#endif

glm::vec3 EnforceEulerRange(const glm::vec3& eulerAngles)
{
    glm::vec3 retAngles = eulerAngles;
    if (retAngles.x > 180.0f)
    {
        retAngles.x -= 360.0f;
    }
    else if (retAngles.x < -180.0f)
    {
        retAngles.x += 360.0f;
    }

    if (retAngles.x > 90.0f)
    {
        retAngles.x -= 180.f;
        retAngles.y = 180.f - retAngles.y;
        retAngles.z += 180.f;
    }
    else if (retAngles.x < -90.0f)
    {
        retAngles.x += 180.f;
        retAngles.y = 180.f - retAngles.y;
        retAngles.z += 180.f;
    }

    return retAngles;
}
