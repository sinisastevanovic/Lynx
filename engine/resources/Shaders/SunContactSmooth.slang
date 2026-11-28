// The second step of the sun's fine shadows, see SunContactPass: every pixel is mixed with the eight
// around it, as far as they are about as far from the camera.
//
// What SunContact.slang finds is all or nothing for a pixel. Over grass, whose blades are thinner
// than a pixel and lie elsewhere in every frame's jitter, that flickers. Mixed with its neighbours,
// the shadow among blades is a grey that holds still, and a blade's own shadow keeps its place to
// within a pixel. A neighbour much nearer or farther is another thing, a trunk in front of a far
// slope, and is left out: its shadow is not this pixel's.

import Textures;

struct SmoothConstants
{
    int2 size;

    // Where the texture table has the scene's depth and what SunContact.slang found, and the table
    // of writable pictures the result.
    uint depthTexture;
    uint foundTexture;
    uint outputTexture;
    uint padding;
};
[vk::push_constant] ConstantBuffer<SmoothConstants> constants;

// A neighbour counts in full while its distance from the camera is within this share of the
// pixel's, and not at all from twice that on: a blade and the ground a hand behind it are one
// thing here, a tree and the hill behind it are two.
static const float sameDistance = 0.02;

// A neighbour across a corner counts for less than one across a side.
static const float weightAcrossCorner = 0.5;

[shader("compute")]
[numthreads(8, 8, 1)]
void computeMain(uint3 thread : SV_DispatchThreadID)
{
    int2 pixel = int2(thread.xy);
    if (any(pixel >= constants.size))
        return;

    Texture2D depths = textures[constants.depthTexture];
    Texture2D found = textures[constants.foundTexture];

    // The depth is reversed, the near plane over the distance: 0 is the sky, which has no shadow.
    float depth = depths.Load(int3(pixel, 0)).r;
    float open = found.Load(int3(pixel, 0)).r;
    if (depth <= 0.0)
    {
        writableTextures[constants.outputTexture][pixel] = float4(open, 0.0, 0.0, 0.0);
        return;
    }

    float sum = open;
    float weights = 1.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            if (x == 0 && y == 0)
                continue;

            int2 there = clamp(pixel + int2(x, y), int2(0, 0), constants.size - 1);
            float depthThere = depths.Load(int3(there, 0)).r;

            // Depths are in the same ratio as distances, turned around.
            float apart = abs(depthThere - depth) / max(depth, depthThere);
            float weight = saturate(2.0 - apart / sameDistance) * (x != 0 && y != 0 ? weightAcrossCorner : 1.0);
            sum += found.Load(int3(there, 0)).r * weight;
            weights += weight;
        }
    }

    writableTextures[constants.outputTexture][pixel] = float4(sum / weights, 0.0, 0.0, 0.0);
}
