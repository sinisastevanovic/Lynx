#pragma once

#include <glm/glm.hpp>

#include <array>

namespace Lynx
{
    // The grass of a terrain: part of the terrain asset, like its layers and its scatter rules.
    //
    // Grass is not made of meshes and no blade of it is stored anywhere. Every frame the GPU makes
    // the blades around the camera anew, each from its number alone, and draws them (Renderer/GrassRenderer,
    // after "Procedural Grass in Ghost of Tsushima", Wohllaib, GDC 2021). So a terrain can be covered
    // with hundreds of blades a square unit, which no list of instances could hold.
    struct TerrainGrass
    {
        // Blades a square unit where the grass grows as densely as it can. Zero for no grass.
        float Density = 0.0f;

        // How tall and how wide the usual blade is, in units. Each blade and each tuft differs from it.
        float Height = 0.45f;
        float Width = 0.012f;

        // The farthest from the camera grass is drawn, in units. It shrinks into the ground over the last quarter.
        float FarthestDistance = 80.0f;

        // The steepest ground it grows on, in degrees from level. It thins out over the last fifth.
        float SteepestSlope = 40.0f;

        // The colour of a blade at its foot and at its tip, as linear light.
        glm::vec3 RootColour{ 0.03f, 0.06f, 0.015f };
        glm::vec3 TipColour{ 0.12f, 0.2f, 0.05f };

        // How well it grows on each of the terrain's layers of ground, 0 to 1. A place counts with
        // the mix of layers it has. A terrain without layers counts as the first layer everywhere.
        std::array<float, 4> LayerShares{ 1.0f, 1.0f, 1.0f, 1.0f };

        bool Grows() const { return Density > 0.0f && Height > 0.0f && Width > 0.0f && FarthestDistance > 0.0f; }
    };
}
