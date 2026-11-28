#pragma once
#include "Lynx/Renderer/Graph/RenderGraph.h"

namespace Lynx
{
    // The steps the sun's fine shadows are worked out in, each a pass of its own in the frame.
    enum class SunContactStep
    {
        // Whether something stands in the sun's way, for every pixel: all or nothing (SunContact.slang).
        Find,

        // The same, mixed with the pixels around it on the same surface (SunContactSmooth.slang).
        // Its result is what the frame uses.
        Smooth
    };

    // The pictures the steps hand each other. One of them belongs to both passes.
    struct SunContactPictures;

    // The sun's shadows that are too fine for its shadow maps: for every pixel, whether something
    // on screen stands between it and the sun within a short way, found by walking the depth buffer
    // towards the sun (SunContact.slang, Unreal Engine's contact shadows). It runs after everything
    // that is solid has drawn its depth, grass included, and before anything is lit.
    //
    // The result is RenderData::SunContact, one byte a pixel, null in a frame without. A pass that
    // lights surfaces hands its place in the texture table to its shader, which fills
    // LitSurface::openToSun with openToSunAt(texture, pixel): lightOn dims the sun by it.
    //
    // It is what gives grass a shadow: blades shade each other and the ground between them.
    // By SunContactSettings it runs only in frames that draw grass, or in every frame.
    //
    // What is found is all or nothing for a pixel, over blades thinner than a pixel that the
    // camera's jitter moves about: a quarter of all that flickered in a meadow at rest, measured
    // on 28 November 2026. So a second step mixes every pixel with the eight around it, as far as
    // they are about as far from the camera. The shadow among blades becomes a grey that holds
    // still, which is also what it looks like from a few steps away.
    class SunContactPass : public VulkanPass
    {
    public:
        static std::shared_ptr<SunContactPictures> MakePictures();

        SunContactPass(SunContactStep step, std::shared_ptr<SunContactPictures> pictures);
        ~SunContactPass() override;

        void Init(RenderContext& ctx) override;
        bool Declare(const RenderContext& ctx, const RenderData& renderData, PassResources& resources) override;
        void Execute(vk::CommandBuffer commands, RenderData& renderData) override;

    private:
        void CreatePipeline(const Shader& shader);

    private:
        struct VulkanObjects;
        std::unique_ptr<VulkanObjects> m_Vulkan;

        SunContactStep m_Step;
        std::shared_ptr<SunContactPictures> m_Pictures;
        PipelineState m_PipelineState;
    };
}
