// Included by ControllerServerRoutes.cpp after ControllerServerGameRoutes.inl.
//
// Routes for the editors that don't go through reflected properties: terrain,
// voxels, tile maps, mesh instances, timelines and node graphs. Terrain, voxels,
// tiles, instances and timeline structure use the same undoable actions as the
// editor's own tools. Node graph edits and clip keyframes aren't undoable,
// because the editor has no actions for them either.

#include "Assets/NodeGraphAsset.h"
#include "Assets/TileMap.h"
#include "Assets/Timeline.h"
#include "NodeGraph/GraphNode.h"
#include "NodeGraph/NodeGraph.h"
#include "Nodes/3D/InstancedMesh3d.h"
#include "Nodes/3D/Terrain3d.h"
#include "Nodes/3D/TileMap2d.h"
#include "Nodes/3D/Voxel3d.h"
#include "TerrainSculpt/TerrainSculptManager.h"
#include "TilePaint/TilePaintManager.h"
#include "Timeline/TimelineClip.h"
#include "Timeline/TimelineTrack.h"
#include "VoxelSculpt/VoxelSculptManager.h"

template <typename Base>
static TypeId FactoryTypeByName(const std::string& name)
{
    for (Factory* factory : Base::GetFactoryList())
    {
        if (name == factory->GetClassName())
        {
            return factory->GetType();
        }
    }
    return INVALID_TYPE_ID;
}

template <typename Base>
static crow::json::wvalue FactoryNames()
{
    crow::json::wvalue::list names;
    for (Factory* factory : Base::GetFactoryList())
    {
        names.push_back(std::string(factory->GetClassName()));
    }
    return crow::json::wvalue(std::move(names));
}

template <typename T>
static T* FindNodeOfType(const std::string& name)
{
    Node* node = FindNodeByIdentifier(GetWorld(0), name);
    return node != nullptr ? node->As<T>() : nullptr;
}

template <typename T>
static T* FindAssetOfType(const std::string& name)
{
    Asset* asset = LoadAsset(name);
    return (asset != nullptr && asset->Is(T::ClassRuntimeId())) ? static_cast<T*>(asset) : nullptr;
}

// Writes a built Datum into a property that has no undoable owner (timeline clips).
static void SetPropertyValue(Property& prop, const Datum& value, uint32_t index)
{
    switch (prop.GetType())
    {
    case DatumType::Integer: prop.SetInteger(value.GetInteger(), index); break;
    case DatumType::Float: prop.SetFloat(value.GetFloat(), index); break;
    case DatumType::Bool: prop.SetBool(value.GetBool(), index); break;
    case DatumType::String: prop.SetString(value.GetString(), index); break;
    case DatumType::Vector: prop.SetVector(value.GetVector(), index); break;
    case DatumType::Vector2D: prop.SetVector2D(value.GetVector2D(), index); break;
    case DatumType::Color: prop.SetColor(value.GetColor(), index); break;
    case DatumType::Byte: prop.SetByte(value.GetByte(), index); break;
    default: prop.SetAsset(value.GetAsset(), index); break;
    }
}

static bool PinValueFromJson(GraphPin& pin, const crow::json::rvalue& value)
{
    switch (pin.mDataType)
    {
    case DatumType::Integer: pin.mDefaultValue = Datum(static_cast<int32_t>(value.i())); return true;
    case DatumType::Float: pin.mDefaultValue = Datum(static_cast<float>(value.d())); return true;
    case DatumType::Bool: pin.mDefaultValue = Datum(value.b()); return true;
    case DatumType::String: pin.mDefaultValue = Datum(std::string(value.s())); return true;
    case DatumType::Vector: pin.mDefaultValue = Datum(JsonToVec3(value)); return true;
    case DatumType::Vector2D: pin.mDefaultValue = Datum(JsonToVec2(value)); return true;
    case DatumType::Color: pin.mDefaultValue = Datum(JsonToColor(value)); return true;
    default: return false;
    }
}

static crow::json::wvalue PinToJson(const GraphPin& pin)
{
    crow::json::wvalue j;
    j["id"] = pin.mId;
    j["name"] = pin.mName;
    j["type"] = DatumTypeName(pin.mDataType);
    if (pin.mDefaultValue.GetCount() > 0)
    {
        j["default"] = DatumToJson(pin.mDefaultValue, 0);
    }
    return j;
}

static crow::json::wvalue GraphToJson(NodeGraph& graph)
{
    crow::json::wvalue::list nodes;
    for (GraphNode* node : graph.GetNodes())
    {
        crow::json::wvalue n;
        n["id"] = node->GetId();
        n["type"] = std::string(node->GetNodeTypeName());
        crow::json::wvalue::list position;
        position.push_back(node->GetEditorPosition().x);
        position.push_back(node->GetEditorPosition().y);
        n["position"] = std::move(position);
        crow::json::wvalue::list inputs;
        for (const GraphPin& pin : node->GetInputPins())
        {
            inputs.push_back(PinToJson(pin));
        }
        crow::json::wvalue::list outputs;
        for (const GraphPin& pin : node->GetOutputPins())
        {
            outputs.push_back(PinToJson(pin));
        }
        n["inputs"] = std::move(inputs);
        n["outputs"] = std::move(outputs);
        nodes.push_back(std::move(n));
    }
    crow::json::wvalue::list links;
    for (const GraphLink& link : graph.GetLinks())
    {
        crow::json::wvalue l;
        l["id"] = link.mId;
        l["output"] = link.mOutputPinId;
        l["input"] = link.mInputPinId;
        links.push_back(std::move(l));
    }
    crow::json::wvalue j;
    j["domain"] = graph.GetDomainName();
    j["nodes"] = std::move(nodes);
    j["links"] = std::move(links);
    return j;
}

static crow::json::wvalue TimelineToJson(Timeline* timeline)
{
    crow::json::wvalue::list tracks;
    for (TimelineTrack* track : timeline->GetTracks())
    {
        crow::json::wvalue t;
        t["type"] = std::string(track->GetTrackTypeName());
        t["target"] = track->GetTargetNodeName();
        crow::json::wvalue::list clips;
        for (uint32_t i = 0; i < track->GetNumClips(); ++i)
        {
            TimelineClip* clip = track->GetClip(i);
            crow::json::wvalue c;
            c["start"] = clip->GetStartTime();
            c["duration"] = clip->GetDuration();
            c["keyframes"] = clip->GetNumKeyframes();
            clips.push_back(std::move(c));
        }
        t["clips"] = std::move(clips);
        tracks.push_back(std::move(t));
    }
    crow::json::wvalue j;
    j["duration"] = timeline->GetDuration();
    j["tracks"] = std::move(tracks);
    return j;
}

static TimelineClip* FindClip(Timeline* timeline, int64_t trackIndex, int64_t clipIndex)
{
    if (trackIndex < 0 || trackIndex >= timeline->GetNumTracks())
    {
        return nullptr;
    }
    TimelineTrack* track = timeline->GetTrack(static_cast<uint32_t>(trackIndex));
    if (clipIndex < 0 || clipIndex >= track->GetNumClips())
    {
        return nullptr;
    }
    return track->GetClip(static_cast<uint32_t>(clipIndex));
}

static void RegisterWorldRoutes(ControllerApp& app, ControllerServer* server)
{
    // Types that the routes below take by name.
    CROW_ROUTE(app, "/api/types/editors").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            crow::json::wvalue j;
            j["timelineTracks"] = FactoryNames<TimelineTrack>();
            j["timelineClips"] = FactoryNames<TimelineClip>();
            j["graphNodes"] = FactoryNames<GraphNode>();
            return j.dump();
        });
    });

    // --- Terrain -----------------------------------------------------------
    CROW_ROUTE(app, "/api/terrain/<string>").methods("GET"_method)
    ([server](const crow::request&, const std::string& name)
    {
        std::string nodeName = name;
        return RunOnMainThread(server, [nodeName]() -> std::string
        {
            Terrain3D* terrain = FindNodeOfType<Terrain3D>(nodeName);
            if (terrain == nullptr)
            {
                return ErrorJson("Terrain3D not found: " + nodeName).dump();
            }
            crow::json::wvalue::list heights;
            for (int32_t z = 0; z < terrain->GetResolutionZ(); ++z)
            {
                for (int32_t x = 0; x < terrain->GetResolutionX(); ++x)
                {
                    heights.push_back(terrain->GetHeight(x, z));
                }
            }
            crow::json::wvalue j;
            j["resolutionX"] = terrain->GetResolutionX();
            j["resolutionZ"] = terrain->GetResolutionZ();
            j["heights"] = std::move(heights);
            return j.dump();
        });
    });

    // { cells: [{x,z,height}] } or { heights: [row by row, resolutionX * resolutionZ] }
    CROW_ROUTE(app, "/api/terrain/<string>/heights").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string nodeName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [nodeName, body]() -> std::string
        {
            Terrain3D* terrain = FindNodeOfType<Terrain3D>(nodeName);
            auto parsed = crow::json::load(body);
            if (terrain == nullptr || !parsed)
            {
                return ErrorJson("Terrain3D not found or bad JSON: " + nodeName).dump();
            }
            const int32_t resX = terrain->GetResolutionX();
            const int32_t resZ = terrain->GetResolutionZ();
            std::vector<TerrainHeightChange> changes;
            auto addChange = [&](int32_t x, int32_t z, float height)
            {
                if (x < 0 || z < 0 || x >= resX || z >= resZ)
                {
                    return;
                }
                const uint32_t splat = terrain->mSplatmap[z * resX + x];
                changes.push_back({ x, z, terrain->GetHeight(x, z), height, splat, splat });
            };
            if (parsed.has("heights"))
            {
                if (static_cast<int64_t>(parsed["heights"].size()) != static_cast<int64_t>(resX) * resZ)
                {
                    return ErrorJson("heights must have resolutionX * resolutionZ values").dump();
                }
                int32_t i = 0;
                for (const crow::json::rvalue& height : parsed["heights"])
                {
                    addChange(i % resX, i / resX, static_cast<float>(height.d()));
                    ++i;
                }
            }
            else if (parsed.has("cells"))
            {
                for (const crow::json::rvalue& cell : parsed["cells"])
                {
                    addChange(static_cast<int32_t>(cell["x"].i()), static_cast<int32_t>(cell["z"].i()), static_cast<float>(cell["height"].d()));
                }
            }
            else
            {
                return ErrorJson("Missing 'cells' or 'heights'").dump();
            }
            ActionManager::Get()->EXE_SetTerrainHeights(terrain, changes);
            crow::json::wvalue j;
            j["changed"] = changes.size();
            return j.dump();
        });
    });

    // --- Voxels ------------------------------------------------------------
    // { cells: [{x,y,z,value}] } and/or { box: {min:[x,y,z], max:[x,y,z], value} }
    CROW_ROUTE(app, "/api/voxels/<string>").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string nodeName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [nodeName, body]() -> std::string
        {
            Voxel3D* voxel = FindNodeOfType<Voxel3D>(nodeName);
            auto parsed = crow::json::load(body);
            if (voxel == nullptr || !parsed)
            {
                return ErrorJson("Voxel3D not found or bad JSON: " + nodeName).dump();
            }
            const glm::ivec3 dims = voxel->GetDimensions();
            std::vector<VoxelChange> changes;
            auto addChange = [&](int32_t x, int32_t y, int32_t z, uint8_t value)
            {
                if (x >= 0 && y >= 0 && z >= 0 && x < dims.x && y < dims.y && z < dims.z)
                {
                    changes.push_back({ x, y, z, static_cast<uint8_t>(voxel->GetVoxel(x, y, z)), value });
                }
            };
            if (parsed.has("cells"))
            {
                for (const crow::json::rvalue& cell : parsed["cells"])
                {
                    addChange(static_cast<int32_t>(cell["x"].i()), static_cast<int32_t>(cell["y"].i()), static_cast<int32_t>(cell["z"].i()), static_cast<uint8_t>(cell["value"].i()));
                }
            }
            if (parsed.has("box"))
            {
                const auto& box = parsed["box"];
                const glm::ivec3 from = glm::ivec3(JsonToVec3(box["min"]));
                const glm::ivec3 to = glm::ivec3(JsonToVec3(box["max"]));
                const uint8_t value = static_cast<uint8_t>(box["value"].i());
                for (int32_t z = from.z; z <= to.z; ++z)
                {
                    for (int32_t y = from.y; y <= to.y; ++y)
                    {
                        for (int32_t x = from.x; x <= to.x; ++x)
                        {
                            addChange(x, y, z, value);
                        }
                    }
                }
            }
            ActionManager::Get()->EXE_SetVoxels(voxel, changes);
            crow::json::wvalue j;
            j["changed"] = changes.size();
            return j.dump();
        });
    });

    // --- Tile maps ---------------------------------------------------------
    // { cells: [{x,y,tile,layer?,flags?}] }  tile -1 erases
    CROW_ROUTE(app, "/api/tiles/<string>").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string nodeName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [nodeName, body]() -> std::string
        {
            TileMap2D* node = FindNodeOfType<TileMap2D>(nodeName);
            auto parsed = crow::json::load(body);
            if (node == nullptr || !parsed || !parsed.has("cells"))
            {
                return ErrorJson("TileMap2D not found, or missing 'cells': " + nodeName).dump();
            }
            TileMap* map = node->GetTileMap();
            if (map == nullptr)
            {
                return ErrorJson("Node has no TileMap asset").dump();
            }
            std::vector<TilePaintChange> changes;
            for (const crow::json::rvalue& cell : parsed["cells"])
            {
                TilePaintChange change;
                change.mCellX = static_cast<int32_t>(cell["x"].i());
                change.mCellY = static_cast<int32_t>(cell["y"].i());
                change.mLayer = cell.has("layer") ? static_cast<int32_t>(cell["layer"].i()) : 0;
                if (change.mLayer < 0 || change.mLayer >= map->GetNumLayers())
                {
                    return ErrorJson("Layer out of range").dump();
                }
                change.mOldCell = map->GetCell(change.mCellX, change.mCellY, change.mLayer);
                change.mNewCell = change.mOldCell;
                change.mNewCell.mTileIndex = static_cast<int32_t>(cell["tile"].i());
                if (cell.has("flags"))
                {
                    change.mNewCell.mFlags = static_cast<uint8_t>(cell["flags"].i());
                }
                changes.push_back(change);
            }
            ActionManager::Get()->EXE_PaintTiles(node, changes);
            crow::json::wvalue j;
            j["changed"] = changes.size();
            return j.dump();
        });
    });

    // --- Mesh instances ----------------------------------------------------
    // { instances: [{position,rotation,scale}] }  replaces them all
    CROW_ROUTE(app, "/api/instances/<string>").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string nodeName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [nodeName, body]() -> std::string
        {
            InstancedMesh3D* mesh = FindNodeOfType<InstancedMesh3D>(nodeName);
            auto parsed = crow::json::load(body);
            if (mesh == nullptr || !parsed || !parsed.has("instances"))
            {
                return ErrorJson("InstancedMesh3D not found, or missing 'instances': " + nodeName).dump();
            }
            std::vector<MeshInstanceData> data;
            for (const crow::json::rvalue& item : parsed["instances"])
            {
                MeshInstanceData instance;
                if (item.has("position")) instance.mPosition = JsonToVec3(item["position"]);
                if (item.has("rotation")) instance.mRotation = JsonToVec3(item["rotation"]);
                if (item.has("scale")) instance.mScale = JsonToVec3(item["scale"]);
                data.push_back(instance);
            }
            ActionManager::Get()->EXE_SetInstanceData(mesh, -1, data);
            crow::json::wvalue j;
            j["count"] = data.size();
            return j.dump();
        });
    });

    // --- Timelines ---------------------------------------------------------
    CROW_ROUTE(app, "/api/timelines/<string>").methods("GET"_method)
    ([server](const crow::request&, const std::string& name)
    {
        std::string assetName = name;
        return RunOnMainThread(server, [assetName]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            if (timeline == nullptr)
            {
                return ErrorJson("Timeline not found: " + assetName).dump();
            }
            return TimelineToJson(timeline).dump();
        });
    });

    CROW_ROUTE(app, "/api/timelines/<string>/tracks").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            auto parsed = crow::json::load(body);
            if (timeline == nullptr || !parsed || !parsed.has("type"))
            {
                return ErrorJson("Timeline not found, or missing 'type': " + assetName).dump();
            }
            const TypeId type = FactoryTypeByName<TimelineTrack>(parsed["type"].s());
            if (type == INVALID_TYPE_ID)
            {
                return ErrorJson("Unknown track type. GET /api/types/editors lists them").dump();
            }
            ActionManager::Get()->EXE_TimelineAddTrack(timeline, type);
            return TimelineToJson(timeline).dump();
        });
    });

    // { track, type?, start, duration }  type defaults to the track's own clip type
    CROW_ROUTE(app, "/api/timelines/<string>/clips").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            auto parsed = crow::json::load(body);
            if (timeline == nullptr || !parsed || !parsed.has("track"))
            {
                return ErrorJson("Timeline not found, or missing 'track': " + assetName).dump();
            }
            const int64_t trackIndex = parsed["track"].i();
            if (trackIndex < 0 || trackIndex >= timeline->GetNumTracks())
            {
                return ErrorJson("Track out of range").dump();
            }
            TimelineTrack* track = timeline->GetTrack(static_cast<uint32_t>(trackIndex));
            TypeId type = track->GetDefaultClipType();
            if (parsed.has("type"))
            {
                type = FactoryTypeByName<TimelineClip>(parsed["type"].s());
                if (type == INVALID_TYPE_ID)
                {
                    return ErrorJson("Unknown clip type. GET /api/types/editors lists them").dump();
                }
            }
            const float start = parsed.has("start") ? static_cast<float>(parsed["start"].d()) : 0.0f;
            const float duration = parsed.has("duration") ? static_cast<float>(parsed["duration"].d()) : 1.0f;
            ActionManager::Get()->EXE_TimelineAddClip(timeline, static_cast<int32_t>(trackIndex), type, start, duration);
            return TimelineToJson(timeline).dump();
        });
    });

    // { track, node }
    CROW_ROUTE(app, "/api/timelines/<string>/bind").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            auto parsed = crow::json::load(body);
            if (timeline == nullptr || !parsed || !parsed.has("track") || !parsed.has("node"))
            {
                return ErrorJson("Timeline not found, or missing 'track' or 'node': " + assetName).dump();
            }
            const int64_t trackIndex = parsed["track"].i();
            if (trackIndex < 0 || trackIndex >= timeline->GetNumTracks())
            {
                return ErrorJson("Track out of range").dump();
            }
            Node* node = FindNodeByIdentifier(GetWorld(0), parsed["node"].s());
            if (node == nullptr)
            {
                return ErrorJson("Node not found").dump();
            }
            TimelineTrack* track = timeline->GetTrack(static_cast<uint32_t>(trackIndex));
            node->EnsurePersistentUuid();
            ActionManager::Get()->EXE_TimelineBindTrack(timeline, static_cast<int32_t>(trackIndex),
                track->GetTargetNodeUuid(), node->GetPersistentUuid(), track->GetTargetNodeName(), node->GetName());
            return TimelineToJson(timeline).dump();
        });
    });

    // { track, clip, time, node }  records the node's current state at a clip-local time
    CROW_ROUTE(app, "/api/timelines/<string>/keyframes").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            auto parsed = crow::json::load(body);
            if (timeline == nullptr || !parsed || !parsed.has("track") || !parsed.has("clip") || !parsed.has("time") || !parsed.has("node"))
            {
                return ErrorJson("Timeline not found, or missing track, clip, time or node").dump();
            }
            TimelineClip* clip = FindClip(timeline, parsed["track"].i(), parsed["clip"].i());
            if (clip == nullptr || !clip->SupportsKeyframes())
            {
                return ErrorJson("Clip not found, or it has no keyframes").dump();
            }
            Node* node = FindNodeByIdentifier(GetWorld(0), parsed["node"].s());
            if (node == nullptr)
            {
                return ErrorJson("Node not found").dump();
            }
            clip->AddKeyframeAtTime(static_cast<float>(parsed["time"].d()), node);
            timeline->SetDirtyFlag();
            return TimelineToJson(timeline).dump();
        });
    });

    CROW_ROUTE(app, "/api/timelines/<string>/clips/<int>/<int>/properties").methods("GET"_method)
    ([server](const crow::request&, const std::string& name, int trackIndex, int clipIndex)
    {
        std::string assetName = name;
        return RunOnMainThread(server, [assetName, trackIndex, clipIndex]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            TimelineClip* clip = timeline != nullptr ? FindClip(timeline, trackIndex, clipIndex) : nullptr;
            if (clip == nullptr)
            {
                return ErrorJson("Clip not found").dump();
            }
            std::vector<Property> props;
            clip->GatherProperties(props);
            crow::json::wvalue::list out;
            for (const Property& prop : props)
            {
                out.push_back(PropertyToJson(prop));
            }
            crow::json::wvalue j;
            j["properties"] = std::move(out);
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/timelines/<string>/clips/<int>/<int>/properties").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name, int trackIndex, int clipIndex)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, trackIndex, clipIndex, body]() -> std::string
        {
            Timeline* timeline = FindAssetOfType<Timeline>(assetName);
            TimelineClip* clip = timeline != nullptr ? FindClip(timeline, trackIndex, clipIndex) : nullptr;
            auto parsed = crow::json::load(body);
            if (clip == nullptr || !parsed || !parsed.has("name") || !parsed.has("value"))
            {
                return ErrorJson("Clip not found, or missing 'name' or 'value'").dump();
            }
            std::vector<Property> props;
            clip->GatherProperties(props);
            Property* prop = FindPropertyByName(props, parsed["name"].s());
            if (prop == nullptr)
            {
                return ErrorJson("Property not found").dump();
            }
            Datum value;
            std::string error;
            if (!BuildDatumFromJson(*prop, parsed["value"], value, error))
            {
                return ErrorJson(error).dump();
            }
            SetPropertyValue(*prop, value, parsed.has("index") ? static_cast<uint32_t>(parsed["index"].i()) : 0);
            timeline->SetDirtyFlag();
            return SuccessJson();
        });
    });

    // --- Node graphs -------------------------------------------------------
    CROW_ROUTE(app, "/api/graphs/<string>").methods("GET"_method)
    ([server](const crow::request&, const std::string& name)
    {
        std::string assetName = name;
        return RunOnMainThread(server, [assetName]() -> std::string
        {
            NodeGraphAsset* asset = FindAssetOfType<NodeGraphAsset>(assetName);
            if (asset == nullptr)
            {
                return ErrorJson("Node graph not found: " + assetName).dump();
            }
            return GraphToJson(asset->GetGraph()).dump();
        });
    });

    // { type, position?: [x,y] }
    CROW_ROUTE(app, "/api/graphs/<string>/nodes").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            NodeGraphAsset* asset = FindAssetOfType<NodeGraphAsset>(assetName);
            auto parsed = crow::json::load(body);
            if (asset == nullptr || !parsed || !parsed.has("type"))
            {
                return ErrorJson("Node graph not found, or missing 'type': " + assetName).dump();
            }
            const TypeId type = FactoryTypeByName<GraphNode>(parsed["type"].s());
            if (type == INVALID_TYPE_ID)
            {
                return ErrorJson("Unknown graph node type. GET /api/types/editors lists them").dump();
            }
            GraphNode* node = asset->GetGraph().AddNode(type);
            if (node == nullptr)
            {
                return ErrorJson("Could not add the node").dump();
            }
            if (parsed.has("position"))
            {
                node->SetEditorPosition(JsonToVec2(parsed["position"]));
            }
            asset->SetDirtyFlag();
            return GraphToJson(asset->GetGraph()).dump();
        });
    });

    CROW_ROUTE(app, "/api/graphs/<string>/nodes/<int>/delete").methods("POST"_method)
    ([server](const crow::request&, const std::string& name, int nodeId)
    {
        std::string assetName = name;
        return RunOnMainThread(server, [assetName, nodeId]() -> std::string
        {
            NodeGraphAsset* asset = FindAssetOfType<NodeGraphAsset>(assetName);
            if (asset == nullptr || asset->GetGraph().FindNode(static_cast<GraphNodeId>(nodeId)) == nullptr)
            {
                return ErrorJson("Node graph or node not found").dump();
            }
            asset->GetGraph().RemoveNode(static_cast<GraphNodeId>(nodeId));
            asset->SetDirtyFlag();
            return SuccessJson();
        });
    });

    // { output: pinId, input: pinId }
    CROW_ROUTE(app, "/api/graphs/<string>/links").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            NodeGraphAsset* asset = FindAssetOfType<NodeGraphAsset>(assetName);
            auto parsed = crow::json::load(body);
            if (asset == nullptr || !parsed || !parsed.has("output") || !parsed.has("input"))
            {
                return ErrorJson("Node graph not found, or missing 'output' or 'input': " + assetName).dump();
            }
            NodeGraph& graph = asset->GetGraph();
            const GraphPinId output = static_cast<GraphPinId>(parsed["output"].i());
            const GraphPinId input = static_cast<GraphPinId>(parsed["input"].i());
            GraphNode* from = graph.FindPinOwner(output);
            GraphNode* to = graph.FindPinOwner(input);
            if (from == nullptr || to == nullptr)
            {
                return ErrorJson("Pin not found").dump();
            }
            if (graph.WouldCreateCycle(from->GetId(), to->GetId()))
            {
                return ErrorJson("That link would make a cycle").dump();
            }
            if (graph.AddLink(output, input) == nullptr)
            {
                return ErrorJson("Could not link those pins").dump();
            }
            asset->SetDirtyFlag();
            return GraphToJson(graph).dump();
        });
    });

    CROW_ROUTE(app, "/api/graphs/<string>/links/<int>/delete").methods("POST"_method)
    ([server](const crow::request&, const std::string& name, int linkId)
    {
        std::string assetName = name;
        return RunOnMainThread(server, [assetName, linkId]() -> std::string
        {
            NodeGraphAsset* asset = FindAssetOfType<NodeGraphAsset>(assetName);
            if (asset == nullptr || asset->GetGraph().FindLink(static_cast<GraphLinkId>(linkId)) == nullptr)
            {
                return ErrorJson("Node graph or link not found").dump();
            }
            asset->GetGraph().RemoveLink(static_cast<GraphLinkId>(linkId));
            asset->SetDirtyFlag();
            return SuccessJson();
        });
    });

    // { pin, value }  sets an unlinked input's default
    CROW_ROUTE(app, "/api/graphs/<string>/pins").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            NodeGraphAsset* asset = FindAssetOfType<NodeGraphAsset>(assetName);
            auto parsed = crow::json::load(body);
            if (asset == nullptr || !parsed || !parsed.has("pin") || !parsed.has("value"))
            {
                return ErrorJson("Node graph not found, or missing 'pin' or 'value'").dump();
            }
            GraphPin* pin = asset->GetGraph().FindPin(static_cast<GraphPinId>(parsed["pin"].i()));
            if (pin == nullptr)
            {
                return ErrorJson("Pin not found").dump();
            }
            if (!PinValueFromJson(*pin, parsed["value"]))
            {
                return ErrorJson("This pin's type can't be set from JSON").dump();
            }
            asset->SetDirtyFlag();
            return SuccessJson();
        });
    });
}
