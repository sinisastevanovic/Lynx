#pragma once

#include "Frustum.h"
#include "RenderPass.h"
#include "Vulkan/GpuBuffer.h"

#include <glm/glm.hpp>

#include <span>

namespace Lynx
{
    class GraphicsContext;
    class Terrain;
    class UploadQueue;

    // A blade is a strip of this many quads with a triangle for its tip: the finer one close by, the
    // coarser one farther away. Have to match Grass.slang.
    constexpr uint32_t GrassNearBladeRows = 7;
    constexpr uint32_t GrassFarBladeRows = 3;

    // One tile of a terrain that a frame draws: where its first corner lies in the world, and its
    // place in the frame's list of terrains on the GPU.
    struct GrassGround
    {
        const Terrain* Asset = nullptr;
        uint32_t TileX = 0;
        uint32_t TileZ = 0;
        glm::vec3 Origin{ 0.0f };
        uint32_t TerrainIndex = 0;
    };

    // The view grass is drawn for.
    struct GrassView
    {
        Frustum Planes;
        glm::vec3 Position{ 0.0f };

        // How many units a pixel covers at a distance of one unit. Zero for a view without perspective.
        float PixelSize = 0.0f;
    };

    // Lays out, every frame, the grass the GPU then makes and draws (TerrainGrass, after "Procedural
    // Grass in Ghost of Tsushima", Wohllaib, GDC 2021).
    //
    // No blade is stored. The ground of a terrain with grass is a grid of square cells, and a cell
    // has as many blades as its grass is dense, numbered so that any first part of them is spread
    // evenly over it. This class picks the cells near the camera that are in view and says how many
    // of each one's blades are worth making: all of them close by, and fewer the farther away, where
    // a blade is drawn wider to cover the same ground. A compute shader makes those blades anew every
    // frame, each from its number, tests each against the view and writes those that are seen into a
    // list (GrassGrow.slang). Two draw calls draw the list, the near blades with a finer strip of
    // triangles than the far ones (GrassBlades.slang). See GrassPass.
    //
    // So grass costs no memory per blade beyond the list of one frame, nothing while it is out of
    // view, and a terrain can be covered with hundreds of blades a square unit.
    class GrassRenderer
    {
    public:
        GrassRenderer(GraphicsContext& context, UploadQueue& uploads);

        // grounds are the tiles the frame draws, and terrainAddress where the GPU has the frame's
        // list of them. Queues what the GPU needs for upload.
        GrassDraws Prepare(std::span<const GrassGround> grounds, uint64_t terrainAddress, const GrassView& view);

    private:
        GraphicsContext& m_Context;
        UploadQueue& m_Uploads;

        // The triangles of a blade as indices into its vertices, the finer strip then the coarser.
        // A vertex has no data of its own: the shader works its place out from its index.
        GpuBuffer m_Indices;

        // The kinds, cells and chunks of the frame and what else the shaders need, rewritten every frame.
        GpuBuffer m_Kinds;
        GpuBuffer m_Cells;
        GpuBuffer m_Chunks;
        GpuBuffer m_Frame;

        // The two draw commands, whose counts the compute shader raises, and the blades it writes.
        GpuBuffer m_Commands;
        GpuBuffer m_Blades;

        bool m_HasWarnedOfTooMany = false;
    };
}
