// The shadows that are too fine for the sun's shadow maps: for every pixel, whether something on
// screen stands between it and the sun within a short way. A blade of grass is far thinner than a
// texel of a shadow map, and never drawn into one.
//
// From the pixel's place a ray is walked towards the sun through the depth buffer, in a few steps,
// as Unreal Engine's contact shadows do it (CastScreenSpaceShadowRay). Where the depth buffer holds
// something a little nearer to the eye than the ray is there, the ray is taken to have hit it. It
// only knows what is on screen, and takes everything to be as thick as two steps are deep.
// The steps lie differently in every pixel and frame, and the frames average the grain away.

import Scene;
import Textures;

struct ContactConstants
{
    // From the screen back into the world, the inverse of scene.viewProjection.
    float4x4 fromScreen;
    int2 size;

    // Where the texture table has the scene's depth, and the table of writable pictures the result.
    uint depthTexture;
    uint outputTexture;

    // How far towards the sun something counts, in units, and in how many steps the way is walked.
    float reach;
    uint steps;

    // What is nearer to the pixel than this is not looked at: the surface the pixel itself is on.
    float nearest;
    float padding;
};
[vk::push_constant] ConstantBuffer<ContactConstants> constants;

// A ray shorter than this many pixels on screen finds nothing worth the walk.
static const float shortestRayInPixels = 3.0;

// A number from 0 to 1 that differs from pixel to pixel ("interleaved gradient noise", Jimenez 2014).
float noiseOfPixel(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float sunPast(int2 pixel)
{
    // The depth is reversed: 0 is the sky, and nearer is larger.
    float depth = textures[constants.depthTexture].Load(int3(pixel, 0)).r;
    if (depth <= 0.0)
        return 1.0;

    float2 size = float2(constants.size);
    float2 uv = (float2(pixel) + 0.5) / size;
    float4 unprojected = mul(constants.fromScreen, float4(uv * 2.0 - 1.0, depth, 1.0));
    float3 world = unprojected.xyz / unprojected.w;
    float3 toLight = normalize(-scene.lightDirection.xyz);

    float4 startClip = mul(scene.viewProjection, float4(world, 1.0));
    float4 endClip = mul(scene.viewProjection, float4(world + toLight * constants.reach, 1.0));
    if (startClip.w <= 0.0 || endClip.w <= 0.0)
        return 1.0;

    float3 start = startClip.xyz / startClip.w;
    float3 step = endClip.xyz / endClip.w - start;
    if (length(step.xy * size * 0.5) < shortestRayInPixels)
        return 1.0;

    // How much the depth changes over one step straight away from the eye, twice: what is hit is
    // taken to be that thick.
    float thickness = 2.0 * abs(start.z - start.z * startClip.w / (startClip.w + constants.reach)) / float(constants.steps);

    // The depth buffer holds one depth a pixel, and the ray passes anywhere through a pixel. On the
    // surface the pixel itself lies on, the two differ by up to half of what the depth changes by
    // from one pixel to the next, each way: a ray that runs along its own surface would find that
    // surface in its way in every other pixel, as grain over everything the sun grazes. So what is
    // nearer than the ray by less than that counts as the surface itself. The smaller of the changes
    // to the two sides is taken, so that an edge next to the pixel does not count as a slope.
    float left = textures[constants.depthTexture].Load(int3(pixel - int2(1, 0), 0)).r;
    float right = textures[constants.depthTexture].Load(int3(pixel + int2(1, 0), 0)).r;
    float up = textures[constants.depthTexture].Load(int3(pixel - int2(0, 1), 0)).r;
    float down = textures[constants.depthTexture].Load(int3(pixel + int2(0, 1), 0)).r;
    float ownSurface = min(abs(left - depth), abs(right - depth)) + min(abs(up - depth), abs(down - depth));

    float first = saturate(constants.nearest / constants.reach);
    float shift = noiseOfPixel(float2(pixel) + scene.noiseShift);
    for (uint index = 0; index < constants.steps; ++index)
    {
        float along = lerp(first, 1.0, (float(index) + shift) / float(constants.steps));
        float3 place = start + step * along;
        float2 placeUv = place.xy * 0.5 + 0.5;
        if (any(placeUv < 0.0) || any(placeUv >= 1.0))
            break;

        int2 there = int2(placeUv * size);
        if (all(there == pixel))
            continue;

        float nearer = textures[constants.depthTexture].Load(int3(there, 0)).r - place.z;
        if (nearer > ownSurface && nearer < thickness + ownSurface)
            return 0.0;
    }
    return 1.0;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void computeMain(uint3 thread : SV_DispatchThreadID)
{
    int2 pixel = int2(thread.xy);
    if (any(pixel >= constants.size))
        return;

    float open = sunPast(pixel);
    writableTextures[constants.outputTexture][pixel] = float4(open, 0.0, 0.0, 0.0);
}
