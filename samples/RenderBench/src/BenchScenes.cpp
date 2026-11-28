#include "BenchScenes.h"

#include "Shapes.h"

#include <Lynx/Asset/Material.h>
#include <Lynx/Asset/Serialization/MaterialSerializer.h>
#include <Lynx/Asset/Terrain.h>
#include <Lynx/Asset/Texture.h>
#include <Lynx/Physics/PhysicsWorld.h>
#include <Lynx/Scene/Components/PhysicsComponents.h>
#include <Lynx/Scene/Components/TerrainComponent.h>
#include <Lynx/Scene/Scatter.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace
{
    // The top of the ground that the benchmark scenes are saved with.
    constexpr float GroundHeight = -0.5f;

    // Mixes the bits of a number so that neighbouring numbers give unrelated results.
    uint32_t Hash(uint32_t value)
    {
        value ^= value >> 16;
        value *= 0x7feb352du;
        value ^= value >> 15;
        value *= 0x846ca68bu;
        value ^= value >> 16;
        return value;
    }

    // A number from 0 up to, but not including, 1. Each stream gives a different one for the same index.
    float Random(uint32_t index, uint32_t stream)
    {
        return static_cast<float>(Hash(index * 16u + stream) >> 8) / 16777216.0f;
    }

    float Random(uint32_t index, uint32_t stream, float smallest, float largest)
    {
        return smallest + (largest - smallest) * Random(index, stream);
    }

    // A fully saturated colour for a position on the colour wheel, from 0 to 1.
    glm::vec3 ColourOfHue(float hue)
    {
        const glm::vec3 offsets(0.0f, 2.0f / 3.0f, 1.0f / 3.0f);
        return glm::clamp(glm::abs(glm::fract(hue + offsets) * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
    }

    glm::quat TurnedAroundUp(float turns)
    {
        return glm::angleAxis(turns * glm::two_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f));
    }

    Entity CreateMeshEntity(Scene& scene, const char* name, const std::shared_ptr<StaticMesh>& mesh, const std::shared_ptr<Material>& material, const glm::vec3& position, const glm::quat& rotation, const glm::vec3& scale)
    {
        Entity entity = scene.CreateEntity(name);
        MeshComponent& meshComponent = entity.AddComponent<MeshComponent>();
        meshComponent.SetMesh(mesh->GetHandle());

        // Without a material the mesh keeps the ones it came with.
        if (material)
            meshComponent.SetMaterial(0, material->GetHandle());

        entity.GetComponent<TransformComponent>().SetTransform(position, rotation, scale);
        return entity;
    }

    // A small shape in a material and a size that depend only on the index.
    struct Prop
    {
        std::shared_ptr<StaticMesh> Mesh;
        std::shared_ptr<Material> Material;
        float Size;
    };

    Prop ChooseProp(const ShapeLibrary& shapes, uint32_t index)
    {
        const uint32_t shape = Hash(index * 16u + 0u) % shapes.ShapeCount();
        const uint32_t material = Hash(index * 16u + 1u) % shapes.MaterialCount();
        return { shapes.Mesh(shape), shapes.MaterialAt(material), Random(index, 2, 0.6f, 1.4f) };
    }
}

ShapeLibrary::ShapeLibrary(AssetManager& assetManager, uint32_t materialCount)
{
    const ShapeGeometry geometries[] = {
        MakeBox(),
        MakeSphere(24, 12),
        MakeCylinder(24),
        MakeTorus(24, 12),
    };

    // The materials share a few textures, as the materials of a real scene do.
    // Loaded here and now, so that they are on the GPU before the first frame is drawn.
    const char* const texturePaths[] = {
        "Models/Sponza/7268504077753552595.jpg",
        "Models/Sponza/8750083169368950601.jpg",
        "Models/Sponza/5792855332885324923.jpg",
        "Models/Sponza/14650633544276105767.jpg",
        "Models/Sponza/6047387724914829168.jpg",
        "Models/Sponza/5823059166183034438.jpg",
        "Models/Sponza/7441062115984513793.jpg",
        "Models/Sponza/11490520546946913238.jpg",
    };
    std::vector<AssetHandle> textures;
    for (const char* path : texturePaths)
    {
        if (const std::shared_ptr<Texture> texture = assetManager.GetProjectAsset<Texture>(path, AssetLoadMode::Blocking))
            textures.push_back(texture->GetHandle());
        else
            LX_ERROR("RenderBench: cannot load {0}", path);
    }

    // The renderer draws in the order of the handles of meshes and materials, so these are fixed.
    const uint64_t firstMeshHandle = 7300000000000000000ull;
    const uint64_t firstMaterialHandle = 7400000000000000000ull;

    for (const ShapeGeometry& geometry : geometries)
    {
        auto mesh = std::make_shared<StaticMesh>(geometry.Vertices, geometry.Indices);
        assetManager.AddRuntimeAsset(mesh, AssetHandle(firstMeshHandle + m_Meshes.size()));
        m_Meshes.push_back(std::move(mesh));
    }

    // One material in every nine shows the checker texture instead of one of Sponza's.
    const std::shared_ptr<Texture> checker = assetManager.GetDefaultTexture();
    for (uint32_t materialIndex = 0; materialIndex < materialCount; ++materialIndex)
    {
        auto material = std::make_shared<Material>();
        const float hue = static_cast<float>(materialIndex) / static_cast<float>(materialCount);
        material->AlbedoColor = glm::vec4(glm::mix(glm::vec3(1.0f), ColourOfHue(hue), 0.5f), 1.0f);
        material->Roughness = Random(materialIndex, 0, 0.25f, 0.85f);
        material->Metallic = materialIndex % 5 == 0 ? 1.0f : 0.0f;

        const size_t textureChoice = materialIndex % (textures.size() + 1);
        if (textureChoice < textures.size())
            material->AlbedoTexture = textures[textureChoice];
        else if (checker)
            material->AlbedoTexture = checker->GetHandle();

        assetManager.AddRuntimeAsset(material, AssetHandle(firstMaterialHandle + materialIndex));
        m_Materials.push_back(std::move(material));
    }

    LX_INFO("Created {0} shapes and {1} materials.", m_Meshes.size(), m_Materials.size());
}

void CreateInstanceGrid(Scene& scene, AssetManager& assetManager, uint32_t count)
{
    struct Kind
    {
        std::shared_ptr<StaticMesh> Mesh;
        float Scale;
        float Height;
    };

    const Kind kinds[] = {
        { assetManager.GetDefaultCube(), 1.0f, 0.0f },
        { assetManager.GetEngineAsset<StaticMesh>("SM_DefaultSphere.gltf", AssetLoadMode::Blocking), 1.0f, 0.0f },
        { assetManager.GetProjectAsset<StaticMesh>("Models/Bottle/WaterBottle.gltf", AssetLoadMode::Blocking), 5.0f, 0.15f },
    };

    const float spacing = 2.0f;
    const uint32_t side = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(count))));
    const float origin = -0.5f * spacing * static_cast<float>(side - 1);

    for (uint32_t index = 0; index < count; ++index)
    {
        const uint32_t column = index % side;
        const uint32_t row = index / side;
        const Kind& kind = kinds[(column + row * 2) % std::size(kinds)];

        Entity entity = scene.CreateEntity("Instance");
        entity.AddComponent<MeshComponent>().SetMesh(kind.Mesh->GetHandle());

        entity.GetComponent<TransformComponent>().SetTransform(
            { origin + spacing * static_cast<float>(column), kind.Height, origin + spacing * static_cast<float>(row) },
            glm::angleAxis(glm::radians(static_cast<float>((index * 37) % 360)), glm::vec3(0.0f, 1.0f, 0.0f)),
            glm::vec3(kind.Scale));
    }

    LX_INFO("Created a grid of {0} instances.", count);
}

Crowd::Crowd(Scene& scene, const ShapeLibrary& shapes, uint32_t count, uint32_t replacedPerFrame)
    : m_Shapes(shapes), m_Side(static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(count))))), m_ReplacedPerFrame(replacedPerFrame), m_NextPropNumber(count)
{
    for (uint32_t index = 0; index < count; ++index)
    {
        glm::vec3 position;
        const Entity entity = Place(scene, index, index, position);

        if (index % 5 == 0)
            m_Movers.push_back({ entity, position, Random(index, 6, 0.5f, 1.5f), Random(index, 7, 0.5f, 2.0f), Random(index, 8, 0.0f, glm::two_pi<float>()) });
        else
            m_Standing.push_back({ entity, index });
    }

    LX_INFO("Created a crowd of {0} instances, {1} of them moving, {2} replaced per frame.", count, m_Movers.size(), m_ReplacedPerFrame);
}

Entity Crowd::Place(Scene& scene, uint32_t cell, uint32_t propNumber, glm::vec3& position) const
{
    const float spacing = 2.5f;
    const float origin = -0.5f * spacing * static_cast<float>(m_Side - 1);
    const Prop prop = ChooseProp(m_Shapes, propNumber);

    // Each one stands a little off its place in the rows, resting on the ground.
    position = glm::vec3(
        origin + spacing * static_cast<float>(cell % m_Side) + Random(propNumber, 3, -0.6f, 0.6f),
        GroundHeight + 0.5f * prop.Size,
        origin + spacing * static_cast<float>(cell / m_Side) + Random(propNumber, 4, -0.6f, 0.6f));

    return CreateMeshEntity(scene, "Instance", prop.Mesh, prop.Material, position, TurnedAroundUp(Random(propNumber, 5)), glm::vec3(prop.Size));
}

void Crowd::Update(Scene& scene, float deltaTime)
{
    // A benchmark advances every frame by the same time, so frame N shows the same poses in every run.
    m_Time += deltaTime;

    auto& registry = scene.Reg();
    for (const Mover& mover : m_Movers)
    {
        const float angle = mover.Phase + mover.Speed * m_Time;
        const glm::vec3 offset(std::cos(angle) * mover.Radius, 0.5f + 0.5f * std::sin(2.0f * angle), std::sin(angle) * mover.Radius);
        registry.get<TransformComponent>(mover.Handle).SetTranslation(mover.Home + offset);
    }

    // Time stands still while a benchmark warms up. Nothing is replaced then, so that the frames that
    // are measured replace the same props in every run.
    if (deltaTime <= 0.0f || m_Standing.empty())
        return;

    for (uint32_t count = 0; count < m_ReplacedPerFrame; ++count)
    {
        Standing& standing = m_Standing[Hash(m_NextPropNumber * 16u + 9u) % m_Standing.size()];
        scene.DestroyEntity(standing.Handle);

        glm::vec3 position;
        standing.Handle = Place(scene, standing.Cell, m_NextPropNumber++, position);
    }
}

namespace
{
    // Where the box of MotionProps is after a time: back and forth across the hall, once in four seconds.
    glm::vec3 MoverPlace(float time)
    {
        return glm::vec3(6.0f, 1.3f, 3.0f * std::sin(time * glm::half_pi<float>()));
    }
}

MotionProps::MotionProps(Scene& scene, const ShapeLibrary& shapes)
{
    const std::shared_ptr<StaticMesh>& box = shapes.Mesh(ShapeLibrary::BoxShape);
    const glm::quat upright = glm::identity<glm::quat>();

    m_Mover = CreateMeshEntity(scene, "Mover", box, shapes.MaterialAt(1 % shapes.MaterialCount()), MoverPlace(0.0f), upright, glm::vec3(0.6f, 1.8f, 0.6f));

    // Bars of 12 millimetres, 10 centimetres apart: about a pixel wide from ten units away.
    constexpr uint32_t barCount = 41;
    for (uint32_t bar = 0; bar < barCount; ++bar)
    {
        const float z = -2.0f + 0.1f * static_cast<float>(bar);
        CreateMeshEntity(scene, "Bar", box, shapes.MaterialAt(2 % shapes.MaterialCount()), glm::vec3(8.0f, 1.25f, z), upright, glm::vec3(0.012f, 2.5f, 0.012f));
    }

    // Wires of 6 millimetres across the hall, well under a pixel thick.
    for (uint32_t wire = 0; wire < 3; ++wire)
    {
        const float height = 3.0f + 0.3f * static_cast<float>(wire);
        CreateMeshEntity(scene, "Wire", box, shapes.MaterialAt(3 % shapes.MaterialCount()), glm::vec3(8.0f, height, 0.0f), upright, glm::vec3(0.006f, 0.006f, 8.0f));
    }

    LX_INFO("Created the props for judging motion: a mover, {0} bars and 3 wires.", barCount);
}

void MotionProps::Update(Scene& scene, float deltaTime)
{
    // A benchmark advances every frame by the same time, so frame N shows the same pose in every run.
    m_Time += deltaTime;
    scene.Reg().get<TransformComponent>(m_Mover).SetTranslation(MoverPlace(m_Time));
}

void CreateBlocks(Scene& scene, const ShapeLibrary& shapes, uint32_t blocksPerSide, uint32_t propsPerBlock)
{
    // A block and half a street on each of its sides make one cell of the city.
    const float cellSize = 24.0f;
    const float blockSize = 16.0f;
    const float origin = -0.5f * cellSize * static_cast<float>(blocksPerSide - 1);

    // The streets are the part of a cell outside its block. Props keep a little away from the walls.
    const float wallDistance = 0.5f * blockSize;
    const float nearestToWall = wallDistance + 0.5f;
    const float farthestFromWall = 0.5f * cellSize - 0.5f;

    uint32_t propIndex = 0;
    for (uint32_t blockIndex = 0; blockIndex < blocksPerSide * blocksPerSide; ++blockIndex)
    {
        const glm::vec3 centre(
            origin + cellSize * static_cast<float>(blockIndex % blocksPerSide),
            GroundHeight,
            origin + cellSize * static_cast<float>(blockIndex / blocksPerSide));

        const float height = Random(blockIndex, 9, 20.0f, 60.0f);
        const uint32_t material = Hash(blockIndex * 16u + 10u) % shapes.MaterialCount();
        CreateMeshEntity(scene, "Block", shapes.Mesh(ShapeLibrary::BoxShape), shapes.MaterialAt(material),
            centre + glm::vec3(0.0f, 0.5f * height, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(blockSize, height, blockSize));

        for (uint32_t prop = 0; prop < propsPerBlock; ++prop, ++propIndex)
        {
            const Prop chosen = ChooseProp(shapes, propIndex);

            // Somewhere along one of the four streets around the block.
            const float along = Random(propIndex, 3, -0.5f * cellSize, 0.5f * cellSize);
            const float away = Random(propIndex, 4, nearestToWall, farthestFromWall);
            const uint32_t street = Hash(propIndex * 16u + 5u) % 4;
            const glm::vec3 offset = street == 0 ? glm::vec3(along, 0.0f, away)
                : street == 1 ? glm::vec3(along, 0.0f, -away)
                : street == 2 ? glm::vec3(away, 0.0f, along)
                : glm::vec3(-away, 0.0f, along);

            CreateMeshEntity(scene, "Prop", chosen.Mesh, chosen.Material, centre + offset + glm::vec3(0.0f, 0.5f * chosen.Size, 0.0f),
                TurnedAroundUp(Random(propIndex, 6)), glm::vec3(chosen.Size));
        }
    }

    LX_INFO("Created {0} blocks with {1} props between them.", blocksPerSide * blocksPerSide, propIndex);
}

void CreateDenseField(Scene& scene, AssetManager& assetManager, uint32_t count)
{
    // The scale brings every model to a few metres, so that none of them fills the view alone.
    struct Kind
    {
        const char* Path;
        float Scale;
    };

    const Kind kinds[] = {
        { "Models/coast_rocks_05/coast_rocks_05_2k.gltf", 1.0f },
        { "Models/root_cluster_01/root_cluster_01_2k.gltf", 1.0f },
        { "Models/potted_plant_01/potted_plant_01_2k.gltf", 2.5f },
        { "Models/shrub_01/shrub_01_2k.gltf", 1.5f },
        { "Models/dutch_ship_large_01/dutch_ship_large_01_2k.gltf", 0.2f },
        { "Models/FlightHelmet/FlightHelmet.gltf", 5.0f },
    };

    std::vector<std::shared_ptr<StaticMesh>> meshes;
    for (const Kind& kind : kinds)
    {
        meshes.push_back(assetManager.GetProjectAsset<StaticMesh>(kind.Path, AssetLoadMode::Blocking));
        if (!meshes.back())
            LX_ERROR("RenderBench: cannot load {0}", kind.Path);
    }

    const float spacing = 8.0f;
    const uint32_t side = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(count))));
    const float origin = -0.5f * spacing * static_cast<float>(side - 1);

    for (uint32_t index = 0; index < count; ++index)
    {
        // Mixed by a hash, so that no row or column holds one kind only.
        const size_t kind = Hash(index * 16u + 0u) % std::size(kinds);
        if (!meshes[kind])
            continue;

        const glm::vec3 position(
            origin + spacing * static_cast<float>(index % side) + Random(index, 3, -1.0f, 1.0f),
            GroundHeight,
            origin + spacing * static_cast<float>(index / side) + Random(index, 4, -1.0f, 1.0f));

        CreateMeshEntity(scene, "Model", meshes[kind], nullptr, position, TurnedAroundUp(Random(index, 5)), glm::vec3(kinds[kind].Scale));
    }

    LX_INFO("Created a field of {0} detailed models.", count);
}

void CreateTrees(Scene& scene, AssetManager& assetManager, uint32_t count, TreesAs as, TreeModels models)
{
    const std::vector<const char*> conifers = {
        "Models/fir_sapling_medium/fir_sapling_medium_a.gltf",
        "Models/fir_sapling_medium/fir_sapling_medium_b.gltf",
        "Models/fir_sapling_medium/fir_sapling_medium_c.gltf",
        "Models/fir_tree_01/fir_tree_01_a.gltf",
        "Models/fir_tree_01/fir_tree_01_b.gltf",
        "Models/fir_tree_01/fir_tree_01_c.gltf",
        "Models/pine_tree_01/pine_tree_01_a.gltf",
        "Models/pine_tree_01/pine_tree_01_b.gltf",
        "Models/pine_tree_01/pine_tree_01_c.gltf",
    };
    const std::vector<const char*> alders = { "Models/black_alder/black_alder_field_01.gltf" };
    const std::vector<const char*>& paths = models == TreeModels::Alder ? alders : conifers;

    std::vector<std::shared_ptr<StaticMesh>> meshes;
    for (const char* path : paths)
    {
        meshes.push_back(assetManager.GetProjectAsset<StaticMesh>(path, AssetLoadMode::Blocking));
        if (!meshes.back())
            LX_ERROR("RenderBench: cannot load {0}. The conifers are fetched by tools/fetch-polyhaven.ps1, the alder is made by tools/convert-megascans-tree.py.", path);
    }

    // An alder's crown is twelve units wide.
    const float spacing = models == TreeModels::Alder ? 11.0f : 7.0f;
    const uint32_t side = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(count))));
    const float origin = -0.5f * spacing * static_cast<float>(side - 1);

    ScatterComponent scattered;
    for (const std::shared_ptr<StaticMesh>& mesh : meshes)
        scattered.Kinds.push_back({ mesh });
    std::vector<ScatterInstance> instances;

    for (uint32_t index = 0; index < count; ++index)
    {
        const uint32_t kind = Hash(index * 16u + 0u) % static_cast<uint32_t>(paths.size());
        if (!meshes[kind])
            continue;

        // Off the grid by up to a third of the spacing, so that no rows show.
        const glm::vec3 position(
            origin + spacing * static_cast<float>(index % side) + Random(index, 3, -2.3f, 2.3f),
            GroundHeight,
            origin + spacing * static_cast<float>(index / side) + Random(index, 4, -2.3f, 2.3f));

        const float turns = Random(index, 5);
        const float size = Random(index, 6, 0.85f, 1.15f);
        const ScatterInstance instance = ScatterInstance::At(position, turns, size, kind);
        switch (as)
        {
            case TreesAs::Entities:
                CreateMeshEntity(scene, "Tree", meshes[kind], nullptr, position, TurnedAroundUp(turns), glm::vec3(size));
                break;
            case TreesAs::EntitiesAsScattered:
                CreateMeshEntity(scene, "Tree", meshes[kind], nullptr, position, TurnedAroundUp(instance.Turns()), glm::vec3(instance.Size()));
                break;
            case TreesAs::Scattered:
                instances.push_back(instance);
                break;
        }
    }

    scattered.Patches[0] = std::make_shared<const std::vector<ScatterInstance>>(std::move(instances));
    if (as == TreesAs::Scattered)
        scene.CreateEntity("Trees").AddComponent<ScatterComponent>(std::move(scattered));

    LX_INFO("Created a stand of {0} trees.", count);
}

namespace
{
    // A number from 0 to 1 for a place on a grid, the same in every run.
    float NoiseAtCorner(int32_t x, int32_t z, uint32_t layer)
    {
        return static_cast<float>(Hash(static_cast<uint32_t>(x) * 0x9E3779B1u ^ Hash(static_cast<uint32_t>(z) + layer * 0x85EBCA6Bu)) >> 8) / 16777216.0f;
    }

    // The numbers of the grid, smoothly blended between its corners.
    float SmoothNoise(float x, float z, uint32_t layer)
    {
        const float cellX = std::floor(x);
        const float cellZ = std::floor(z);
        const auto eased = [](float t) { return t * t * (3.0f - 2.0f * t); };
        const float alongX = eased(x - cellX);
        const float alongZ = eased(z - cellZ);
        const int32_t ix = static_cast<int32_t>(cellX);
        const int32_t iz = static_cast<int32_t>(cellZ);
        return glm::mix(
            glm::mix(NoiseAtCorner(ix, iz, layer), NoiseAtCorner(ix + 1, iz, layer), alongX),
            glm::mix(NoiseAtCorner(ix, iz + 1, layer), NoiseAtCorner(ix + 1, iz + 1, layer), alongX),
            alongZ);
    }
}

namespace
{
    // The file next to an asset's file that says what it is and which handle it has.
    void WriteAssetMeta(const std::filesystem::path& assetFile, AssetType type, uint64_t handle)
    {
        std::filesystem::path metaFile = assetFile;
        metaFile += ".lxmeta";
        std::ofstream meta(metaFile, std::ios::trunc);
        meta << "{\n    \"Type\": " << static_cast<uint32_t>(type) << ",\n    \"UUID\": " << handle << "\n}";
    }

    // Writes the terrain and the materials of its layers into the project as assets of their own.
    // The materials made in code keep their handles for the benchmark, so the files get others, and
    // the terrain's file is made to name those.
    void SaveTerrainAsAsset(const Terrain& terrain, std::span<const TerrainLayer> layers, std::span<const char* const> layerNames)
    {
        constexpr uint64_t FirstHandleMadeInCode = 7600000000000000001ull;
        constexpr uint64_t FirstHandleInFiles = 7700000000000000001ull;

        const std::filesystem::path folder = Engine::Get().GetContentPaths().ProjectAsset("Terrains");
        std::error_code error;
        std::filesystem::create_directories(folder, error);

        for (size_t layer = 0; layer < layers.size(); ++layer)
        {
            const std::filesystem::path file = folder / (std::string(layerNames[layer]) + ".lxmat");
            if (!MaterialSerializer::Serialize(file, layers[layer].Material))
                LX_ERROR("RenderBench: cannot write {0}", file.string());
            WriteAssetMeta(file, AssetType::Material, FirstHandleInFiles + 1 + layer);
        }

        const std::filesystem::path file = folder / "Forest.lxterrain";
        if (!terrain.Save(file))
        {
            LX_ERROR("RenderBench: cannot write {0}", file.string());
            return;
        }

        std::string text;
        {
            std::ifstream saved(file);
            text.assign(std::istreambuf_iterator<char>(saved), std::istreambuf_iterator<char>());
        }
        for (size_t layer = 0; layer < layers.size(); ++layer)
        {
            const std::string madeInCode = std::to_string(FirstHandleMadeInCode + 1 + layer);
            if (const size_t at = text.find(madeInCode); at != std::string::npos)
                text.replace(at, madeInCode.size(), std::to_string(FirstHandleInFiles + 1 + layer));
        }
        std::ofstream(file, std::ios::trunc) << text;
        WriteAssetMeta(file, AssetType::Terrain, FirstHandleInFiles);

        LX_INFO("Wrote the terrain to {0}. Scenes/ForestAsset.lxscene uses it.", file.string());
    }
}

void CreateTerrain(Scene& scene, AssetManager& assetManager, uint32_t resolution, bool throughFile, bool isScattered, bool savesAsAsset,
    float grassSpacing, float bladesPerUnit, float grassDistance, TreeModels trees)
{
    // Hills from seven layers of noise, each twice as fine and half as high as the one before.
    const float highest = 0.12f * static_cast<float>(resolution);
    std::vector<uint16_t> heights(static_cast<size_t>(resolution) * resolution);
    for (uint32_t z = 0; z < resolution; ++z)
    {
        for (uint32_t x = 0; x < resolution; ++x)
        {
            float height = 0.0f;
            float share = 0.5f;
            float cells = 4.0f / static_cast<float>(resolution);
            for (uint32_t layer = 0; layer < 7; ++layer)
            {
                height += share * SmoothNoise(static_cast<float>(x) * cells, static_cast<float>(z) * cells, layer);
                share *= 0.5f;
                cells *= 2.0f;
            }
            heights[static_cast<size_t>(z) * resolution + x] = static_cast<uint16_t>(std::clamp(height, 0.0f, 1.0f) * 65535.0f);
        }
    }

    // The wood of alders is a forest with meadows in it. Every other terrain is one kind of ground
    // where it is flat and low, as it was before there were alders.
    const bool hasMeadows = isScattered && trees == TreeModels::Alder;

    // Three kinds of ground: forest floor where it is flat and low, rock where it is steep, mud high up.
    // One byte per layer and place, at half the resolution of the heights.
    const uint32_t weightResolution = (resolution - 1) / 2;
    std::vector<uint8_t> weights(static_cast<size_t>(weightResolution) * weightResolution * TerrainLayerCount, 0);
    const auto heightAt = [&](uint32_t x, uint32_t z)
    {
        return highest * static_cast<float>(heights[static_cast<size_t>(std::min(z, resolution - 1)) * resolution + std::min(x, resolution - 1)]) / 65535.0f;
    };
    for (uint32_t z = 0; z < weightResolution; ++z)
    {
        for (uint32_t x = 0; x < weightResolution; ++x)
        {
            // The rise over two steps of the heights, each way.
            const uint32_t hx = x * 2 + 1;
            const uint32_t hz = z * 2 + 1;
            const float riseX = (heightAt(hx + 1, hz) - heightAt(hx - 1, hz)) * 0.5f;
            const float riseZ = (heightAt(hx, hz + 1) - heightAt(hx, hz - 1)) * 0.5f;
            const float steepness = std::sqrt(riseX * riseX + riseZ * riseZ);

            const float rock = glm::smoothstep(0.35f, 0.6f, steepness);
            const float earth = (1.0f - rock) * glm::smoothstep(0.55f, 0.75f, heightAt(hx, hz) / highest);
            const float grass = 1.0f - rock - earth;

            // The wood of alders has meadows in it, a fourth kind of ground, a few hundred units
            // across: the trees keep off it by their rules, and what grows there is grass.
            float meadow = 0.0f;
            if (hasMeadows)
            {
                const float open = 0.65f * SmoothNoise(static_cast<float>(hx) / 260.0f, static_cast<float>(hz) / 260.0f, 21)
                    + 0.35f * SmoothNoise(static_cast<float>(hx) / 70.0f, static_cast<float>(hz) / 70.0f, 22);
                meadow = grass * glm::smoothstep(0.5f, 0.56f, open);
            }

            uint8_t* place = &weights[(static_cast<size_t>(z) * weightResolution + x) * TerrainLayerCount];
            place[0] = static_cast<uint8_t>((grass - meadow) * 255.0f);
            place[1] = static_cast<uint8_t>(rock * 255.0f);
            place[2] = static_cast<uint8_t>(earth * 255.0f);
            place[3] = static_cast<uint8_t>(meadow * 255.0f);
        }
    }

    // The ground of a forest, from Poly Haven: its floor, rock, and mud with leaves. Each is three pictures,
    // the colour, the normal map, and one with roughness in green and metalness in blue.
    const auto makeLayer = [&assetManager](const char* name, float tileSize, uint64_t handle)
    {
        const auto load = [&](const char* map) -> AssetHandle
        {
            const std::string path = std::string("Textures/") + name + "/" + name + "_" + map + "_2k.jpg";
            if (const std::shared_ptr<Texture> texture = assetManager.GetProjectAsset<Texture>(path, AssetLoadMode::Blocking))
                return texture->GetHandle();

            LX_ERROR("RenderBench: cannot load {0}. The ground textures are fetched by tools/fetch-polyhaven.ps1.", path);
            return AssetHandle::Null();
        };

        // The pictures hold the whole look, so the material's own numbers leave them as they are.
        auto material = std::make_shared<Material>();
        material->AlbedoColor = glm::vec4(1.0f);
        material->Roughness = 1.0f;
        material->Metallic = 1.0f;
        material->AlbedoTexture = load("diff");
        material->NormalMap = load("nor_gl");
        material->MetallicRoughnessTexture = load("arm");
        material->UseNormalMap = true;
        assetManager.AddRuntimeAsset(material, AssetHandle(handle));
        return TerrainLayer{ material, tileSize };
    };
    // Where blades of grass grow, the ground under them is grass too: the floor of a forest is brown
    // and shows through as bare earth. The benchmarks without grass keep the ground they had.
    // With meadows, the floor under the trees stays a forest's and the meadows are the grass.
    std::vector<TerrainLayer> layers = {
        bladesPerUnit > 0.0f && !hasMeadows ? makeLayer("leafy_grass", 3.0f, 7600000000000000005ull) : makeLayer("forest_ground_04", 4.0f, 7600000000000000002ull),
        makeLayer("rock_face_03", 8.0f, 7600000000000000003ull),
        makeLayer("brown_mud_leaves_01", 4.0f, 7600000000000000004ull),
    };
    if (hasMeadows)
        layers.push_back(makeLayer("leafy_grass", 3.0f, 7600000000000000005ull));

    // One unit between heights. The handles are fixed, like those of the other things made here.
    const float size = static_cast<float>(resolution - 1);
    auto terrain = std::make_shared<Terrain>(resolution, size, 0.0f, highest, heights);
    terrain->SetLayers(layers, weightResolution, weights);

    // A forest by rules: pines and firs share their places on the forest floor and the mud, saplings
    // stand closer and also where it is steeper. Nothing grows on rock.
    const auto rule = [&assetManager](const std::string& path, float spacing, float density, float steepest, std::array<float, 4> layerShares)
    {
        ScatterRule made;
        made.Mesh = assetManager.GetProjectAsset<StaticMesh>(path, AssetLoadMode::Blocking);
        if (!made.Mesh)
            LX_ERROR("RenderBench: cannot load {0}. The conifers and the grass are fetched by tools/fetch-polyhaven.ps1, the alders are made by tools/convert-megascans-tree.py.", path);
        made.Spacing = spacing;
        made.Density = density;
        made.SteepestSlope = steepest;
        made.LayerShares = layerShares;
        return made;
    };
    std::vector<ScatterRule> rules;
    if (isScattered && trees == TreeModels::Alder)
    {
        // A wood of alders with meadows in it. The grown trees share their places and take all of
        // them, 7 units apart where their crowns are 6 to 16 wide, so the canopy is closed: mostly
        // those that grew up among others, tall with a small crown, and some with the wide crown of
        // a tree that stood free. They keep off the meadows. Young trees are the undergrowth, few
        // and on places of their own, so they take none from the grown ones. What is no taller than
        // a person stands only around the viewer, and thinly out on the meadows too.
        struct Alder
        {
            const char* Name;
            float Share;
        };
        const auto alders = [&](std::span<const Alder> kinds, float spacing, float steepest, float farthest, std::array<float, 4> layerShares)
        {
            for (const Alder& kind : kinds)
            {
                ScatterRule made = rule(std::string("Models/black_alder/black_alder_") + kind.Name + ".gltf", spacing, kind.Share, steepest, layerShares);
                made.FarthestDistance = farthest;
                rules.push_back(made);
            }
        };
        const Alder grown[] = {
            { "forest_01", 0.17f }, { "forest_02", 0.17f }, { "forest_03", 0.17f }, { "forest_04", 0.14f }, { "forest_05", 0.14f },
            { "field_01", 0.04f }, { "field_02", 0.02f }, { "field_03", 0.04f }, { "field_04", 0.055f }, { "field_05", 0.055f },
        };
        const Alder young[] = { { "forest_06", 0.03f }, { "forest_07", 0.03f }, { "forest_08", 0.03f }, { "forest_09", 0.03f }, { "sapling_06", 0.03f } };
        const Alder small[] = {
            { "sapling_01", 0.04f }, { "sapling_02", 0.04f }, { "sapling_03", 0.04f }, { "sapling_04", 0.04f }, { "sapling_05", 0.04f },
            { "seedling_01", 0.08f }, { "seedling_02", 0.08f },
        };
        alders(grown, 7.0f, 28.0f, 0.0f, { 1.0f, 0.0f, 0.6f, 0.0f });
        alders(young, 5.0f, 32.0f, 0.0f, { 1.0f, 0.0f, 0.6f, 0.0f });
        alders(small, 2.5f, 32.0f, 60.0f, { 1.0f, 0.0f, 0.5f, 0.2f });
    }
    else if (isScattered)
    {
        rules.push_back(rule("Models/pine_tree_01/pine_tree_01_a.gltf", 14.0f, 0.35f, 25.0f, { 1.0f, 0.0f, 0.5f, 0.0f }));
        rules.push_back(rule("Models/fir_tree_01/fir_tree_01_a.gltf", 14.0f, 0.35f, 25.0f, { 1.0f, 0.0f, 0.5f, 0.0f }));
        rules.push_back(rule("Models/fir_tree_01/fir_tree_01_b.gltf", 14.0f, 0.2f, 25.0f, { 1.0f, 0.0f, 0.5f, 0.0f }));
        rules.push_back(rule("Models/fir_sapling_medium/fir_sapling_medium_a.gltf", 6.0f, 0.3f, 32.0f, { 1.0f, 0.0f, 1.0f, 0.0f }));
        rules.push_back(rule("Models/fir_sapling_medium/fir_sapling_medium_b.gltf", 6.0f, 0.2f, 32.0f, { 1.0f, 0.0f, 1.0f, 0.0f }));
    }

    // Grass: the clumps of one model share their places, the small ones most of them. A clump is
    // from 28 to 6,422 triangles, so how often each stands decides what the grass costs: this mix
    // comes to about 300 triangles a place.
    if (grassSpacing > 0.0f)
    {
        struct Clump
        {
            const char* Name;
            float Share;
        };
        const Clump clumps[] = {
            { "tiny_a", 0.08f }, { "tiny_b", 0.08f }, { "tiny_c", 0.08f }, { "tiny_d", 0.08f }, { "tiny_e", 0.08f }, { "tiny_f", 0.08f },
            { "tall_a", 0.12f }, { "tall_b", 0.12f }, { "tall_c", 0.12f },
            { "small_a", 0.06f }, { "small_b", 0.06f }, { "mid_b", 0.03f }, { "large_b", 0.01f },
        };
        for (const Clump& clump : clumps)
        {
            ScatterRule grass = rule(std::string("Models/grass_medium_01/grass_medium_01_") + clump.Name + ".gltf", grassSpacing, clump.Share, 35.0f, { 1.0f, 0.0f, 0.3f, 0.0f });
            grass.SmallestSize = 0.8f;
            grass.LargestSize = 1.4f;
            grass.FarthestDistance = grassDistance;
            rules.push_back(grass);
        }
    }
    if (!rules.empty())
        terrain->SetScatterRules(rules);

    // Blades grow where the clumps would stand: on the forest floor, thinly on the third layer.
    if (bladesPerUnit > 0.0f)
    {
        TerrainGrass grass;
        grass.Density = bladesPerUnit;
        grass.FarthestDistance = grassDistance;
        grass.SteepestSlope = 35.0f;

        // Under a closed canopy little grass grows: most of it is out on the meadows.
        grass.LayerShares = hasMeadows ? std::array<float, 4>{ 0.3f, 0.0f, 0.2f, 1.0f } : std::array<float, 4>{ 1.0f, 0.0f, 0.3f, 0.0f };
        terrain->SetGrass(grass);
    }

    if (savesAsAsset)
    {
        const char* const layerNames[] = { "ForestFloor", "ForestRock", "ForestMud", "ForestMeadow" };
        SaveTerrainAsAsset(*terrain, layers, layerNames);
    }

    // For checking the terrain's file: saved, and the one that is drawn read back from what was saved.
    // The pictures have to come out as without this.
    if (throughFile)
    {
        const std::filesystem::path file = Engine::Get().GetContentPaths().TempDirectory() / "BenchTerrain.lxterrain";
        if (terrain->Save(file))
        {
            if (std::shared_ptr<Terrain> loaded = Terrain::LoadFromFile(file))
                terrain = std::move(loaded);
            else
                LX_ERROR("RenderBench: cannot load the terrain back from {0}", file.string());
        }
    }
    assetManager.AddRuntimeAsset(terrain, AssetHandle(7600000000000000001ull));

    Entity entity = scene.CreateEntity("Terrain");
    entity.AddComponent<TerrainComponent>().Terrain = AssetRef<Terrain>(terrain);
    entity.GetComponent<TransformComponent>().SetTranslation(glm::vec3(-0.5f * size, 0.0f, -0.5f * size));

    LX_INFO("Created a terrain of {0} by {0} heights.", resolution);
}

namespace
{
    constexpr float BallRadius = 0.5f;
    constexpr uint32_t RayFrame = 5;
    constexpr uint32_t ReportFrame = 540;

    // The scene's terrain, where its first corner lies, and its entity.
    struct FoundTerrain
    {
        std::shared_ptr<Terrain> Asset;
        glm::vec3 Origin{ 0.0f };
        entt::entity Handle = entt::null;
    };

    FoundTerrain FindTerrain(Scene& scene)
    {
        const auto terrains = scene.Reg().view<TransformComponent, TerrainComponent>();
        for (auto entity : terrains)
        {
            auto [transform, terrain] = terrains.get<TransformComponent, TerrainComponent>(entity);
            return { terrain.Terrain.Get(), transform.GetTranslation(), entity };
        }
        return {};
    }
}

void KeepCameraAboveGround(Scene& scene, float height)
{
    const FoundTerrain terrain = FindTerrain(scene);
    if (!terrain.Asset || !terrain.Asset->IsLoaded())
        return;

    const auto cameras = scene.Reg().view<TransformComponent, CameraComponent>();
    for (const auto entity : cameras)
    {
        if (!cameras.get<CameraComponent>(entity).Primary)
            continue;

        TransformComponent& transform = cameras.get<TransformComponent>(entity);
        glm::vec3 place = transform.GetTranslation();
        place.y = terrain.Origin.y + terrain.Asset->GetHeightAtPlace(place.x - terrain.Origin.x, place.z - terrain.Origin.z) + height;
        transform.SetTranslation(place);
        transform.PreviousTranslation = place;
        return;
    }
}

TerrainPhysicsCheck::TerrainPhysicsCheck(Scene& scene, uint32_t balls)
{
    const FoundTerrain terrain = FindTerrain(scene);
    if (!terrain.Asset)
    {
        LX_ERROR("RenderBench: TerrainBalls needs a terrain.");
        return;
    }
    scene.Reg().emplace<TerrainColliderComponent>(terrain.Handle);

    // A square of balls over the middle half of the terrain, a little above the ground, at places
    // between the heights so that they land on slopes and edges alike.
    const uint32_t perSide = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(balls))));
    const float size = terrain.Asset->GetSize();
    for (uint32_t index = 0; index < balls; ++index)
    {
        const float x = size * (0.25f + 0.5f * (static_cast<float>(index % perSide) + 0.37f) / static_cast<float>(perSide));
        const float z = size * (0.25f + 0.5f * (static_cast<float>(index / perSide) + 0.61f) / static_cast<float>(perSide));

        Entity ball = scene.CreateEntity("Ball");
        ball.SetTranslation(terrain.Origin + glm::vec3(x, terrain.Asset->GetHeightAtPlace(x, z) + 3.0f, z));
        ball.AddComponent<SphereColliderComponent>().Radius = BallRadius;
        ball.AddComponent<RigidBodyComponent>(BodyType::Dynamic);
    }
}

void TerrainPhysicsCheck::Update(Scene& scene, float deltaTime)
{
    const FoundTerrain terrain = FindTerrain(scene);
    if (!terrain.Asset)
        return;

    const auto balls = scene.Reg().view<TransformComponent, RigidBodyComponent, SphereColliderComponent>();
    for (auto entity : balls)
    {
        const glm::vec3 place = balls.get<TransformComponent>(entity).GetTranslation() - terrain.Origin;
        m_LowestClearance = std::min(m_LowestClearance, place.y - terrain.Asset->GetHeightAtPlace(place.x, place.z));
    }

    // The collider's bodies are made with the first step of the physics.
    if (deltaTime <= 0.0f)
        return;

    ++m_Frame;
    if (m_Frame == RayFrame)
        ShootRays(scene);
    if (m_Frame == ReportFrame)
        Report(scene);
}

void TerrainPhysicsCheck::ShootRays(Scene& scene) const
{
    const FoundTerrain terrain = FindTerrain(scene);
    PhysicsWorld* physics = scene.GetPhysicsWorld();
    if (!physics)
    {
        LX_ERROR("RenderBench: no physics world to check the terrain with.");
        return;
    }

    // Rays straight down at places all over the terrain, tile edges included. The balls are not
    // in the way: a ray that hits one is left out.
    constexpr uint32_t perSide = 64;
    const float size = terrain.Asset->GetSize();
    const float from = terrain.Asset->GetHighest() + 10.0f;
    uint32_t hits = 0;
    uint32_t misses = 0;
    float farthestOff = 0.0f;
    for (uint32_t index = 0; index < perSide * perSide; ++index)
    {
        // Every eighth ray runs along the edge between two tiles.
        float x = size * (static_cast<float>(index % perSide) + 0.43f) / static_cast<float>(perSide);
        const float z = size * (static_cast<float>(index / perSide) + 0.71f) / static_cast<float>(perSide);
        if (index % 8 == 0)
            x = std::round(x / terrain.Asset->GetTileSize()) * terrain.Asset->GetTileSize();
        x = std::clamp(x, 0.01f, size - 0.01f);

        const RaycastHit hit = physics->Raycast(terrain.Origin + glm::vec3(x, from, z), glm::vec3(0.0f, -1.0f, 0.0f), from - terrain.Asset->GetLowest() + 20.0f);
        if (!hit.Hit)
        {
            ++misses;
            continue;
        }
        if (hit.Entity != terrain.Handle)
            continue;

        ++hits;
        farthestOff = std::max(farthestOff, std::abs(hit.Point.y - terrain.Origin.y - terrain.Asset->GetHeightAtPlace(x, z)));
    }
    LX_INFO("Terrain physics: {0} rays hit the ground, {1} fell through. The farthest hit is {2:.4f} units off the terrain's own height.", hits, misses, farthestOff);
}

void TerrainPhysicsCheck::Report(Scene& scene) const
{
    const FoundTerrain terrain = FindTerrain(scene);
    uint32_t count = 0;
    uint32_t lying = 0;
    const auto balls = scene.Reg().view<TransformComponent, RigidBodyComponent, SphereColliderComponent>();
    for (auto entity : balls)
    {
        const glm::vec3 place = balls.get<TransformComponent>(entity).GetTranslation() - terrain.Origin;
        const float clearance = place.y - terrain.Asset->GetHeightAtPlace(place.x, place.z);

        // A ball on a slope has its middle more than its radius above the ground straight under it.
        ++count;
        if (clearance < BallRadius * 2.0f)
            ++lying;
    }
    LX_INFO("Terrain physics: {0} of {1} balls lie on the ground. The lowest a ball's middle ever was above the ground: {2:.3f} units, with a radius of {3}.", lying, count, m_LowestClearance, BallRadius);
}

FreeCamera::FreeCamera(Scene& scene, const glm::vec3* position, const glm::vec3* target)
{
    Input::BindAxis("FreeCameraForward", KeyCode::W, KeyCode::S);
    Input::BindAxis("FreeCameraRight", KeyCode::D, KeyCode::A);
    Input::BindAxis("FreeCameraUp", KeyCode::E, KeyCode::Q);
    Input::BindAction("FreeCameraFast", KeyCode::LeftShift);

    // The mouse turns the camera, so it is kept in the window. In the editor, Shift and F1 give it back.
    Input::SetCursorMode(CursorMode::Locked);

    const auto cameras = scene.Reg().view<TransformComponent, CameraComponent>();
    for (const auto entity : cameras)
    {
        if (!cameras.get<CameraComponent>(entity).Primary)
            continue;

        TransformComponent& transform = cameras.get<TransformComponent>(entity);
        if (position)
            transform.SetTranslation(*position);

        // Which way it looks to begin with: at the target, or as the scene has it.
        glm::vec3 looking = glm::rotate(transform.GetRotation(), glm::vec3(0.0f, 0.0f, -1.0f));
        if (position && target && glm::distance(*position, *target) > 0.0001f)
            looking = glm::normalize(*target - *position);
        m_Pitch = std::asin(std::clamp(looking.y, -1.0f, 1.0f));
        m_Yaw = std::atan2(looking.x, -looking.z);
        break;
    }
}

void FreeCamera::Update(Scene& scene, float deltaTime)
{
    constexpr float RadiansPerPixel = 0.0025f;
    constexpr float UnitsPerSecond = 12.0f;
    constexpr float FastFactor = 8.0f;

    // Only while the game has the mouse: in the editor it can be given back to work in the panels.
    if (Input::GetCursorMode() != CursorMode::Locked)
        return;

    const glm::vec2 mouse = Input::GetMouseDelta();
    m_Yaw += mouse.x * RadiansPerPixel;
    m_Pitch = std::clamp(m_Pitch - mouse.y * RadiansPerPixel, -1.55f, 1.55f);

    // Turned about the upward axis first, then tilted: the horizon stays level.
    const glm::quat rotation = glm::angleAxis(-m_Yaw, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(m_Pitch, glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 forward = glm::rotate(rotation, glm::vec3(0.0f, 0.0f, -1.0f));
    const glm::vec3 right = glm::rotate(rotation, glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 direction = forward * Input::GetAxis("FreeCameraForward") + right * Input::GetAxis("FreeCameraRight")
        + glm::vec3(0.0f, 1.0f, 0.0f) * Input::GetAxis("FreeCameraUp");
    const float speed = UnitsPerSecond * (Input::GetButton("FreeCameraFast") ? FastFactor : 1.0f);

    const auto cameras = scene.Reg().view<TransformComponent, CameraComponent>();
    for (const auto entity : cameras)
    {
        if (!cameras.get<CameraComponent>(entity).Primary)
            continue;

        TransformComponent& transform = cameras.get<TransformComponent>(entity);
        transform.SetRotation(rotation);
        transform.SetTranslation(transform.GetTranslation() + direction * (speed * deltaTime));
        break;
    }
}
