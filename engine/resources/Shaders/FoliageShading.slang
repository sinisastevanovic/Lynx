// How leaves and needles are lit: the submeshes of foliage (MeshDrawKind::IsFoliage), which light
// passes through and which are lit as part of a crown. Foliage.slang and FoliageEditor.slang are the
// two programs made from it.
//
// It is a kind of surface for StandardShading's shadedFragment (ISurfaceKind): everything a mesh
// with a standard material does happens there, and what only foliage does happens here. No other
// surface compiles a line of this module, so none pays for it.
module FoliageShading;

import Scene;
import Textures;
import Mesh;
import Material;
import StandardShading;

// What a vertex of foliage hands on besides: the sphere around the whole crown its leaf is part of, in
// the world, the centre in xyz and the radius in w.
public struct FoliageVaryings
{
    public StandardVaryings standard;
    public nointerpolation float4 crown : CROWN;

    // How much light reaches the place inside the crown, where the model says so, see
    // paintedCrownLight. Negative where it does not.
    public float crownLight : CROWNLIGHT;
};

public FoliageVaryings foliageVertex(StandardConstants constants, StandardVertex input, uint instanceIndex, uint vertexIndex)
{
    FoliageVaryings output;
    output.standard = standardVertex(constants, input, instanceIndex, vertexIndex);

    // The sphere around a submesh of foliage is the sphere around the crown.
    uint2 entry = drawnEntry(constants.visibleInstances, instanceIndex);
    MeshInstance instance = meshInstance(constants.instances, entry);
    float4x4 model = meshModel(constants.transforms, entry);
    float scale = length(meshDirection(model, float3(1.0, 0.0, 0.0)));
    output.crown = float4(mul(model, float4(instance.boundingSphere.xyz, 1.0)).xyz, instance.boundingSphere.w * scale);
    output.crownLight = paintedCrownLight(instance, vertexIndex);
    return output;
}

// How far the normal of a leaf is turned towards the way the crown faces at its place, from 0 to 1.
// A leaf is a flat card that faces any which way. Lit by its own normal, a crown is a noise of bright
// and dark cards that flickers as the camera's jitter moves their edges. Lit as the crown faces,
// it is a shape with a bright and a dark side, which is what a tree looks like from a few steps away.
static const float crownNormalShare = 0.6;

// The same for a leaf of real geometry seen from close by, which has a shape of its own to show.
static const float crownNormalShareCloseUp = 0.15;

// How much of the sky's light reaches the middle of a crown. It rises to all of it at the crown's edge.
static const float leastOpenInCrown = 0.35;

// How smooth a leaf can be at most. Needles are thinner than a pixel from a few steps away, and
// highlights on them glitter.
static const float leastFoliageRoughness = 0.5;

// How far the colour of a leaf at the rim of a crown is lifted towards its lightest: Megascans'
// own number for it ("LightInfluence BaseColor Strength").
static const float outerLeafLift = 3.0;

// Makes a surface one of foliage: leaves and needles, which light passes through and which are lit as
// part of a crown. crown is the sphere around the crown in the world, the centre in xyz and the radius
// in w. The surface's position, normal, albedo and roughness have to be set.
//
// closeUp is how near the eye is to a leaf that is real geometry, from 0 to 1, see leafCloseUp: there
// the leaf is lit as it faces and shines as smoothly as its picture says. Zero for flat cards, and
// from where a leaf is a few pixels wide, which are lit as part of the crown as described above.
public LitSurface foliageSurface(LitSurface surface, float4 crown, float closeUp)
{
    float3 fromCentre = surface.position - crown.xyz;
    float fromCentreLength = length(fromCentre);
    float3 crownNormal = fromCentre / max(fromCentreLength, 0.0001);

    float normalShare = crownNormalShare;
    float leastRoughness = leastFoliageRoughness;
    if (closeUp > 0.0)
    {
        normalShare = lerp(crownNormalShare, crownNormalShareCloseUp, closeUp);
        leastRoughness = leastFoliageRoughness * (1.0 - closeUp);
    }

    surface.diffuseNormal = normalize(lerp(surface.normal, crownNormal, normalShare));
    surface.openInCrown = lerp(leastOpenInCrown, 1.0, saturate(fromCentreLength / max(crown.w, 0.0001)));

    surface.lightThrough = lightThroughOf(surface.albedo);
    surface.roughness = max(surface.roughness, leastRoughness);
    return surface;
}

// How near the eye is to a leaf, from 1 where a pixel covers a few millimetres of it to 0 where it
// covers a few centimetres: by what a pixel covers of the surface, so that it holds for any lens and
// picture size. worldPosition is the place of the pixel's surface. Only for use in a fragment shader.
public float leafCloseUp(float3 worldPosition)
{
    float coveredByAPixel = max(length(ddx(worldPosition)), length(ddy(worldPosition)));
    return 1.0 - smoothstep(0.002, 0.02, coveredByAPixel);
}

// Foliage as a kind of surface, see ISurfaceKind in StandardShading.slang.
struct FoliageKind : ISurfaceKind
{
    // The sphere around the crown, see FoliageVaryings.
    float4 crown;

    // How much light reaches the place inside the crown, negative for a plant that does not say.
    float crownLight;

    // How near the eye is to the leaf, see leafCloseUp.
    float closeUp;

    // The leaves at the rim of a crown are lighter than those inside, where a model says which are
    // which: the colour itself, as Megascans' trees have it in Unreal Engine (their "light
    // influence"). Only leaves, told from the twigs on the same picture by what passes through them.
    float3 colour(float3 albedo, StandardMaterial material, float2 uv)
    {
        if (crownLight <= 0.0)
            return albedo;

        float passesThrough = sampleMaterialTexture(material.metallicRoughnessTexture, material.materialSampler, uv).a;
        float isLeaf = saturate(pow(passesThrough, 5.0) * 25000.0);
        float3 lightest = float3(albedo.r < 0.5 ? 2.0 * albedo.r : 1.0, albedo.g < 0.5 ? 2.0 * albedo.g : 1.0, albedo.b < 0.5 ? 2.0 * albedo.b : 1.0);
        return albedo + (outerLeafLift * crownLight * isLeaf) * (lightest - albedo);
    }

    LitSurface lit(LitSurface surface, float4 metallicRoughness)
    {
        // Only a plant that says how its crown is lit is taken to have leaves of real geometry:
        // the cards of the others flicker when each is lit as it faces.
        bool isPainted = crownLight >= 0.0;
        surface = foliageSurface(surface, crown, isPainted ? closeUp : 0.0);

        // Such a plant also keeps, in the alpha next to its roughness, how much light passes
        // through it at a place: a leaf lets light through, the twig it hangs on does not. Only
        // such a plant: what the alpha of that picture holds in any other model nobody knows, and
        // Sponza's plants hold something there.
        if (isPainted)
            surface.lightThrough *= metallicRoughness.a;
        return surface;
    }
};

public float4 foliageFragment(StandardConstants constants, FoliageVaryings input, bool isFrontFace)
{
    // Worked out here, before anything is decided per pixel: how fast a place changes from pixel to
    // pixel is only known where all pixels take the same way through the shader.
    FoliageKind kind;
    kind.crown = input.crown;
    kind.crownLight = input.crownLight;
    kind.closeUp = leafCloseUp(input.standard.worldPosition);
    return shadedFragment(constants, input.standard, isFrontFace, kind);
}
