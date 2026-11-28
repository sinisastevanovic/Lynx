#pragma once

namespace Lynx
{
    // How the light of a finished picture, which has no upper end, becomes the brightness a screen can
    // show. There is no right one: a tone curve is a look, as a film stock is. They differ in how they
    // treat what is very bright and very colourful, a sky at noon, a flame, a leaf with the sun behind
    // it. The numbers are those a benchmark's ToneCurve=<number> and Composite.slang know.
    enum class ToneCurve
    {
        // The short fit of the ACES film look (Narkowicz, 2015). Rich in contrast. Every channel is
        // squeezed by itself, so bright colours slide towards the nearest of the six pure hues
        // before they reach white: a bright orange turns yellow, a bright blue turns violet.
        AcesFit,

        // The film curve of Unreal Engine with its default settings, which is what most current
        // games look like: the curve of ACES in parts that can be set, in the wider colours of
        // ACEScg, with a little colour taken out before and after. Softer in the dark than the fit.
        UnrealFilm,

        // AgX (Troy Sobotka, as Blender has it since 4.0). Bright colours lose their colour
        // smoothly on the way to white, as film does, and keep their hue. Less contrast and less
        // colour in the middle than the other two.
        AgX,

        // AgX with the look called "Punchy" on top, which gives back the contrast and the colour
        // the plain one lacks: the curve's result is raised to the power of 1.35 and its colours
        // are made 1.4 times as strong, before they are moved back out. What is bright still
        // loses its colour smoothly. Exposed half a stop brighter, or the power leaves it too dark.
        AgXPunchy,

        Count
    };

    // The look a picture has unless something says otherwise. Sinisa picked it by eye across the
    // benchmark scenes on 29 November 2026, over the fitted ACES curve that every picture before
    // that day was made with.
    constexpr ToneCurve DefaultToneCurve = ToneCurve::AgXPunchy;

    constexpr const char* ToneCurveName(ToneCurve curve)
    {
        switch (curve)
        {
            case ToneCurve::AcesFit: return "ACES, fitted";
            case ToneCurve::UnrealFilm: return "Film, as Unreal Engine";
            case ToneCurve::AgX: return "AgX";
            case ToneCurve::AgXPunchy: return "AgX, punchy";
            default: return "";
        }
    }
}
