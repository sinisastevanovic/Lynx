// What a shader knows of a terrain's ground: one tile of it, and how to read its heights and the
// weights of its layers. Terrain.slang draws the ground with it, and the grass grows on it.
module Ground;

import Textures;

// Around a tile's heights and weights lies this many rows of its neighbours', so that what is read
// between two places comes out the same on either side of an edge between tiles.
// Has to match TerrainTileBorder in Terrain.h.
public static const float tileBorder = 1.0;

// One tile of a terrain: a square of ground with pictures of its own. Has to match GpuTerrain in
// TerrainRenderer.cpp.
public struct TerrainData
{
    public float3 origin;
    public float size;
    public float lowest;
    public float heightRange;
    public uint heightTexture;
    public uint heightSampler;

    // The heights a side of the tile, without the border of its picture.
    public float resolution;

    // How far from the camera the smallest patches are drawn. Each larger level reaches twice as far.
    public float finestRange;

    // The ground: where the texture table has the picture of weights, how many layers it is mixed
    // from, and per layer its entry of the material table and how often its textures repeat per unit.
    public uint weightTexture;
    public uint layerCount;
    public uint4 layerMaterials;
    public float4 layerTilesPerUnit;

    // How many texels a side the pictures of heights and of weights have, borders included.
    public float heightTexels;
    public float weightTexels;

    // The grass that grows on it, so that the ground under it is drawn in its colour: the least a
    // ground normal points up where it still grows, and the stretch above that over which it thins
    // out. Then its colour at a blade's foot, with the distance it is drawn to in w, zero for no
    // grass, its colour at the tip, and how well it grows on each layer.
    public float grassLeastUp;
    public float grassThinsOver;
    public float4 grassRoot;
    public float4 grassTip;
    public float4 grassLayerShares;
};

// How well grass grows on ground that faces a way, from 0 to 1: not where it is too steep.
public float grassOnSlope(float up, float leastUp, float thinsOver)
{
    return saturate((up - leastUp) / max(thinsOver, 0.0001));
}

// The height of the terrain at a place counted from its corner, read from the given size of the heights.
public float heightAt(TerrainData terrain, float2 place, float size)
{
    // The first and the last height lie on the tile's edges, in the middles of the texels that
    // follow the border and come before it.
    float2 uv = ((place / terrain.size) * (terrain.resolution - 1.0) + tileBorder + 0.5) / terrain.heightTexels;
    float stored = textures[NonUniformResourceIndex(terrain.heightTexture)].SampleLevel(samplers[terrain.heightSampler], uv, size).r;
    return terrain.lowest + stored * terrain.heightRange;
}

// Where the picture of weights has a place counted from the tile's corner, in texture coordinates.
// The weights lie between the tile's edges, a texel for each stretch of ground, after the border.
public float2 weightPlace(TerrainData terrain, float2 place)
{
    return ((place / terrain.size) * (terrain.weightTexels - 2.0 * tileBorder) + tileBorder) / terrain.weightTexels;
}
