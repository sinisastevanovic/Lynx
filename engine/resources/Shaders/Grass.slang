// What the shaders of the grass share: GrassGrow.slang makes the blades of a frame, GrassBlades.slang
// draws them. See GrassRenderer for how a frame's grass comes about.
module Grass;

import Ground;

// A blade is a strip of this many quads with a triangle for its tip: the finer one close by, the
// coarser one from where a blade is only a few dozen pixels tall. Have to match GrassRenderer.h.
public static const uint nearBladeRows = 7;
public static const uint farBladeRows = 3;

// The grass of one terrain. Has to match GpuGrassKind in GrassRenderer.cpp.
public struct GrassKind
{
    // How tall and wide the usual blade is, how far grass is drawn, and the least a ground normal
    // points up where grass still grows.
    public float height;
    public float width;
    public float farthest;
    public float leastUp;
    public float4 layerShares;

    // The colour at a blade's foot. Its w is the stretch of the normal's height, above leastUp, over
    // which the grass thins out towards ground that is too steep.
    public float4 rootColour;
    public float4 tipColour;
};

// A square of ground whose blades a frame makes. Has to match GpuGrassCell in GrassRenderer.cpp.
public struct GrassCell
{
    // The corner with the smallest x and z, counted from the corner of its tile, and its length.
    public float2 origin;
    public float size;

    // Its tile in the list of terrains, and its grass in the list of kinds.
    public uint terrain;
    public uint kind;

    // How many blades stand on it where the grass is as dense as it gets. Blade number n of a cell
    // is the same blade in every frame.
    public uint bladeCount;
    public uint seed;
    public uint padding;
};

// 64 blades of a cell, the work of one group of threads. Has to match GpuGrassChunk in GrassRenderer.cpp.
public struct GrassChunk
{
    public uint cell;
    public uint firstBlade;
};

// One blade of a frame, as GrassGrow.slang hands it to GrassBlades.slang.
public struct GrassBlade
{
    public float3 root;
    public float height;
    public float width;

    // A byte each, from the lowest: the way it leans, as a share of a full turn about the upward
    // axis, how far it leans, how much it curves, and a number of its own, each from 0 to 255.
    public uint shape;

    // In the lowest byte how far its colour is off the usual, from 0 to 255, then its kind.
    public uint look;

    // The x and z of the way the ground faces under it, as two signed 16-bit numbers.
    public uint groundNormal;
};

// Has to match VkDrawIndexedIndirectCommand.
public struct GrassCommand
{
    public uint indexCount;
    public uint instanceCount;
    public uint firstIndex;
    public int vertexOffset;
    public uint firstInstance;
};

// The grass of a frame. Has to match GpuGrassFrame in GrassRenderer.cpp.
public struct GrassFrame
{
    // The planes around what the camera sees, pointing inwards: left, right, bottom, top, near, far.
    public float4 planes[6];

    public GrassKind* kinds;
    public GrassCell* cells;
    public GrassChunk* chunks;
    public TerrainData* terrains;

    // The blades of the frame: the near ones from the front, the far ones from the back, so that
    // both lists share the room. And the two draw commands that count them, near then far.
    public GrassBlade* blades;
    public GrassCommand* commands;
    public uint bladeCapacity;

    // How many units a pixel covers at a distance of one unit. Zero for a view without perspective.
    public float pixelSize;

    // A blade is never drawn thinner than this many pixels: it is widened, and as many fewer are
    // drawn, so that the ground stays as covered as it is close by.
    public float thinnestPixels;

    // A blade that is fewer pixels tall than this is drawn with the coarser strip.
    public float tallestFarPixels;
};

// Where the list of blades has a blade of a draw: instance is its number in the draw.
public GrassBlade bladeOf(GrassFrame* frame, uint instance, bool isFar)
{
    return isFar ? frame.blades[frame.bladeCapacity - 1 - instance] : frame.blades[instance];
}
