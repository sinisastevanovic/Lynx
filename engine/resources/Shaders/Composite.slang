// Turns the finished HDR picture into what the window shows: anti-aliasing, exposure, bloom, tone mapping
// and the curve a screen expects.

import Scene;
import Textures;

struct CompositeConstants
{
    float bloomIntensity;
    int fxaaEnabled;

    // Indices into the texture and sampler tables.
    uint sceneTexture;
    uint bloomTexture;
    uint linearSampler;

    // Zero for a view whose colours mean something as they are: they are shown without tone mapping.
    // Else one more than the ToneCurve of ToneCurve.h.
    int toneCurve;

    // A picture to show in place of the scene, by its place in the texture table, and what it is:
    // nothing, the picture of how far every pixel moved since the last frame, or colours to show as they are.
    uint shownInsteadTexture;
    int shownInstead;
};
[vk::push_constant] ConstantBuffer<CompositeConstants> constants;

// Have to match CompositePass.cpp.
static const int showsMotion = 1;
static const int showsAsItIs = 2;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

// One triangle that covers the screen, made from the vertex index alone.
[shader("vertex")]
VertexOutput vertexMain(uint vertexIndex : SV_VertexID)
{
    VertexOutput output;
    output.uv = float2((vertexIndex << 1) & 2, vertexIndex & 2);
    output.position = float4(output.uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

float3 sampleScene(float2 uv)
{
    return textures[constants.sceneTexture].Sample(samplers[constants.linearSampler], uv).rgb;
}

// Squeezes brightness without limit into what a screen can show: almost unchanged in the dark and the
// middle, ever flatter towards white (the curve fitted to the ACES film look, Narkowicz, 2015).
// The fit is made for a picture that is exposed 0.6 times: with that, a middle grey stays a middle grey.
float3 acesToneMapping(float3 color)
{
    color *= 0.6;
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) / (color * (c * color + d) + e), 0.0, 1.0);
}

// The film curve of Unreal Engine with the settings it starts with, worked out here from how its
// parts are described: the two sweeteners of the ACES reference rendering (a glow for dark, colourful
// things and a pull on reds), then, in the colours of ACEScg, a curve over the logarithm of the
// light that is a straight line in the middle with a rounded toe and shoulder, with 4 % of the
// colour taken out before it and 7 % after. A middle grey of 0.18 stays 0.18. Left out: Unreal's
// blue correction and its widening of colours, which sit in its colour grading and not in the curve.
static const float3x3 srgbToAcesCg = float3x3(
    0.6130974024, 0.3395231461, 0.0473794514,
    0.0701937225, 0.9163538791, 0.0134523986,
    0.0206155929, 0.1095697729, 0.8698146341);
static const float3x3 acesCgToSrgb = float3x3(
    1.7050509926, -0.6217921205, -0.0832588722,
    -0.1302564175, 1.1408047365, -0.0105483190,
    -0.0240033568, -0.1289689761, 1.1529723328);
static const float3x3 acesCgToAces = float3x3(
    0.6954522414, 0.1406786965, 0.1638690622,
    0.0447945634, 0.8596711185, 0.0955343182,
    -0.0055258826, 0.0040252103, 1.0015006723);
static const float3x3 acesToAcesCg = float3x3(
    1.4514393161, -0.2365107469, -0.2149285693,
    -0.0765537734, 1.1762296998, -0.0996759264,
    0.0083161484, -0.0060324498, 0.9977163014);
static const float3 acesCgBrightness = float3(0.2722287168, 0.6740817658, 0.0536895174);

// The film's settings: how steep the straight part is, how much of the range the toe and the
// shoulder take, and how far past black and white the curve would run.
static const float filmSlope = 0.88;
static const float filmToe = 0.55;
static const float filmShoulder = 0.26;
static const float filmBlackClip = 0.0;
static const float filmWhiteClip = 0.04;

float3 filmToneMapping(float3 color)
{
    float3 aces = mul(acesCgToAces, mul(srgbToAcesCg, color));

    // The glow: what is dark and colourful is made up to 5 % brighter.
    float least = min(aces.r, min(aces.g, aces.b));
    float most = max(aces.r, max(aces.g, aces.b));
    float colourfulness = (max(most, 1e-10) - max(least, 1e-10)) / max(most, 1e-2);
    float chroma = sqrt(max(aces.b * (aces.b - aces.g) + aces.g * (aces.g - aces.r) + aces.r * (aces.r - aces.b), 0.0));
    float brightness = (aces.r + aces.g + aces.b + 1.75 * chroma) / 3.0;

    float shaped = (colourfulness - 0.4) / 0.2;
    float remaining = max(1.0 - abs(0.5 * shaped), 0.0);
    float glowShare = 0.5 * (1.0 + sign(shaped) * (1.0 - remaining * remaining));
    const float glowMiddle = 0.08;
    float glow = 0.05 * glowShare;
    if (brightness >= 2.0 * glowMiddle)
        glow = 0.0;
    else if (brightness > 2.0 / 3.0 * glowMiddle)
        glow *= glowMiddle / brightness - 0.5;
    aces *= 1.0 + glow;

    // The pull on reds: a colourful red is brought 18 % of the way towards a dark one.
    float hue = 0.0;
    if (aces.r != aces.g || aces.g != aces.b)
        hue = degrees(atan2(sqrt(3.0) * (aces.g - aces.b), 2.0 * aces.r - aces.g - aces.b));
    float redness = smoothstep(0.0, 1.0, 1.0 - abs(2.0 * hue / 135.0));
    aces.r += redness * redness * colourfulness * (0.03 - aces.r) * (1.0 - 0.82);

    float3 working = max(mul(acesToAcesCg, aces), 0.0);
    working = lerp(dot(working, acesCgBrightness), working, 0.96);

    // Where the toe and the shoulder meet the straight part, so that 0.18 comes out as 0.18.
    const float toeScale = 1.0 + filmBlackClip - filmToe;
    const float shoulderScale = 1.0 + filmWhiteClip - filmShoulder;
    const float atMatch = (0.18 + filmBlackClip) / toeScale - 1.0;
    const float toeMatch = log10(0.18) - 0.5 * log((1.0 + atMatch) / (1.0 - atMatch)) * (toeScale / filmSlope);
    const float straightMatch = (1.0 - filmToe) / filmSlope - toeMatch;
    const float shoulderMatch = filmShoulder / filmSlope - straightMatch;

    float3 logColor = log10(max(working, 1e-10));
    float3 straight = filmSlope * (logColor + straightMatch);
    float3 toe = -filmBlackClip + (2.0 * toeScale) / (1.0 + exp((-2.0 * filmSlope / toeScale) * (logColor - toeMatch)));
    float3 shoulder = (1.0 + filmWhiteClip) - (2.0 * shoulderScale) / (1.0 + exp((2.0 * filmSlope / shoulderScale) * (logColor - shoulderMatch)));
    toe = select(logColor < toeMatch, toe, straight);
    shoulder = select(logColor > shoulderMatch, shoulder, straight);

    float3 share = saturate((logColor - toeMatch) / (shoulderMatch - toeMatch));
    if (shoulderMatch < toeMatch)
        share = 1.0 - share;
    share = (3.0 - 2.0 * share) * share * share;
    float3 toned = lerp(toe, shoulder, share);

    toned = lerp(dot(toned, acesCgBrightness), toned, 0.93);
    return saturate(mul(acesCgToSrgb, max(toned, 0.0)));
}

// AgX (Troy Sobotka), as Blender has it, in the form Filament and three.js draw it with: the colours
// are moved a little towards grey in the wide colours of Rec. 2020, so that no channel is ever empty,
// then every channel goes through one curve over 16.5 doublings of light around a middle grey, and the
// colours are moved back out. What is bright loses its colour on the way to white and keeps its hue.
// The curve is the polynomial Benjamin Wrensch fitted to it ("Minimal AgX Implementation").
static const float3x3 srgbToRec2020 = float3x3(
    0.6274, 0.3293, 0.0433,
    0.0691, 0.9195, 0.0113,
    0.0164, 0.0880, 0.8956);
static const float3x3 rec2020ToSrgb = float3x3(
    1.6605, -0.5876, -0.0728,
    -0.1246, 1.1329, -0.0083,
    -0.0182, -0.1006, 1.1187);
static const float3x3 agxInset = float3x3(
    0.856627153315983, 0.0951212405381588, 0.0482516061458583,
    0.137318972929847, 0.761241990602591, 0.101439036467562,
    0.11189821299995, 0.0767994186031903, 0.811302368396859);
static const float3x3 agxOutset = float3x3(
    1.1271005818144368, -0.11060664309660323, -0.016493938717834573,
    -0.1413297634984383, 1.157823702216272, -0.016493938717834257,
    -0.14132976349843826, -0.11060664309660294, 1.2519364065950405);

// The darkest and the brightest light the curve tells apart, as powers of two: 10 doublings under
// a middle grey of 0.18 and 6.5 over it.
static const float agxDarkest = -12.47393;
static const float agxBrightest = 4.026069;

// The look called "Punchy" (the numbers of Filament, after Wrensch): more contrast and more colour.
static const float agxPunchyPower = 1.35;
static const float agxPunchyColour = 1.4;

// The power makes the middle and the dark of the picture darker, a forest in shade most of all. So
// the punchy picture is exposed half a stop brighter than the plain one, which Sinisa picked by
// eye on 29 November 2026, over less contrast.
static const float agxPunchyExposure = 1.41421356;

float3 agxToneMapping(float3 color, bool isPunchy)
{
    if (isPunchy)
        color *= agxPunchyExposure;
    color = mul(agxInset, mul(srgbToRec2020, color));
    color = saturate((log2(max(color, 1e-10)) - agxDarkest) / (agxBrightest - agxDarkest));

    float3 squared = color * color;
    float3 fourth = squared * squared;
    color = 15.5 * fourth * squared - 40.14 * fourth * color + 31.96 * fourth - 6.868 * squared * color + 0.4298 * squared + 0.1191 * color - 0.00232;

    // A look works on what the curve gives, before the colours are moved back out. The brightness
    // is that of the colour before the power, as the looks are defined.
    if (isPunchy)
    {
        float brightness = dot(color, float3(0.2126, 0.7152, 0.0722));
        color = pow(max(color, 0.0), agxPunchyPower);
        color = brightness + agxPunchyColour * (color - brightness);
    }

    // The curve gives what a screen with a gamma of 2.2 would be sent. Back to light, for forScreen.
    color = pow(max(mul(agxOutset, color), 0.0), 2.2);
    return saturate(mul(rec2020ToSrgb, color));
}

// Have to match ToneCurve.h, each one more than there.
static const int toneAcesFit = 1;
static const int toneUnrealFilm = 2;
static const int toneAgx = 3;
static const int toneAgxPunchy = 4;

// From linear light to what a screen expects: the sRGB curve, which is a straight line near black
// and close to a power of 1/2.4 above it.
float forScreen(float linear)
{
    return linear <= 0.0031308 ? linear * 12.92 : 1.055 * pow(linear, 1.0 / 2.4) - 0.055;
}

float3 forScreen(float3 linear)
{
    return float3(forScreen(linear.r), forScreen(linear.g), forScreen(linear.b));
}

// A move of this many pixels in a frame is shown in the fullest colour.
static const float motionShownInFull = 8.0;

// How far a pixel moved since the last frame, as a colour: grey for not at all, redder for a move to
// the right and greener for a move down, less of each for the other way.
float3 motionColour(float2 pixels)
{
    return float3(saturate(0.5 + 0.5 * pixels / motionShownInFull), 0.5);
}

static const float fxaaSpanMax = 8.0;
static const float fxaaReduceMul = 1.0 / 8.0;
static const float fxaaReduceMin = 1.0 / 128.0;

// The standard fast FXAA: blurs along the direction of the strongest edge at each pixel.
float3 fxaa(float2 uv, float2 texelSize)
{
    float3 rgbNW = sampleScene(uv + float2(-1.0, -1.0) * texelSize);
    float3 rgbNE = sampleScene(uv + float2(1.0, -1.0) * texelSize);
    float3 rgbSW = sampleScene(uv + float2(-1.0, 1.0) * texelSize);
    float3 rgbSE = sampleScene(uv + float2(1.0, 1.0) * texelSize);
    float3 rgbM = sampleScene(uv);

    const float3 lumaWeights = float3(0.299, 0.587, 0.114);
    float lumaNW = dot(rgbNW, lumaWeights);
    float lumaNE = dot(rgbNE, lumaWeights);
    float lumaSW = dot(rgbSW, lumaWeights);
    float lumaSE = dot(rgbSE, lumaWeights);
    float lumaM = dot(rgbM, lumaWeights);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));

    float2 direction;
    direction.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    direction.y = ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float directionReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * fxaaReduceMul), fxaaReduceMin);
    float inverseSmallest = 1.0 / (min(abs(direction.x), abs(direction.y)) + directionReduce);

    direction = min(float2(fxaaSpanMax, fxaaSpanMax), max(float2(-fxaaSpanMax, -fxaaSpanMax), direction * inverseSmallest)) * texelSize;

    float3 rgbA = (1.0 / 2.0) * (
        sampleScene(uv + direction * (1.0 / 3.0 - 0.5)) +
        sampleScene(uv + direction * (2.0 / 3.0 - 0.5)));

    float3 rgbB = rgbA * (1.0 / 2.0) + (1.0 / 4.0) * (
        sampleScene(uv + direction * (0.0 / 3.0 - 0.5)) +
        sampleScene(uv + direction * (3.0 / 3.0 - 0.5)));

    float lumaB = dot(rgbB, lumaWeights);
    if (lumaB < lumaMin || lumaB > lumaMax)
        return rgbA;
    return rgbB;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    float2 sceneUV = input.uv;

    uint width, height;
    textures[constants.sceneTexture].GetDimensions(width, height);
    float2 texelSize = 1.0 / float2(width, height);

    // The motion is kept in texture coordinates. Its colour goes to the screen as it is.
    if (constants.shownInstead == showsMotion)
    {
        float2 motion = textures[constants.shownInsteadTexture].Sample(samplers[constants.linearSampler], sceneUV).rg;
        return float4(motionColour(motion * float2(width, height)), 1.0);
    }
    if (constants.shownInstead == showsAsItIs)
        return float4(textures[constants.shownInsteadTexture].Sample(samplers[constants.linearSampler], sceneUV).rgb, 1.0);

    float3 sceneColor;
    if (constants.fxaaEnabled == 1)
        sceneColor = fxaa(sceneUV, texelSize);
    else
        sceneColor = sampleScene(sceneUV);

    // The light of the scene becomes the brightness of the picture. The bloom was made from the
    // exposed picture already. Raw colours are shown as they are.
    if (constants.toneCurve != 0)
        sceneColor *= scene.exposure[0].exposure;

    float3 bloomColor = textures[constants.bloomTexture].Sample(samplers[constants.linearSampler], input.uv).rgb;
    sceneColor += bloomColor * constants.bloomIntensity;

    float3 mapped;
    if (constants.toneCurve == toneAcesFit)
        mapped = acesToneMapping(sceneColor);
    else if (constants.toneCurve == toneUnrealFilm)
        mapped = filmToneMapping(sceneColor);
    else if (constants.toneCurve == toneAgx)
        mapped = agxToneMapping(sceneColor, false);
    else if (constants.toneCurve == toneAgxPunchy)
        mapped = agxToneMapping(sceneColor, true);
    else
        mapped = saturate(sceneColor);
    return float4(forScreen(mapped), 1.0);
}
