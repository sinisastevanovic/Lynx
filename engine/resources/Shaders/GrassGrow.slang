// Makes the blades of grass a frame draws, after "Procedural Grass in Ghost of Tsushima" (Wohllaib,
// GDC 2021). No blade is stored from frame to frame: a thread makes one from its number in its cell,
// the same blade every time, tests whether it is drawn, and appends it to the list of the frame.
//
// The CPU hands over the cells of ground near the camera that are in view, in chunks of 64 blades.
// The blades of a cell are numbered so that any first part of them is spread evenly over the cell.
// So fewer blades far away are simply the first ones: where a blade would be thinner than a pixel it is
// drawn a pixel wide instead, and only as many are drawn as cover the ground just the same.

import Scene;
import Textures;
import Ground;
import Grass;

struct GrowConstants
{
    GrassFrame* frame;
};
[vk::push_constant] ConstantBuffer<GrowConstants> constants;

// Blades stand together in tufts about this far apart, in units. The blades of a tuft are alike in
// height and colour and lean the same way. Without tufts a meadow is as even as a lawn.
static const float tuftSpacing = 0.7;

// And over this many units the grass is taller here and shorter there.
static const float patchSpacing = 9.0;

// The share of a place's blades that shrink towards nothing, the last ones to be drawn there. As the
// camera moves away, a blade then shrinks out of the picture and does not vanish from it.
static const float shrinkingShare = 0.3;

static const float twoPi = 6.283185307179586;

// A number that looks drawn by chance for a whole number, the same every time (PCG).
uint mixed(uint value)
{
    uint state = value * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// The same from 0 to under 1.
float unit(uint value)
{
    return float(value >> 8) / 16777216.0;
}

uint mixedPlace(int2 place)
{
    return mixed(uint(place.x) * 73856093u ^ mixed(uint(place.y)));
}

// Numbers from 0 to 1 on a grid, smoothly blended between its corners.
float smoothNumbers(float2 place)
{
    int2 corner = int2(floor(place));
    float2 within = frac(place);
    float2 eased = within * within * (3.0 - 2.0 * within);
    return lerp(
        lerp(unit(mixedPlace(corner)), unit(mixedPlace(corner + int2(1, 0))), eased.x),
        lerp(unit(mixedPlace(corner + int2(0, 1))), unit(mixedPlace(corner + int2(1, 1))), eased.x),
        eased.y);
}

// The tuft a place belongs to: the nearest of the points that lie one in every square of a grid.
struct Tuft
{
    uint number;

    // From the place to the middle of the tuft, in units.
    float2 toMiddle;
};

Tuft tuftAt(float2 place)
{
    float2 inGrid = place / tuftSpacing;
    int2 square = int2(floor(inGrid));

    Tuft tuft;
    tuft.number = 0;
    tuft.toMiddle = float2(0.0, 0.0);
    float nearest = 100.0;
    for (int z = -1; z <= 1; ++z)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int2 other = square + int2(x, z);
            uint number = mixedPlace(other);
            float2 middle = float2(other) + float2(unit(number), unit(mixed(number)));
            float2 away = middle - inGrid;
            float distanceSquared = dot(away, away);
            if (distanceSquared < nearest)
            {
                nearest = distanceSquared;
                tuft.number = number;
                tuft.toMiddle = away * tuftSpacing;
            }
        }
    }
    return tuft;
}

uint asByte(float share)
{
    return uint(saturate(share) * 255.0 + 0.5);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 group : SV_GroupID, uint3 inGroup : SV_GroupThreadID)
{
    GrassFrame* frame = constants.frame;
    GrassChunk chunk = frame.chunks[group.x];
    GrassCell cell = frame.cells[chunk.cell];
    uint number = chunk.firstBlade + inGroup.x;
    if (number >= cell.bladeCount)
        return;

    GrassKind kind = frame.kinds[cell.kind];
    TerrainData terrain = frame.terrains[cell.terrain];

    // Where the blade stands. Multiples of two numbers that have no fraction in common fill a square
    // evenly however many of them are taken (the R2 sequence), and the wrap of whole numbers is the
    // fraction, exact for any count.
    uint2 steps = uint2(number * 3242174889u + cell.seed, number * 2447445414u + mixed(cell.seed));
    float2 place = cell.origin + float2(steps >> 8) / 16777216.0 * cell.size;
    float3 root = terrain.origin + float3(place.x, heightAt(terrain, place, 0.0), place.y);

    float fromCamera = distance(root, scene.cameraPosition.xyz);
    if (fromCamera >= kind.farthest)
        return;

    // Never thinner than a pixel: wider instead, and as many fewer.
    float width = max(kind.width, frame.thinnestPixels * frame.pixelSize * fromCamera);
    float drawnHere = float(cell.bladeCount) * kind.width / width;
    if (float(number) >= drawnHere)
        return;
    float size = saturate((drawnHere - float(number)) / max(drawnHere * shrinkingShare, 1.0));

    // The tallest a blade gets, as a sphere about its middle.
    float tallest = kind.height * 1.7;
    float3 middle = root + float3(0.0, tallest * 0.5, 0.0);
    for (uint plane = 0; plane < 5; ++plane)
    {
        if (dot(frame.planes[plane].xyz, middle) + frame.planes[plane].w < -tallest)
            return;
    }

    // What ground it stands on. Each blade has a threshold of its own, and stands where the grass
    // grows better than that.
    uint own = mixed(number ^ mixed(cell.seed + 0x9E3779B9u));
    float grows = kind.layerShares.x;
    if (terrain.layerCount > 0)
    {
        float4 weights = textures[NonUniformResourceIndex(terrain.weightTexture)].SampleLevel(samplers[terrain.heightSampler], weightPlace(terrain, place), 0.0);
        float total = 0.0;
        grows = 0.0;
        for (uint layer = 0; layer < terrain.layerCount; ++layer)
        {
            total += weights[layer];
            grows += weights[layer] * kind.layerShares[layer];
        }
        grows = total > 0.0001 ? grows / total : kind.layerShares.x;
    }
    float threshold = unit(own);
    if (threshold >= grows)
        return;

    // The way the ground faces, from the heights to both sides.
    float reach = terrain.size / (terrain.resolution - 1.0);
    float west = heightAt(terrain, place - float2(reach, 0.0), 0.0);
    float east = heightAt(terrain, place + float2(reach, 0.0), 0.0);
    float south = heightAt(terrain, place - float2(0.0, reach), 0.0);
    float north = heightAt(terrain, place + float2(0.0, reach), 0.0);
    float3 ground = normalize(float3(west - east, 2.0 * reach, south - north));
    grows *= grassOnSlope(ground.y, kind.leastUp, kind.rootColour.w);
    if (threshold >= grows)
        return;

    // The blade itself: partly its own, partly its tuft's.
    Tuft tuft = tuftAt(root.xz);
    float tuftHeight = unit(tuft.number);
    float tuftTurn = unit(mixed(tuft.number + 1u)) * twoPi;
    float tuftColour = unit(mixed(tuft.number + 2u));

    float ownHeight = unit(mixed(own + 1u));
    float ownTurn = unit(mixed(own + 2u)) * twoPi;
    float ownLean = unit(mixed(own + 3u));
    float ownCurve = unit(mixed(own + 4u));
    float ownColour = unit(mixed(own + 5u));
    float ownNumber = unit(mixed(own + 6u));

    // It leans its own way, somewhat the way its tuft does, and away from the tuft's middle, more
    // the farther out it stands: a tuft opens like a fan.
    float2 outwards = -tuft.toMiddle / tuftSpacing;
    float2 leaning = float2(cos(ownTurn), sin(ownTurn)) + 0.6 * float2(cos(tuftTurn), sin(tuftTurn)) + 1.5 * outwards;
    float turn = atan2(leaning.y, leaning.x) / twoPi;
    float lean = saturate(0.15 + 0.5 * ownLean + 0.6 * length(outwards));

    float patch = smoothNumbers(root.xz / patchSpacing);
    float height = kind.height * lerp(0.55, 1.25, tuftHeight) * lerp(0.75, 1.2, ownHeight) * lerp(0.7, 1.15, patch);

    // It shrinks into the ground towards the distance grass is drawn to.
    float beforeTheEnd = saturate((kind.farthest - fromCamera) / (0.25 * kind.farthest));

    GrassBlade blade;
    blade.root = root;
    blade.height = height * beforeTheEnd * lerp(0.4, 1.0, size);
    blade.width = width * lerp(0.75, 1.25, ownNumber) * size;
    blade.shape = asByte(frac(turn + 1.0)) | (asByte(lean) << 8) | (asByte(ownCurve) << 16) | (asByte(ownNumber) << 24);
    blade.look = asByte(0.6 * tuftColour + 0.4 * ownColour) | (cell.kind << 8);
    int2 packedNormal = int2(round(clamp(ground.xz, -1.0, 1.0) * 32767.0));
    blade.groundNormal = (uint(packedNormal.x) & 0xFFFFu) | ((uint(packedNormal.y) & 0xFFFFu) << 16);

    // The CPU made room for every blade it handed over, so the two lists never meet.
    bool isFar = blade.height < frame.tallestFarPixels * frame.pixelSize * fromCamera;
    uint before;
    if (isFar)
    {
        InterlockedAdd(frame.commands[1].instanceCount, 1, before);
        frame.blades[frame.bladeCapacity - 1 - before] = blade;
    }
    else
    {
        InterlockedAdd(frame.commands[0].instanceCount, 1, before);
        frame.blades[before] = blade;
    }
}
