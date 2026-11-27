#include "GrassRenderer.h"

#include "GraphicsContext.h"
#include "Vulkan/UploadQueue.h"
#include "Lynx/Asset/Terrain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace Lynx
{
    namespace
    {
        // Cells are about this long a side, in units: a patch of the terrain halved until it is.
        // Smaller cells follow the view and the distance more closely and are more to walk through.
        constexpr float WantedCellSize = 8.0f;

        // Has to match the numthreads of GrassGrow.slang: a group of threads makes this many blades.
        constexpr uint32_t BladesPerChunk = 64;

        // A blade is never drawn thinner than this many pixels: it is widened and as many fewer are
        // drawn. Thinner blades are lost between the pixels and flicker.
        constexpr float ThinnestPixels = 1.0f;

        // A blade that is fewer pixels tall than this is drawn with the coarser strip of triangles.
        constexpr float TallestFarPixels = 40.0f;

        // The tallest a blade gets, as a multiple of its grass's height. Has to hold what
        // GrassGrow.slang makes of a height.
        constexpr float TallestBlade = 1.7f;

        // The most blades a frame makes. At 32 bytes each the list is then 128 MB.
        constexpr uint32_t MostChunks = 4'000'000 / BladesPerChunk;

        // A blade's kind is a byte of it, see GrassBlade in Grass.slang.
        constexpr size_t MostKinds = 256;

        // Has to match GrassKind in Grass.slang.
        struct GpuGrassKind
        {
            float Height;
            float Width;
            float Farthest;
            float LeastUp;
            glm::vec4 LayerShares;

            // In w the stretch above LeastUp over which the grass thins out.
            glm::vec4 RootColour;
            glm::vec4 TipColour;
        };

        // Has to match GrassCell in Grass.slang.
        struct GpuGrassCell
        {
            glm::vec2 Origin;
            float Size;
            uint32_t Terrain;
            uint32_t Kind;
            uint32_t BladeCount;
            uint32_t Seed;
            uint32_t Padding;
        };

        // Has to match GrassChunk in Grass.slang.
        struct GpuGrassChunk
        {
            uint32_t Cell;
            uint32_t FirstBlade;
        };

        // Has to match GrassBlade in Grass.slang, which alone reads and writes it.
        constexpr uint64_t BladeSize = 32;

        // Has to match GrassFrame in Grass.slang.
        struct GpuGrassFrame
        {
            std::array<glm::vec4, 6> Planes;
            uint64_t Kinds;
            uint64_t Cells;
            uint64_t Chunks;
            uint64_t Terrains;
            uint64_t Blades;
            uint64_t Commands;
            uint32_t BladeCapacity;
            float PixelSize;
            float ThinnestPixels;
            float TallestFarPixels;
        };

        uint32_t IndicesOf(uint32_t rows)
        {
            return (rows - 1) * 6 + 3;
        }

        void AppendBlade(std::vector<uint16_t>& indices, uint32_t rows)
        {
            // Two vertices a row, the left edge then the right, and one last for the tip.
            for (uint32_t row = 0; row + 1 < rows; ++row)
            {
                const uint16_t left = static_cast<uint16_t>(row * 2);
                indices.insert(indices.end(), { left, static_cast<uint16_t>(left + 1), static_cast<uint16_t>(left + 2),
                    static_cast<uint16_t>(left + 1), static_cast<uint16_t>(left + 3), static_cast<uint16_t>(left + 2) });
            }
            const uint16_t last = static_cast<uint16_t>((rows - 1) * 2);
            indices.insert(indices.end(), { last, static_cast<uint16_t>(last + 1), static_cast<uint16_t>(last + 2) });
        }

        // A number that looks drawn by chance for a cell, the same every time.
        uint32_t SeedOf(uint32_t tileX, uint32_t tileZ, uint32_t x, uint32_t z)
        {
            uint32_t seed = (tileX * 73856093u) ^ (tileZ * 19349663u) ^ (x * 83492791u) ^ (z * 2654435761u);
            seed ^= seed >> 16;
            seed *= 0x7feb352du;
            seed ^= seed >> 15;
            return seed;
        }

        template<typename Entry>
        void UploadList(GraphicsContext& context, UploadQueue& uploads, GpuBuffer& buffer, std::span<const Entry> entries, const char* name)
        {
            if (buffer.Size() < entries.size_bytes())
            {
                // Half as much again as needed, so a list that grows a little each frame does not reallocate each frame.
                GpuBufferDesc desc;
                desc.Size = entries.size_bytes() + entries.size_bytes() / 2;
                desc.Usage = vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst;
                desc.Name = name;
                buffer = GpuBuffer(context, desc);
            }
            uploads.Upload(buffer.Handle(), 0, std::as_bytes(entries));
        }
    }

    GrassRenderer::GrassRenderer(GraphicsContext& context, UploadQueue& uploads)
        : m_Context(context), m_Uploads(uploads)
    {
        std::vector<uint16_t> indices;
        AppendBlade(indices, GrassNearBladeRows);
        AppendBlade(indices, GrassFarBladeRows);

        GpuBufferDesc indexDesc;
        indexDesc.Size = indices.size() * sizeof(uint16_t);
        indexDesc.Usage = vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst;
        indexDesc.Name = "GrassBladeIndices";
        m_Indices = GpuBuffer(context, indexDesc);
        uploads.Upload(m_Indices.Handle(), 0, std::as_bytes(std::span<const uint16_t>(indices)));

        GpuBufferDesc commandDesc;
        commandDesc.Size = 2 * sizeof(vk::DrawIndexedIndirectCommand);
        commandDesc.Usage = vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst;
        commandDesc.Name = "GrassDrawCommands";
        m_Commands = GpuBuffer(context, commandDesc);

        GpuBufferDesc frameDesc;
        frameDesc.Size = sizeof(GpuGrassFrame);
        frameDesc.Usage = vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst;
        frameDesc.Name = "GrassFrame";
        m_Frame = GpuBuffer(context, frameDesc);
    }

    GrassDraws GrassRenderer::Prepare(std::span<const GrassGround> grounds, uint64_t terrainAddress, const GrassView& view)
    {
        std::vector<GpuGrassKind> kinds;
        std::vector<GpuGrassCell> cells;
        std::vector<GpuGrassChunk> chunks;

        // The tiles of a terrain follow each other, and share its grass.
        const Terrain* kindOf = nullptr;
        for (const GrassGround& ground : grounds)
        {
            const Terrain& asset = *ground.Asset;
            const TerrainGrass& grass = asset.GetGrass();
            if (!grass.Grows())
                continue;

            if (kindOf != &asset)
            {
                if (kinds.size() == MostKinds)
                    break;

                const float steepest = glm::radians(std::clamp(grass.SteepestSlope, 0.0f, 90.0f));
                GpuGrassKind& kind = kinds.emplace_back();
                kind.Height = grass.Height;
                kind.Width = grass.Width;
                kind.Farthest = grass.FarthestDistance;
                kind.LeastUp = std::cos(steepest);
                kind.LayerShares = glm::vec4(grass.LayerShares[0], grass.LayerShares[1], grass.LayerShares[2], grass.LayerShares[3]);
                kind.RootColour = glm::vec4(grass.RootColour, std::cos(steepest * 0.8f) - std::cos(steepest));
                kind.TipColour = glm::vec4(grass.TipColour, 0.0f);
                kindOf = &asset;
            }
            const uint32_t kindIndex = static_cast<uint32_t>(kinds.size() - 1);

            // A cell is a patch of the terrain, halved until it is about as small as wanted.
            const uint32_t patchesPerSide = asset.GetPatchesPerSide(0);
            const float patchSize = asset.GetTileSize() / static_cast<float>(patchesPerSide);
            const uint32_t halvings = static_cast<uint32_t>(std::clamp(std::lround(std::log2(patchSize / WantedCellSize)), 0l, 8l));
            const uint32_t cellsPerSide = patchesPerSide << halvings;
            const float cellSize = patchSize / static_cast<float>(1u << halvings);
            const uint32_t bladesPerCell = static_cast<uint32_t>(std::min(grass.Density * cellSize * cellSize, 4'000'000.0f));
            if (bladesPerCell == 0)
                continue;

            // The cells of the tile that reach within the distance grass is drawn to, each way.
            const float farthest = grass.FarthestDistance;
            const float tallest = grass.Height * TallestBlade;
            const glm::vec3 inTile = view.Position - ground.Origin;
            const auto firstAndLast = [&](float place) -> std::pair<int32_t, int32_t>
            {
                const int32_t first = static_cast<int32_t>(std::floor((place - farthest) / cellSize));
                const int32_t last = static_cast<int32_t>(std::floor((place + farthest) / cellSize));
                return { std::max(first, 0), std::min(last, static_cast<int32_t>(cellsPerSide) - 1) };
            };
            const auto [firstX, lastX] = firstAndLast(inTile.x);
            const auto [firstZ, lastZ] = firstAndLast(inTile.z);

            for (int32_t z = firstZ; z <= lastZ; ++z)
            {
                for (int32_t x = firstX; x <= lastX; ++x)
                {
                    // The heights of the patch the cell is part of hold those of the cell. A blade
                    // can lean out of its cell by its length.
                    const Terrain::HeightRange heights = asset.GetHeightsOfPatch(ground.TileX, ground.TileZ, 0, static_cast<uint32_t>(x) >> halvings, static_cast<uint32_t>(z) >> halvings);
                    const glm::vec3 corner = ground.Origin + glm::vec3(static_cast<float>(x) * cellSize, 0.0f, static_cast<float>(z) * cellSize);
                    const AABB roots(corner + glm::vec3(0.0f, heights.Lowest, 0.0f), corner + glm::vec3(cellSize, heights.Highest, cellSize));
                    const AABB blades(roots.Min - glm::vec3(tallest), roots.Max + glm::vec3(tallest));

                    const float nearest = glm::distance(glm::clamp(view.Position, roots.Min, roots.Max), view.Position);
                    if (nearest >= farthest || !view.Planes.IsOnFrustum(blades))
                        continue;

                    // The blades worth making: those the nearest place of the cell draws. GrassGrow.slang
                    // decides the same way for every blade, from where the blade stands.
                    const float width = std::max(grass.Width, ThinnestPixels * view.PixelSize * nearest);
                    const uint32_t drawn = std::min(static_cast<uint32_t>(std::ceil(static_cast<float>(bladesPerCell) * grass.Width / width)), bladesPerCell);

                    const uint32_t cellIndex = static_cast<uint32_t>(cells.size());
                    cells.push_back({ glm::vec2(static_cast<float>(x), static_cast<float>(z)) * cellSize, cellSize, ground.TerrainIndex, kindIndex, bladesPerCell,
                        SeedOf(ground.TileX, ground.TileZ, static_cast<uint32_t>(x), static_cast<uint32_t>(z)), 0 });
                    for (uint32_t first = 0; first < drawn; first += BladesPerChunk)
                        chunks.push_back({ cellIndex, first });
                }
            }
        }

        GrassDraws draws;
        if (chunks.empty())
            return draws;

        if (chunks.size() > MostChunks)
        {
            if (!m_HasWarnedOfTooMany)
                LX_CORE_WARN("The grass in view is {0} blades, more than the {1} a frame makes. Some of it is left out: lower its density or its distance.",
                    chunks.size() * BladesPerChunk, MostChunks * BladesPerChunk);
            m_HasWarnedOfTooMany = true;
            chunks.resize(MostChunks);
        }

        const uint32_t capacity = static_cast<uint32_t>(chunks.size()) * BladesPerChunk;
        if (m_Blades.Size() < capacity * BladeSize)
        {
            GpuBufferDesc desc;
            desc.Size = capacity * BladeSize + capacity * BladeSize / 4;
            desc.Usage = vk::BufferUsageFlagBits::eStorageBuffer;
            desc.Name = "GrassBlades";
            m_Blades = GpuBuffer(m_Context, desc);
        }

        UploadList<GpuGrassKind>(m_Context, m_Uploads, m_Kinds, kinds, "GrassKinds");
        UploadList<GpuGrassCell>(m_Context, m_Uploads, m_Cells, cells, "GrassCells");
        UploadList<GpuGrassChunk>(m_Context, m_Uploads, m_Chunks, chunks, "GrassChunks");

        // Both commands start out drawing nothing. The far blades' indices follow the near ones'.
        const uint32_t nearIndices = IndicesOf(GrassNearBladeRows);
        const std::array<vk::DrawIndexedIndirectCommand, 2> commands = {
            vk::DrawIndexedIndirectCommand(nearIndices, 0, 0, 0, 0),
            vk::DrawIndexedIndirectCommand(IndicesOf(GrassFarBladeRows), 0, nearIndices, 0, 0),
        };
        m_Uploads.Upload(m_Commands.Handle(), 0, std::as_bytes(std::span<const vk::DrawIndexedIndirectCommand>(commands)));

        GpuGrassFrame frame{};
        frame.Planes = view.Planes.Planes;
        frame.Kinds = m_Kinds.Address();
        frame.Cells = m_Cells.Address();
        frame.Chunks = m_Chunks.Address();
        frame.Terrains = terrainAddress;
        frame.Blades = m_Blades.Address();
        frame.Commands = m_Commands.Address();
        frame.BladeCapacity = capacity;
        frame.PixelSize = view.PixelSize;
        frame.ThinnestPixels = ThinnestPixels;
        frame.TallestFarPixels = TallestFarPixels;
        m_Uploads.Upload(m_Frame.Handle(), 0, std::as_bytes(std::span<const GpuGrassFrame>(&frame, 1)));

        draws.FrameAddress = m_Frame.Address();
        draws.ChunkCount = static_cast<uint32_t>(chunks.size());
        draws.Commands = &m_Commands;
        draws.Indices = &m_Indices;
        draws.BladesMade = capacity;
        return draws;
    }
}
