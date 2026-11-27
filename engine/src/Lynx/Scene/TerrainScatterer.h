#pragma once
#include "Lynx/Core.h"
#include "Scatter.h"
#include "Lynx/Asset/TerrainScatter.h"
#include "Lynx/UUID.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Lynx
{
    class Scene;
    class WorkerPool;

    // The instances that the rules scatter over a part of one tile of a terrain, the same every time.
    //
    // After "GPU-Based Run-Time Procedural Placement in Horizon Zero Dawn" (van Muijden, GDC 2017):
    // a rule never places a thing, it says how dense its kind stands at a place. The places come from
    // a fixed pattern of points that is anchored in the terrain, one point in every square of a grid
    // as wide as the rule's spacing, and every point has a threshold of its own. A point becomes an
    // instance where the density is above its threshold. Rules with the same spacing share the points
    // and lie on top of each other between 0 and 1, in the order of the list, so that a point falls
    // to one of them at most.
    //
    // rules are those of the terrain, and a rule's number in the list is the kind of its instances.
    // A rule without a mesh places nothing. origin is where the terrain's first corner lies in the
    // world. The part is a rectangle given in units from the tile's first corner: a point belongs to
    // the rectangle it lies in, so rectangles that tile the ground place every point once.
    LX_API std::vector<ScatterInstance> ScatterOverArea(const TerrainTileCopy& tile, const std::vector<ScatterRule>& rules, const glm::vec3& origin,
        const glm::vec2& first, const glm::vec2& size);

    // The same over the whole tile.
    LX_API std::vector<ScatterInstance> ScatterOverTile(const TerrainTileCopy& tile, const std::vector<ScatterRule>& rules, const glm::vec3& origin);

    // Keeps the terrains of a scene scattered: every entity with a terrain whose asset has rules gets
    // a ScatterComponent with what the rules place, made anew when the terrain, its rules or its
    // position change. The placing runs on a thread of its own, and the instances there were stay
    // until the new ones are complete.
    //
    // A rule that is drawn however far away is scattered over the whole terrain, tile by tile, each
    // tile a patch of the component. A rule that is drawn up to a distance (ScatterRule::FarthestDistance),
    // grass, would be far too many for that: it is scattered over the squares of ground around the
    // viewer only, each square a patch that comes when the viewer gets near and goes when it leaves.
    // The squares are made one square ahead of the distance, so that they are there before they are seen.
    //
    // Call Update once a frame, in the editor as while playing: scattered things are part of how a
    // terrain looks, not of the game.
    class LX_API TerrainScatterer
    {
    public:
        TerrainScatterer();
        ~TerrainScatterer();

        // viewer is where the scene is looked at from, in the world.
        void Update(Scene& scene, const glm::vec3& viewer);

        // True while something is being scattered that is not shown yet.
        bool IsScattering() const { return m_JobsInWork > 0; }

    private:
        // A square of ground near the viewer.
        struct Square
        {
            ScatterComponent::Patch Instances;
            bool IsInWork = false;
        };

        // What an entity's instances are made from, and what is back so far.
        struct Scattered
        {
            AssetHandle Terrain = AssetHandle::Null();
            uint32_t Version = 0;
            uint32_t RulesVersion = 0;
            glm::vec3 Origin{ 0.0f };

            // Raised with every new start, so that what an earlier one sends back is told apart and dropped.
            uint64_t Start = 0;
            std::vector<ScatteredKind> Kinds;
            std::chrono::steady_clock::time_point StartedAt;

            // False until everything the start asked for is back and the component shows it. Until
            // then the component keeps what it showed before.
            bool IsShown = false;
            uint32_t JobsInWork = 0;

            // The rules that are scattered over the whole terrain, and one patch per tile.
            std::shared_ptr<const std::vector<ScatterRule>> EverywhereRules;
            std::vector<ScatterComponent::Patch> Tiles;
            uint32_t TilesMissing = 0;

            // The rules that are scattered near the viewer, how far the farthest of them is drawn, and
            // the squares there are, by their number in the grid of squares over the whole terrain.
            std::shared_ptr<const std::vector<ScatterRule>> NearRules;
            float NearDistance = 0.0f;
            float SquareSize = 0.0f;
            uint32_t SquaresPerSide = 0;
            uint32_t SquaresPerTileSide = 0;
            std::unordered_map<uint32_t, Square> Squares;

            // Copies of the tiles that squares are being made from, by the tile's number.
            std::unordered_map<uint32_t, std::shared_ptr<const TerrainTileCopy>> TileCopies;
        };

        // One tile or square that a worker finished.
        struct Finished
        {
            entt::entity Entity;
            uint64_t Start;
            bool IsSquare;
            uint32_t Number;
            std::vector<ScatterInstance> Instances;
        };

        void Restart(Scattered& scattered, entt::entity entity, const Terrain& terrain, const glm::vec3& origin);
        void UpdateSquares(Scene& scene, Scattered& scattered, entt::entity entity, const Terrain& terrain, const glm::vec3& viewer);
        void TakeFinished(Scene& scene);
        void Show(Scene& scene, Scattered& scattered, entt::entity entity);

    private:
        std::unordered_map<entt::entity, Scattered> m_Scattered;
        uint64_t m_Starts = 0;
        uint32_t m_JobsInWork = 0;

        std::mutex m_FinishedMutex;
        std::vector<Finished> m_Finished;

        // Made with the first job, so that a scene without scattered terrain has no thread for it.
        // Declared last: its jobs write to what stands above.
        std::unique_ptr<WorkerPool> m_Workers;
    };
}
