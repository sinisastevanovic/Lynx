#include "TerrainScatterer.h"

#include "Scene.h"
#include "Components/Components.h"
#include "Components/TerrainComponent.h"
#include "Lynx/Asset/StaticMesh.h"
#include "Lynx/Asset/Terrain.h"
#include "Lynx/Core/WorkerPool.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Lynx
{
    namespace
    {
        // A number that looks random for every input and is the same every time.
        uint32_t Hash(uint32_t value)
        {
            value ^= value >> 16;
            value *= 0x7FEB352Du;
            value ^= value >> 15;
            value *= 0x846CA68Bu;
            value ^= value >> 16;
            return value;
        }

        // From 0 to just under 1, for a square of the grid of points and one of the things drawn for it.
        float Chance(int32_t squareX, int32_t squareZ, uint32_t pattern, uint32_t what)
        {
            const uint32_t mixed = Hash(static_cast<uint32_t>(squareX) * 0x9E3779B1u ^ Hash(static_cast<uint32_t>(squareZ) + pattern * 0x85EBCA6Bu + what * 0xC2B2AE35u));
            return static_cast<float>(mixed >> 8) / 16777216.0f;
        }

        // How dense a rule's kind stands at a place, 0 to 1.
        float DensityAt(const ScatterRule& rule, float height, float slopeInDegrees, const std::array<float, 4>& layers)
        {
            if (height < rule.LowestHeight || height > rule.HighestHeight)
                return 0.0f;

            // Thinning out over the last fifth of the slopes it grows on.
            const float steepest = std::max(rule.SteepestSlope, 0.01f);
            const float onSlope = 1.0f - glm::smoothstep(0.8f * steepest, steepest, slopeInDegrees);

            float onGround = 0.0f;
            for (size_t layer = 0; layer < layers.size(); ++layer)
                onGround += layers[layer] * rule.LayerShares[layer];

            return std::clamp(rule.Density, 0.0f, 1.0f) * onSlope * std::clamp(onGround, 0.0f, 1.0f);
        }
    }

    std::vector<ScatterInstance> ScatterOverTile(const TerrainTileCopy& tile, const std::vector<ScatterRule>& rules, const glm::vec3& origin)
    {
        return ScatterOverArea(tile, rules, origin, glm::vec2(0.0f), glm::vec2(tile.Size));
    }

    std::vector<ScatterInstance> ScatterOverArea(const TerrainTileCopy& tile, const std::vector<ScatterRule>& rules, const glm::vec3& origin,
        const glm::vec2& first, const glm::vec2& size)
    {
        std::vector<ScatterInstance> instances;

        // The part of the rectangle that lies on the tile.
        const glm::vec2 lowest = glm::max(first, glm::vec2(0.0f));
        const glm::vec2 highest = glm::min(first + size, glm::vec2(tile.Size));
        if (lowest.x >= highest.x || lowest.y >= highest.y)
            return instances;

        // Rules of one spacing are worked through together, the first of them leading.
        std::vector<bool> isDone(rules.size(), false);
        for (size_t leading = 0; leading < rules.size(); ++leading)
        {
            const float spacing = rules[leading].Spacing;
            if (isDone[leading] || spacing <= 0.0f)
                continue;

            std::vector<uint32_t> sharing;
            for (size_t index = leading; index < rules.size(); ++index)
            {
                if (rules[index].Spacing == spacing)
                {
                    isDone[index] = true;
                    if (rules[index].Mesh)
                        sharing.push_back(static_cast<uint32_t>(index));
                }
            }
            if (sharing.empty())
                continue;

            // The pattern belongs to the spacing, whichever rules use it.
            uint32_t pattern = 0;
            std::memcpy(&pattern, &spacing, sizeof(pattern));

            // The squares of the grid that reach into the rectangle. The grid is anchored at the
            // terrain's first corner, so the points are the same whoever looks at a square.
            const int32_t firstX = static_cast<int32_t>(std::floor((tile.Origin.x + lowest.x) / spacing));
            const int32_t firstZ = static_cast<int32_t>(std::floor((tile.Origin.y + lowest.y) / spacing));
            const int32_t lastX = static_cast<int32_t>(std::floor((tile.Origin.x + highest.x) / spacing));
            const int32_t lastZ = static_cast<int32_t>(std::floor((tile.Origin.y + highest.y) / spacing));
            for (int32_t squareZ = firstZ; squareZ <= lastZ; ++squareZ)
            {
                for (int32_t squareX = firstX; squareX <= lastX; ++squareX)
                {
                    // One point per square, anywhere in it. A point on the border between two
                    // rectangles belongs to the one it lies in, so none is placed twice.
                    const float x = (static_cast<float>(squareX) + Chance(squareX, squareZ, pattern, 0)) * spacing - tile.Origin.x;
                    const float z = (static_cast<float>(squareZ) + Chance(squareX, squareZ, pattern, 1)) * spacing - tile.Origin.y;
                    if (x < lowest.x || z < lowest.y || x >= highest.x || z >= highest.y)
                        continue;

                    const float height = tile.HeightAt(x, z);
                    const float slope = glm::degrees(std::acos(std::clamp(tile.NormalAt(x, z).y, 0.0f, 1.0f)));
                    const std::array<float, 4> layers = tile.LayersAt(x, z);

                    // The rules lie on top of each other from 0 upwards, each as wide as its density
                    // here. The point falls to the one its threshold lies in, or to none.
                    const float threshold = Chance(squareX, squareZ, pattern, 2);
                    float below = 0.0f;
                    for (const uint32_t index : sharing)
                    {
                        const ScatterRule& rule = rules[index];
                        const float density = DensityAt(rule, height, slope, layers);
                        if (threshold >= below + density)
                        {
                            below += density;
                            continue;
                        }

                        const float size = glm::mix(rule.SmallestSize, rule.LargestSize, Chance(squareX, squareZ, pattern, 3));
                        const glm::vec3 position = origin + glm::vec3(tile.Origin.x + x, height, tile.Origin.y + z);
                        instances.push_back(ScatterInstance::At(position, Chance(squareX, squareZ, pattern, 4), size, index));
                        break;
                    }
                }
            }
        }

        return instances;
    }

    namespace
    {
        // About how long the side of a square of ground near the viewer is, in units. A tile is cut
        // into a whole number of them.
        constexpr float WantedSquareSize = 32.0f;

        // The patches of a component are numbered: the tiles first, the squares from here on.
        constexpr uint64_t FirstSquarePatch = 1ull << 32;

        // The rules of a list that are drawn up to a distance, or those that are drawn however far.
        // The others stay in the list without a mesh, so that a rule keeps its number.
        std::shared_ptr<const std::vector<ScatterRule>> RulesDrawn(const std::vector<ScatterRule>& rules, bool upToADistance)
        {
            auto chosen = std::make_shared<std::vector<ScatterRule>>(rules);
            bool isAnyLeft = false;
            for (ScatterRule& rule : *chosen)
            {
                if ((rule.FarthestDistance > 0.0f) != upToADistance)
                    rule.Mesh = nullptr;
                isAnyLeft |= rule.Mesh != nullptr;
            }
            return isAnyLeft ? chosen : nullptr;
        }

        // How far a place is from a square, along the ground. Zero inside it.
        float DistanceToSquare(const glm::vec2& place, const glm::vec2& first, float size)
        {
            const glm::vec2 nearest = glm::clamp(place, first, first + glm::vec2(size));
            return glm::distance(place, nearest);
        }
    }

    TerrainScatterer::TerrainScatterer() = default;

    // The pool goes first and waits for the job that is in work, which writes to the list of finished ones.
    TerrainScatterer::~TerrainScatterer() = default;

    void TerrainScatterer::Update(Scene& scene, const glm::vec3& viewer)
    {
        entt::registry& registry = scene.Reg();

        // An entity that is gone, or has no terrain any more, loses what was scattered for it.
        for (auto it = m_Scattered.begin(); it != m_Scattered.end();)
        {
            if (registry.valid(it->first) && registry.all_of<TransformComponent, TerrainComponent>(it->first))
            {
                ++it;
                continue;
            }
            if (registry.valid(it->first))
                registry.remove<ScatterComponent>(it->first);
            m_JobsInWork -= it->second.JobsInWork;
            it = m_Scattered.erase(it);
        }

        // Nothing is listened for: the few terrains of a scene are looked at every frame, which also
        // catches a terrain that was reloaded, moved, or given other rules.
        const auto terrains = registry.view<TransformComponent, TerrainComponent>();
        for (const entt::entity entity : terrains)
        {
            const std::shared_ptr<Terrain> terrain = terrains.get<TerrainComponent>(entity).Terrain.Get();
            if (!terrain || !terrain->IsLoaded() || terrain->GetTilesPerSide() == 0)
                continue;

            // Like the renderer, scattering takes the entity's position as the terrain's first corner
            // and nothing else of its transform.
            const glm::vec3 origin(terrains.get<TransformComponent>(entity).GetWorldMatrix()[3]);
            const bool isKnown = m_Scattered.contains(entity);
            if (!isKnown && terrain->GetScatterRules().empty())
                continue;

            Scattered& scattered = m_Scattered[entity];
            const bool isCurrent = isKnown && scattered.Terrain == terrain->GetHandle() && scattered.Version == terrain->GetVersion()
                && scattered.RulesVersion == terrain->GetScatterVersion() && scattered.Origin == origin;
            if (!isCurrent)
            {
                Restart(scattered, entity, *terrain, origin);
                if (terrain->GetScatterRules().empty())
                {
                    registry.remove<ScatterComponent>(entity);
                    continue;
                }
            }

            UpdateSquares(scene, scattered, entity, *terrain, viewer);
        }

        TakeFinished(scene);

        // A start whose last job came back in an earlier frame, or that had none, is shown here.
        for (auto& [entity, scattered] : m_Scattered)
        {
            if (!scattered.IsShown && scattered.JobsInWork == 0 && !scattered.Kinds.empty())
                Show(scene, scattered, entity);
        }
    }

    void TerrainScatterer::Restart(Scattered& scattered, entt::entity entity, const Terrain& terrain, const glm::vec3& origin)
    {
        // What is still in work for what it was before is dropped when it comes back.
        m_JobsInWork -= scattered.JobsInWork;
        scattered = Scattered();
        scattered.Terrain = terrain.GetHandle();
        scattered.Version = terrain.GetVersion();
        scattered.RulesVersion = terrain.GetScatterVersion();
        scattered.Origin = origin;
        scattered.Start = ++m_Starts;
        scattered.StartedAt = std::chrono::steady_clock::now();

        const std::vector<ScatterRule>& rules = terrain.GetScatterRules();
        if (rules.empty())
            return;

        for (const ScatterRule& rule : rules)
        {
            scattered.Kinds.push_back({ rule.Mesh, std::max(rule.FarthestDistance, 0.0f) });
            if (rule.Mesh)
                scattered.NearDistance = std::max(scattered.NearDistance, rule.FarthestDistance);
        }
        scattered.EverywhereRules = RulesDrawn(rules, false);
        scattered.NearRules = RulesDrawn(rules, true);

        const uint32_t tilesPerSide = terrain.GetTilesPerSide();
        scattered.SquaresPerTileSide = std::max(1u, static_cast<uint32_t>(std::round(terrain.GetTileSize() / WantedSquareSize)));
        scattered.SquaresPerSide = tilesPerSide * scattered.SquaresPerTileSide;
        scattered.SquareSize = terrain.GetTileSize() / static_cast<float>(scattered.SquaresPerTileSide);

        if (!m_Workers)
            m_Workers = std::make_unique<WorkerPool>(1);
        if (!scattered.EverywhereRules)
            return;

        scattered.Tiles.resize(static_cast<size_t>(tilesPerSide) * tilesPerSide);
        scattered.TilesMissing = static_cast<uint32_t>(scattered.Tiles.size());
        scattered.JobsInWork += scattered.TilesMissing;
        m_JobsInWork += scattered.TilesMissing;

        // A worker gets a copy of the tile and of the rules: the terrain may change meanwhile.
        for (uint32_t tile = 0; tile < scattered.Tiles.size(); ++tile)
        {
            auto copy = std::make_shared<const TerrainTileCopy>(terrain.CopyTile(tile % tilesPerSide, tile / tilesPerSide));
            m_Workers->Submit([this, entity, tile, start = scattered.Start, origin, copy, rules = scattered.EverywhereRules]()
            {
                Finished finished{ entity, start, false, tile, ScatterOverTile(*copy, *rules, origin) };
                std::lock_guard<std::mutex> lock(m_FinishedMutex);
                m_Finished.push_back(std::move(finished));
            });
        }
    }

    void TerrainScatterer::UpdateSquares(Scene& scene, Scattered& scattered, entt::entity entity, const Terrain& terrain, const glm::vec3& viewer)
    {
        if (!scattered.NearRules || scattered.SquaresPerSide == 0)
            return;

        // Squares are made up to one square beyond the distance their things are drawn to, and kept
        // up to two: a viewer who walks back and forth over a border makes nothing twice.
        const glm::vec2 place(viewer.x - scattered.Origin.x, viewer.z - scattered.Origin.z);
        const float size = scattered.SquareSize;
        const float madeWithin = scattered.NearDistance + size;
        const float keptWithin = madeWithin + size;

        entt::registry& registry = scene.Reg();
        bool isChanged = false;
        for (auto square = scattered.Squares.begin(); square != scattered.Squares.end();)
        {
            const glm::vec2 first(static_cast<float>(square->first % scattered.SquaresPerSide) * size, static_cast<float>(square->first / scattered.SquaresPerSide) * size);
            if (DistanceToSquare(place, first, size) <= keptWithin)
            {
                ++square;
                continue;
            }

            // One that is still in work is dropped when it comes back.
            if (square->second.IsInWork)
            {
                --scattered.JobsInWork;
                --m_JobsInWork;
            }
            if (scattered.IsShown && square->second.Instances)
            {
                registry.get<ScatterComponent>(entity).Patches.erase(FirstSquarePatch + square->first);
                isChanged = true;
            }
            square = scattered.Squares.erase(square);
        }

        const auto squareAt = [&scattered, size](float along)
        {
            const float number = std::floor(along / size);
            return static_cast<uint32_t>(std::clamp(number, 0.0f, static_cast<float>(scattered.SquaresPerSide - 1)));
        };
        const uint32_t tilesPerSide = terrain.GetTilesPerSide();
        std::vector<uint32_t> tilesInUse;
        for (uint32_t squareZ = squareAt(place.y - madeWithin); squareZ <= squareAt(place.y + madeWithin); ++squareZ)
        {
            for (uint32_t squareX = squareAt(place.x - madeWithin); squareX <= squareAt(place.x + madeWithin); ++squareX)
            {
                const glm::vec2 first(static_cast<float>(squareX) * size, static_cast<float>(squareZ) * size);
                if (DistanceToSquare(place, first, size) > madeWithin)
                    continue;

                const uint32_t tileX = squareX / scattered.SquaresPerTileSide;
                const uint32_t tileZ = squareZ / scattered.SquaresPerTileSide;
                const uint32_t tile = tileZ * tilesPerSide + tileX;
                tilesInUse.push_back(tile);

                const uint32_t number = squareZ * scattered.SquaresPerSide + squareX;
                if (scattered.Squares.contains(number))
                    continue;

                // The copy of a tile is shared by the squares on it and made when the first asks.
                std::shared_ptr<const TerrainTileCopy>& copy = scattered.TileCopies[tile];
                if (!copy)
                    copy = std::make_shared<const TerrainTileCopy>(terrain.CopyTile(tileX, tileZ));

                scattered.Squares[number].IsInWork = true;
                ++scattered.JobsInWork;
                ++m_JobsInWork;

                const glm::vec2 firstInTile = first - copy->Origin;
                m_Workers->Submit([this, entity, number, start = scattered.Start, origin = scattered.Origin, copy, rules = scattered.NearRules, firstInTile, size]()
                {
                    Finished finished{ entity, start, true, number, ScatterOverArea(*copy, *rules, origin, firstInTile, glm::vec2(size)) };
                    std::lock_guard<std::mutex> lock(m_FinishedMutex);
                    m_Finished.push_back(std::move(finished));
                });
            }
        }

        // A copy that no square near the viewer stands on any more is let go. A job in work keeps its own.
        std::erase_if(scattered.TileCopies, [&tilesInUse](const auto& copy) { return std::ranges::find(tilesInUse, copy.first) == tilesInUse.end(); });

        if (isChanged)
            registry.patch<ScatterComponent>(entity);
    }

    void TerrainScatterer::TakeFinished(Scene& scene)
    {
        std::vector<Finished> finished;
        {
            std::lock_guard<std::mutex> lock(m_FinishedMutex);
            finished.swap(m_Finished);
        }

        entt::registry& registry = scene.Reg();
        std::vector<entt::entity> changed;
        for (Finished& job : finished)
        {
            const auto found = m_Scattered.find(job.Entity);
            if (found == m_Scattered.end() || found->second.Start != job.Start)
                continue;

            Scattered& scattered = found->second;
            auto instances = std::make_shared<const std::vector<ScatterInstance>>(std::move(job.Instances));
            if (!job.IsSquare)
            {
                scattered.Tiles[job.Number] = std::move(instances);
                --scattered.TilesMissing;
            }
            else
            {
                // A square the viewer has left since was dropped, and so is this.
                const auto square = scattered.Squares.find(job.Number);
                if (square == scattered.Squares.end() || !square->second.IsInWork)
                    continue;

                square->second.Instances = instances;
                square->second.IsInWork = false;
                if (scattered.IsShown && registry.valid(job.Entity))
                {
                    registry.get<ScatterComponent>(job.Entity).Patches[FirstSquarePatch + job.Number] = std::move(instances);
                    if (std::ranges::find(changed, job.Entity) == changed.end())
                        changed.push_back(job.Entity);
                }
            }
            --scattered.JobsInWork;
            --m_JobsInWork;
        }

        for (const entt::entity entity : changed)
            registry.patch<ScatterComponent>(entity);
    }

    void TerrainScatterer::Show(Scene& scene, Scattered& scattered, entt::entity entity)
    {
        scattered.IsShown = true;
        entt::registry& registry = scene.Reg();
        if (!registry.valid(entity))
            return;

        // Everything at once, in place of what the component showed before.
        ScatterComponent component;
        component.Kinds = scattered.Kinds;
        size_t count = 0;
        for (uint32_t tile = 0; tile < scattered.Tiles.size(); ++tile)
        {
            component.Patches[tile] = scattered.Tiles[tile];
            count += scattered.Tiles[tile] ? scattered.Tiles[tile]->size() : 0;
        }
        size_t nearCount = 0;
        for (const auto& [number, square] : scattered.Squares)
        {
            if (!square.Instances)
                continue;
            component.Patches[FirstSquarePatch + number] = square.Instances;
            nearCount += square.Instances->size();
        }

        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - scattered.StartedAt).count();
        LX_CORE_INFO("Scattered {0} instances over a terrain of {1} tiles, and {2} near the viewer, in {3:.0f} ms.",
            count, scattered.Tiles.size(), nearCount, seconds * 1000.0);
        registry.emplace_or_replace<ScatterComponent>(entity, std::move(component));
    }
}
