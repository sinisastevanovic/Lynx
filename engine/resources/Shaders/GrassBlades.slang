// Draws the blades of grass that GrassGrow.slang made for the frame. A blade has no vertex data: it
// is a strip of quads with a tip, and the vertex shader works a vertex's place out from its number
// and the blade it belongs to. After "Procedural Grass in Ghost of Tsushima" (Wohllaib, GDC 2021).
// The depth pass uses the vertex shader alone, the colour pass both.

import Scene;
import Textures;
import StandardShading;
import Ground;
import Grass;

struct BladeConstants
{
    GrassFrame* frame;

    // What the view shows, one of the view modes of StandardShading.
    uint viewMode;

    // Where the texture table has how open every pixel is to the sky, see openToSkyAt.
    uint ambientOcclusionTexture;

    // How many quads the strip of this draw has, and whether its blades are the far ones of the frame.
    uint rows;
    uint isFar;

    // Not zero for the pass that draws depth alone, which has no use for where a blade was before.
    uint drawsDepthAlone;

    // Where the texture table has how much of the sun reaches every pixel past the blades around
    // it, see openToSunAt.
    uint sunContactTexture;
};
[vk::push_constant] ConstantBuffer<BladeConstants> constants;

// The farthest a blade leans over, in radians from upright, and the most it curves on the way, as a
// share of its length.
static const float farthestLean = 1.1;
static const float mostCurve = 0.3;

// How much narrower a blade is at its last quad than at its foot. The tip closes the rest.
static const float taper = 0.75;

// How far the normal is turned outwards at the two edges of a blade, so that it is lit as if it
// were rounded, and how far towards the way the ground faces for the light it scatters: lit by
// their own normals alone, a million blades are a noise of bright and dark that flickers.
static const float roundedEdge = 0.45;
static const float groundNormalShare = 0.7;

// How little of the sky's light reaches the foot of a blade past the blades around it.
static const float leastOpenAtFoot = 0.3;

// Grass is in no shadow map. The shadows blades cast on each other are found on screen
// (SunContactPass), which sees the blades in front and not those hidden behind them. For those the
// sun's light fades towards the foot: to this share under a high sun and to the second under a low
// one, which reaches less deep into a meadow. Full light from this share of the way up.
// In a frame without the shadows found on screen the fade stands in for all of them and is deeper.
static const float sunAtFootHighSun = 0.8;
static const float sunAtFootLowSun = 0.5;
static const float sunAtFootHighSunAlone = 0.5;
static const float sunAtFootLowSunAlone = 0.2;
static const float fullSunFrom = 0.75;

// Beyond this distance a blade mirrors as the ground under it faces: its own normal would glitter.
static const float mirrorsAsGroundFrom = 40.0;

static const float twoPi = 6.283185307179586;

struct BladeVaryings
{
    float4 position : SV_Position;
    float3 worldPosition : WORLDPOSITION;
    float3 normal : NORMAL;
    float3 albedo : ALBEDO;

    // Where the blade is on screen, and where it was in the last frame: x, y and w in clip space.
    float3 clip : CLIP;
    float3 previousClip : PREVIOUSCLIP;

    // How far up the blade the place is, from 0 at the foot to 1 at the tip.
    float along : ALONG;
    nointerpolation float3 groundNormal : GROUNDNORMAL;
};

// A vertex of a blade.
struct BladePoint
{
    float3 position;
    float3 normal;
};

float byteOf(uint packed, uint shift)
{
    return float((packed >> shift) & 0xFFu) / 255.0;
}

// The direction from a blade's foot to its tip at a time, one of scene.windTime. The wind leans a
// blade over, more in a gust, and the gusts are those that move the trees (windOn in Mesh.slang).
// Finer waves of a few units run through the grass besides, and every blade nods at a pace of its own.
float3 tipDirection(GrassBlade blade, float time)
{
    float turn = byteOf(blade.shape, 0) * twoPi;
    float lean = byteOf(blade.shape, 8) * farthestLean;
    float2 facing = float2(cos(turn), sin(turn));
    float3 direction = float3(facing.x * sin(lean), cos(lean), facing.y * sin(lean));

    float speed = scene.wind.z;
    if (speed <= 0.0)
        return direction;

    float2 wind = scene.wind.xy;
    float2 across = float2(-wind.y, wind.x);
    float along = dot(blade.root.xz, wind) - speed * time;
    float sideways = dot(blade.root.xz, across);
    float gust = 0.5 * sin(along * 0.17 + sideways * 0.05) + 0.5 * sin(along * 0.071 - sideways * 0.09 + 2.0);
    float ripple = 0.5 * sin(along * 1.9 + sideways * 0.7) + 0.5 * sin(along * 0.83 - sideways * 1.3 + 1.7);

    // Grass answers to far less wind than a tree.
    float own = byteOf(blade.shape, 24);
    float strength = speed / (speed + 8.0);
    float push = strength * max(0.5 + 0.5 * scene.wind.w * gust + 0.35 * ripple, 0.0);
    float nod = strength * 0.12 * sin(time * (3.0 + 2.0 * own) + own * twoPi);
    direction.xz += wind * push + across * nod;
    return normalize(direction);
}

// The vertex of a blade at a share of the way up it, on one of its edges (side is -1 or 1) or in
// its middle (0), at a time.
BladePoint bladePoint(GrassBlade blade, float along, float side, float time)
{
    float turn = byteOf(blade.shape, 0) * twoPi;
    float3 widthAxis = float3(-sin(turn), 0.0, cos(turn));

    // The blade's middle line is a curve from its foot to its tip (a cubic Bézier curve) that
    // rises first and then bows over.
    float3 tip = tipDirection(blade, time) * blade.height;
    float3 upwards = float3(0.0, 1.0, 0.0) - tip * (tip.y / max(dot(tip, tip), 1e-8)) + float3(cos(turn), 0.0, sin(turn)) * 1e-3;
    float3 bow = normalize(upwards) * (byteOf(blade.shape, 16) * mostCurve * blade.height);
    float3 first = tip * (1.0 / 3.0) + bow;
    float3 second = tip * (2.0 / 3.0) + bow;

    float rest = 1.0 - along;
    float3 onCurve = first * (3.0 * rest * rest * along) + second * (3.0 * rest * along * along) + tip * (along * along * along);
    float3 tangent = normalize(first * (3.0 * rest * rest) + (second - first) * (6.0 * rest * along) + (tip - second) * (3.0 * along * along));

    BladePoint point;
    point.position = blade.root + onCurve;
    float3 flat = normalize(cross(widthAxis, tangent));

    // A blade seen from its edge would be thinner than a pixel and flicker, and a meadow seen along
    // its blades would be bare. So its width is turned towards the eye the more it is seen edge-on.
    float3 toEye = normalize(scene.cameraPosition.xyz - point.position);
    float edgeOn = smoothstep(0.5, 1.0, 1.0 - abs(dot(flat, toEye)));
    float3 acrossTheView = cross(tangent, toEye);
    acrossTheView *= dot(acrossTheView, widthAxis) < 0.0 ? -1.0 : 1.0;
    float3 widthDirection = normalize(lerp(widthAxis, normalize(acrossTheView + widthAxis * 1e-4), 0.7 * edgeOn));

    float halfWidth = 0.5 * blade.width * (1.0 - taper * along * along);
    point.position += widthDirection * (side * halfWidth);
    point.normal = flat + widthAxis * (side * roundedEdge);
    return point;
}

[shader("vertex")]
BladeVaryings vertexMain(uint vertexIndex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    GrassFrame* frame = constants.frame;
    GrassBlade blade = bladeOf(frame, instance, constants.isFar != 0);

    // Two vertices a row, the left and the right edge, and one last for the tip.
    uint row = vertexIndex / 2;
    bool isTip = row >= constants.rows;
    float along = isTip ? 1.0 : float(row) / float(constants.rows);
    float side = isTip ? 0.0 : (vertexIndex % 2 == 0 ? -1.0 : 1.0);

    BladePoint point = bladePoint(blade, along, side, scene.windTime.x);

    // Where it was in the last frame is worked out a second time only where the wind moves it.
    float3 previous = point.position;
    if (constants.drawsDepthAlone == 0 && scene.wind.z > 0.0 && scene.windTime.x != scene.windTime.y)
        previous = bladePoint(blade, along, side, scene.windTime.y).position;

    GrassKind kind = frame.kinds[(blade.look >> 8) & 0xFFu];
    float3 ground;
    ground.xz = float2(float(int(blade.groundNormal << 16) >> 16), float(int(blade.groundNormal) >> 16)) / 32767.0;
    ground.y = sqrt(saturate(1.0 - dot(ground.xz, ground.xz)));

    BladeVaryings output;
    output.position = mul(scene.viewProjection, float4(point.position, 1.0));
    output.worldPosition = point.position;
    output.normal = point.normal;
    output.albedo = lerp(kind.rootColour.rgb, kind.tipColour.rgb, along) * lerp(0.7, 1.3, byteOf(blade.look, 0));
    output.clip = mul(scene.unjitteredViewProjection, float4(point.position, 1.0)).xyw;
    output.previousClip = mul(scene.previousViewProjection, float4(previous, 1.0)).xyw;
    output.along = along;
    output.groundNormal = ground;
    return output;
}

// The colour of a blade at a pixel.
float4 bladeColour(BladeVaryings input)
{
    // A blade is seen from both sides.
    float3 toEye = scene.cameraPosition.xyz - input.worldPosition;
    float fromEye = length(toEye);
    float3 normal = normalize(input.normal);
    if (dot(normal, toEye) < 0.0)
        normal = -normal;

    float3 ground = input.groundNormal;
    LitSurface surface = solidSurface(normalize(lerp(normal, ground, saturate(fromEye / mirrorsAsGroundFrom))));
    surface.position = input.worldPosition;

    // Its shadow is looked up as the ground's: a blade is far too thin to lie in its own.
    surface.faceNormal = ground;
    surface.diffuseNormal = normalize(lerp(normal, ground, groundNormalShare));
    surface.albedo = input.albedo;
    surface.roughness = 0.65;
    surface.openInCrown = lerp(leastOpenAtFoot, 1.0, input.along);

    float3 shown;
    if (shownInPlaceOfLight(constants.viewMode, surface, float(constants.isFar), input.position.xy, shown))
        return float4(shown, 1.0);

    if (constants.viewMode == viewLightingOnly)
        surface = inLightAlone(surface);

    // The shadow of the blades around it, as less of everything the blade does with the sun's
    // light. The sky's light has openInCrown for the same.
    float sunHeight = saturate(dot(ground, normalize(-scene.lightDirection.xyz)));
    bool hasContactShadows = constants.sunContactTexture != 0xFFFFFFFF;
    float atFoot = hasContactShadows ? lerp(sunAtFootLowSun, sunAtFootHighSun, sunHeight) : lerp(sunAtFootLowSunAlone, sunAtFootHighSunAlone, sunHeight);
    float amongBlades = lerp(atFoot, 1.0, smoothstep(0.0, fullSunFrom, input.along));
    surface.albedo *= amongBlades;
    surface.lightThrough = lightThroughOf(surface.albedo);

    // The picture of how open pixels are to the sky is made before the grass is drawn, so this is
    // how open the ground behind the blade is: under a tree, less.
    surface.openToSky = openToSkyAt(constants.ambientOcclusionTexture, input.position.xy);
    surface.openToSun = openToSunAt(constants.sunContactTexture, input.position.xy);
    return float4(lightOn(surface, input.position.xy), 1.0);
}

// The targets in the order the render graph gives them to a pass: the colour, then the motion.
struct FragmentOutput
{
    float4 colour : SV_Target0;
    float2 motion : SV_Target1;
};

[shader("fragment")]
FragmentOutput fragmentMain(BladeVaryings input)
{
    FragmentOutput output;
    output.colour = bladeColour(input);
    output.motion = screenMotion(input.clip, input.previousClip);
    return output;
}
