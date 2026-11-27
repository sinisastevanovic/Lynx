// Decides which mesh instances a frame draws, and how finely: every instance of the scene is tested
// against the camera's view and the sun's, and those that are seen are added to the draw command of
// their batch and of the level of detail that suits their distance.
//
// The CPU has laid the frame out: one draw command per batch, level and view that draws nothing yet.
// This shader runs twice for a phase. First it counts: an instance that is seen raises the count of its
// command by one. CullRuns.slang then gives every command a run in the list of drawn instances, as long
// as its count. Then this shader runs again, decides the same, and an instance that is seen takes the
// next free place in the run of its command. Many instances do that at the same time, so counts and
// places are raised atomically, which hands every instance a place of its own. The order of the
// instances within a run therefore differs from frame to frame.
//
// A scene with few instances is culled in one step instead: the CPU has given every command a run that
// could hold its whole batch, and an instance that is seen is counted and written at once.
//
// For the camera this runs twice per frame, so that what lies behind other things is not drawn
// (after "GPU-Driven Rendering Pipelines", Haar and Aaltonen, SIGGRAPH 2015):
//   Early: draws what the camera saw in the last frame and still has in view. Nearly everything that
//     is seen in this frame is among it. The depth of that becomes the depth pyramid.
//   Late: tests every instance against the pyramid. What is not hidden and was not drawn early is drawn
//     now, and what was seen is remembered for the next frame.
// Nothing that is visible is ever left out this way: the early phase may draw too much, the late phase
// draws whatever is missing.

import Scene;
import Mesh;
import Textures;

// A kind of scattered instance: where the list of scatter batches has its submeshes.
// Has to match GpuScatterKind in GpuScene.cpp.
struct ScatterKind
{
    uint firstBatch;
    uint batchCount;

    // The farthest from the camera an instance of the kind is drawn. Zero for however far.
    float farthestDistance;
    uint padding;
};

// One submesh of a kind of scattered instance: the batch its instances are drawn with, and the place
// in the instance buffer that holds what they share. Has to match GpuScene::ScatterBatch.
struct ScatterBatch
{
    uint batch;
    uint sharedPlace;
};

static const uint noScatterKind = 4095;

// A piece of a cell of scattered instances, which one group of threads tests: where its instances
// stand in the list of all of them, how many they are, and which views can see the cell, the camera
// in the lowest bit and the cascades of the sun's shadow above it. The CPU leaves out the cells that
// no view sees. Has to match GpuScene::ScatterChunk.
struct ScatterChunk
{
    uint first;
    uint count;
    uint views;
    uint padding;
};

// Every view there is, for an instance that the CPU has not looked at.
static const uint allViews = 0xFFFFFFFF;

// The planes around what a view sees, pointing inwards: the normal in xyz, the distance in w.
// Has to match CullView in GpuScene.cpp.
struct View
{
    float4 planes[6];
};

// What culling knows of the frame. Has to match CullFrame in GpuScene.cpp.
struct CullFrame
{
    View camera;

    // What the sun sees of each cascade of its shadow.
    View sun[shadowCascadeCount];

    // Takes a position in the world to the camera's space, where the camera looks along -z.
    float4x4 view;

    // How much the camera's projection scales x and y, and the distance of its near plane.
    float projectionX;
    float projectionY;
    float nearPlane;

    // Only a perspective is tested against the depth pyramid, and only a perspective picks levels of detail.
    uint isPerspective;

    // A level is fine enough for an instance at a distance of at least its error times this.
    float lodScale;

    // The level every instance is drawn in. Negative for the level its distance picks.
    int forcedLevel;

    // How many levels coarser the sun's view draws.
    uint shadowBias;

    // What is smaller than this many texels of a cascade's map casts no shadow into it.
    float smallestCasterInTexels;

    // The world as the sun sees it, turned but not moved, and per cascade the square of ground its map
    // covers in that view: the middle in xy, half its width in z, and in w the size of one of its texels.
    float4x4 sunView;
    float4 cascades[shadowCascadeCount];

    // The scattered instances, see GpuScene: the instances, their kinds, the submeshes of the kinds,
    // and per instance one bit per submesh that says whether the camera saw it in the last frame.
    ScatterInstance* scatterInstances;
    ScatterKind* scatterKinds;
    ScatterBatch* scatterBatches;
    uint* scatterVisibility;
    ScatterChunk* scatterChunks;
    uint scatterChunkCount;
    uint padding;
};

// Where the list of levels has those of a batch. No levels for a batch that is not drawn from here.
// Has to match BatchLods in GpuScene.cpp.
struct BatchLods
{
    uint first;
    uint count;

    // For foliage: the size of a leaf, in the units a level's error is in. Zero for everything else.
    float leafSize;
    uint padding;
};

// One level of detail of a batch: how far its surface is from the original's at most, in the mesh's
// units, and the draw commands its instances are counted into, the camera's for the two phases and the
// sun's. The levels of a batch get coarser one by one. Has to match LodCommands in GpuScene.cpp.
struct LodCommands
{
    float error;
    uint camera;
    uint cameraLate;
    uint sun[shadowCascadeCount];
    uint padding;
};

// What a draw call reads from a buffer, as Vulkan defines it (VkDrawIndexedIndirectCommand).
struct DrawCommand
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
};

static const uint noBatch = 0xFFFFFFFF;
static const uint noCommand = 0xFFFFFFFF;

// Has to match CullPhase in RenderPass.h.
static const uint phaseEarly = 0;
static const uint phaseLate = 1;

// Has to match CullStep in RenderPass.h. The step in between is CullRuns.slang.
static const uint stepCount = 0;
static const uint stepWrite = 2;
static const uint stepCountAndWrite = 3;

struct CullConstants
{
    MeshInstance* instances;
    MeshTransform* transforms;
    uint2* visibleInstances;
    DrawCommand* commands;
    BatchLods* batches;
    LodCommands* lods;
    CullFrame* frame;

    // Per place, whether the camera saw its instance in the last frame.
    uint* visibility;

    // Per draw command, how many instances are written into its run so far.
    uint* cursors;

    // How many places the instance buffer has. Some of them may be empty. The threads after them cull
    // the scattered instances, one each.
    uint placeCount;
    uint phase;
    uint step;

    // The depth pyramid: where the texture table has it, how many sizes it has and its largest size
    // in pixels. No sizes means there is no pyramid, and nothing counts as hidden.
    uint pyramidTexture;
    uint pyramidMipCount;
    uint padding;
    int2 pyramidSize;
};
[vk::push_constant] ConstantBuffer<CullConstants> constants;

// False only if the sphere lies wholly behind one of the planes.
bool isSeen(View view, float3 centre, float radius)
{
    for (uint plane = 0; plane < 6; ++plane)
    {
        if (dot(view.planes[plane].xyz, centre) + view.planes[plane].w < -radius)
            return false;
    }
    return true;
}

// The rectangle a sphere covers on screen, as texture coordinates: the smallest corner in xy, the
// largest in zw. The sphere is given in the camera's space with z as the distance in front of the camera,
// and has to lie wholly in front of the near plane.
// From "2D Polyhedral Bounds of a Clipped, Perspective-Projected 3D Sphere" (Mara and McGuire, 2013).
float4 screenBounds(float3 centre, float radius, float projectionX, float projectionY)
{
    float3 scaled = centre * radius;
    float distanceSquared = centre.z * centre.z - radius * radius;

    float lengthX = sqrt(centre.x * centre.x + distanceSquared);
    float minX = (lengthX * centre.x - scaled.z) / (lengthX * centre.z + scaled.x);
    float maxX = (lengthX * centre.x + scaled.z) / (lengthX * centre.z - scaled.x);

    float lengthY = sqrt(centre.y * centre.y + distanceSquared);
    float minY = (lengthY * centre.y - scaled.z) / (lengthY * centre.z + scaled.y);
    float maxY = (lengthY * centre.y + scaled.z) / (lengthY * centre.z - scaled.y);

    // Up in the camera's space is the top of the screen, where the texture coordinate is 0.
    return float4(minX * projectionX, -maxY * projectionY, maxX * projectionX, -minY * projectionY) * 0.5 + 0.5;
}

// True if everything the early phase drew in front of the sphere covers it completely.
bool isHidden(float3 centre, float radius)
{
    if (constants.pyramidMipCount == 0 || constants.frame.isPerspective == 0)
        return false;

    float3 inView = mul(constants.frame.view, float4(centre, 1.0)).xyz;
    inView.z = -inView.z;

    // A sphere that reaches the near plane has no rectangle on screen. It is close enough to be seen.
    float nearPlane = constants.frame.nearPlane;
    if (inView.z - radius <= nearPlane)
        return false;

    float4 bounds = saturate(screenBounds(inView, radius, constants.frame.projectionX, constants.frame.projectionY));

    // The size of the pyramid in which the rectangle is at most one pixel wide and high. There it
    // touches at most two pixels in each direction, so the four at its corners cover it.
    float2 sizeInPixels = (bounds.zw - bounds.xy) * float2(constants.pyramidSize);
    int level = clamp(int(ceil(log2(max(max(sizeInPixels.x, sizeInPixels.y), 1.0)))), 0, int(constants.pyramidMipCount) - 1);

    int2 levelSize = max(constants.pyramidSize >> level, int2(1, 1));
    int2 first = clamp(int2(bounds.xy * float2(levelSize)), int2(0, 0), levelSize - 1);
    int2 last = clamp(int2(bounds.zw * float2(levelSize)), int2(0, 0), levelSize - 1);

    Texture2D pyramid = textures[constants.pyramidTexture];
    float farthest = min(
        min(pyramid.Load(int3(first.x, first.y, level)).r, pyramid.Load(int3(last.x, first.y, level)).r),
        min(pyramid.Load(int3(first.x, last.y, level)).r, pyramid.Load(int3(last.x, last.y, level)).r));

    // Depth is reversed: the near plane is 1 and larger means nearer. The sphere is hidden if the
    // farthest thing drawn over its rectangle is still nearer than the sphere's nearest point.
    float nearestOfSphere = nearPlane / (inView.z - radius);
    return farthest > nearestOfSphere;
}

// Levels are counted in sixteenths here, so that foliage can be drawn between two levels.
static const uint levelSteps = 16;

// The coarsest level of a batch whose error cannot be seen from a distance: it stays under the pixels
// allowed. In sixteenths of a level. A mesh is drawn in whole levels. Foliage is drawn in the whole level
// below the one returned, and its leaves grow and shrink by what is left over, see leafPosition in Mesh.slang.
uint levelAtDistance(BatchLods batchLods, float distance, float scale)
{
    uint coarsest = batchLods.count - 1;
    if (constants.frame.forcedLevel >= 0)
        return min(uint(constants.frame.forcedLevel), coarsest) * levelSteps;
    if (constants.frame.isPerspective == 0)
        return 0;

    // Foliage: level k has leaves larger by the square root of 2^k, and is fine while those are small
    // enough on screen. So the level grows by two every time the distance doubles.
    if (batchLods.leafSize > 0.0)
    {
        float firstCoarserAt = max(batchLods.leafSize * scale * constants.frame.lodScale, 0.000001);
        float level = 2.0 * log2(distance / firstCoarserAt);
        return uint(clamp(level, 0.0, float(coarsest)) * float(levelSteps));
    }

    uint level = 0;
    while (level < coarsest && constants.lods[batchLods.first + level + 1].error * scale * constants.frame.lodScale <= distance)
        ++level;
    return level * levelSteps;
}

// How many texels of a shadow map an error may be large: a shadow cannot show more than its map holds.
static const float shadowErrorInTexels = 1.0;

// The level an instance is drawn in for one cascade of the sun's shadow. It is at least as coarse as the
// level the camera sees it in, by the shadow bias, and coarser if the cascade's map could not show the
// difference: an error smaller than a texel of the map is lost in it. So a far cascade, whose texels are
// large, draws coarse levels of everything, however near the camera it stands.
uint shadowLevel(BatchLods batchLods, uint cascade, float distanceToCamera, float scale)
{
    // The distance at which an error as large as the texels allowed would be as large as the pixels allowed.
    float asIfAt = constants.frame.cascades[cascade].w * shadowErrorInTexels * constants.frame.lodScale;
    uint level = levelAtDistance(batchLods, max(distanceToCamera, asIfAt), scale);
    return min(level + constants.frame.shadowBias * levelSteps, (batchLods.count - 1) * levelSteps);
}

// True if a cascade does not need the shadow of an instance, because the cascade before it shows all of
// it. A place takes its shadow from the first cascade whose map it lies in. A shadow falls along the
// sun's direction, so everything it falls on lies, as the sun sees it, where its caster lies. If that is
// well inside the square the cascade before covers, inside the part that is not mixed with this one,
// then nothing that looks into this cascade's map can be in that shadow.
bool isCoveredByNearerCascade(uint cascade, float3 centre, float radius)
{
    if (cascade == 0)
        return false;

    float4 nearer = constants.frame.cascades[cascade - 1];

    // A few texels are left for the softening of the shadow's edge and for looking it up off the surface.
    float unmixed = nearer.z * (1.0 - shadowCascadeBlend) - 4.0 * nearer.w;
    float2 fromMiddle = abs(mul(constants.frame.sunView, float4(centre, 1.0)).xy - nearer.xy);
    return max(fromMiddle.x, fromMiddle.y) + radius <= unmixed;
}

// Adds an instance to a draw command. What it is entered as is two numbers, see meshInstance in
// Mesh.slang: where the instance is found, and above the lowest byte of the second what a scattered
// instance needs besides. The level it is drawn in goes into that byte, where the vertex shaders find it.
void draw(uint command, uint2 entry, uint level)
{
    if (constants.step == stepCount)
    {
        InterlockedAdd(constants.commands[command].instanceCount, 1);
        return;
    }

    // The run could hold the whole batch, so the count is the place.
    if (constants.step == stepCountAndWrite)
    {
        uint countBefore;
        InterlockedAdd(constants.commands[command].instanceCount, 1, countBefore);
        constants.visibleInstances[constants.commands[command].firstInstance + countBefore] = uint2(entry.x, entry.y | level);
        return;
    }

    // The run is as long as the count. Both steps decide alike, so the check never fails, and is there
    // so that a fault could not write into the run of another command.
    uint writtenBefore;
    InterlockedAdd(constants.cursors[command], 1, writtenBefore);
    if (writtenBefore < constants.commands[command].instanceCount)
        constants.visibleInstances[constants.commands[command].firstInstance + writtenBefore] = uint2(entry.x, entry.y | level);
}

// Decides for one submesh of one instance, given the sphere around it in the world and how much larger
// than its mesh it is, into which views it is drawn, and adds it to their draw commands.
// margin is how far the wind may take it out of its sphere: it counts for whether the instance is
// seen, and not for how large it is, or everything that sways would be drawn in a finer level.
// views says which views can see it at all, see ScatterChunk: the others are not tested.
// Returns whether the camera sees it, which the late phase finds out. The early phase hands back what
// it was told about the last frame, and so does a call that leaves the camera out.
bool cull(uint batch, float3 centre, float radius, float margin, float scale, uint2 entry, bool seenLastFrame, uint views)
{
    float reach = radius + margin;

    // A batch without levels is see-through: the CPU culls and sorts those.
    BatchLods batchLods = constants.batches[batch];
    if (batchLods.count == 0)
        return seenLastFrame;

    // The distance from the camera to the point of the instance that is nearest to it.
    float distanceToCamera = max(length(mul(constants.frame.view, float4(centre, 1.0)).xyz) - radius, constants.frame.nearPlane);

    // Both phases pick the same level, so an instance is drawn in one level per frame.
    uint level = levelAtDistance(batchLods, distanceToCamera, scale);
    LodCommands batchCommands = constants.lods[batchLods.first + level / levelSteps];

    bool seen = seenLastFrame;
    if (batchCommands.camera != noCommand && (views & 1) != 0)
    {
        bool inView = isSeen(constants.frame.camera, centre, reach);

        if (constants.phase == phaseEarly)
        {
            if (inView && seenLastFrame)
                draw(batchCommands.camera, entry, level);
        }
        else
        {
            seen = inView && !isHidden(centre, reach);
            if (seen && !seenLastFrame)
                draw(batchCommands.cameraLate, entry, level);
        }
    }

    // Shadows are not culled against other things, so the sun's views need one phase only. The maps of
    // the cascades lie inside each other, so an instance reaches into several: it is drawn into those
    // that need its shadow, each in the level that the map can still show.
    if (constants.phase == phaseEarly)
    {
        for (uint cascade = 0; cascade < shadowCascadeCount; ++cascade)
        {
            uint levelInShadow = shadowLevel(batchLods, cascade, distanceToCamera, scale);
            uint command = constants.lods[batchLods.first + levelInShadow / levelSteps].sun[cascade];
            if (command == noCommand || (views & (2u << cascade)) == 0 || !isSeen(constants.frame.sun[cascade], centre, reach))
                continue;
            if (isCoveredByNearerCascade(cascade, centre, reach))
                continue;

            // Too small for this cascade's map to show more of it than a blur.
            if (radius < constants.frame.smallestCasterInTexels * constants.frame.cascades[cascade].w)
                continue;

            draw(command, entry, levelInShadow);
        }
    }

    return seen;
}

// An instance with a place in the instance buffer: one submesh of a mesh, anywhere and turned any way.
void cullPlace(uint place)
{
    uint batch = constants.instances[place].batch;
    if (batch == noBatch)
        return;

    // The sphere around the instance in the world. Its radius grows by the largest of the three scales,
    // which keeps it around the mesh however unevenly the instance is scaled.
    MeshInstance instance = constants.instances[place];
    float4x4 model = meshModel(constants.transforms[place]);
    float3 axisX = meshDirection(model, float3(1.0, 0.0, 0.0));
    float3 axisY = meshDirection(model, float3(0.0, 1.0, 0.0));
    float3 axisZ = meshDirection(model, float3(0.0, 0.0, 1.0));
    float scale = sqrt(max(dot(axisX, axisX), max(dot(axisY, axisY), dot(axisZ, axisZ))));
    float3 centre = mul(model, float4(instance.boundingSphere.xyz, 1.0)).xyz;
    float radius = instance.boundingSphere.w * scale;

    bool seenLastFrame = constants.visibility[place] != 0;
    bool seen = cull(batch, centre, radius, swayMargin(instance, scale), scale, uint2(place, 0), seenLastFrame, allViews);
    // Kept only once the instance is written: the step that counts has to find what the last frame left.
    if (constants.phase == phaseLate && constants.step != stepCount && constants.batches[batch].count != 0)
        constants.visibility[place] = seen ? 1 : 0;
}

// A scattered instance: every submesh of its kind, each with a sphere of its own, as an instance with
// a place has them. What the camera saw of it is kept as one bit per submesh.
void cullScattered(uint index, uint views)
{
    ScatterInstance instance = constants.frame.scatterInstances[index];
    uint kindIndex = scatterKind(instance);
    if (kindIndex == noScatterKind)
        return;

    // Past its distance a kind is in no view, the sun's included: what is not seen casts no shadow
    // that anyone would miss out there.
    ScatterKind kind = constants.frame.scatterKinds[kindIndex];
    if (kind.farthestDistance > 0.0 && distance(instance.position, scene.cameraPosition.xyz) > kind.farthestDistance)
        return;

    float4x4 model = scatterModel(instance);
    float scale = scatterSize(instance);

    uint seenLastFrame = constants.frame.scatterVisibility[index];
    uint seenNow = 0;
    for (uint submesh = 0; submesh < kind.batchCount; ++submesh)
    {
        ScatterBatch scatterBatch = constants.frame.scatterBatches[kind.firstBatch + submesh];
        MeshInstance shared = constants.instances[scatterBatch.sharedPlace];
        float4 sphere = shared.boundingSphere;
        float3 centre = mul(model, float4(sphere.xyz, 1.0)).xyz;

        uint2 entry = uint2(index, (scatterBatch.sharedPlace + 1) << 8);
        bool seen = cull(scatterBatch.batch, centre, sphere.w * scale, swayMargin(shared, scale), scale, entry, (seenLastFrame & (1u << submesh)) != 0, views);
        seenNow |= seen ? (1u << submesh) : 0u;
    }

    if (constants.phase == phaseLate && constants.step != stepCount)
        constants.frame.scatterVisibility[index] = seenNow;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 thread : SV_DispatchThreadID)
{
    // The groups of the places come first, and the last of them reaches past the last place. Every
    // group after them has a piece of a cell of scattered instances, which may not fill it.
    const uint threadsPerGroup = 64;
    uint placeThreads = ((constants.placeCount + threadsPerGroup - 1) / threadsPerGroup) * threadsPerGroup;
    if (thread.x < placeThreads)
    {
        if (thread.x < constants.placeCount)
            cullPlace(thread.x);
        return;
    }

    uint inScatter = thread.x - placeThreads;
    uint chunkIndex = inScatter / threadsPerGroup;
    if (chunkIndex >= constants.frame.scatterChunkCount)
        return;

    ScatterChunk chunk = constants.frame.scatterChunks[chunkIndex];
    uint inChunk = inScatter % threadsPerGroup;
    if (inChunk < chunk.count)
        cullScattered(chunk.first + inChunk, chunk.views);
}
