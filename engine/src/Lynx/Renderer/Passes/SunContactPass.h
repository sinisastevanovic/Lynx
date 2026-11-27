#pragma once
#include "Lynx/Renderer/Graph/RenderGraph.h"

namespace Lynx
{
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
    class SunContactPass : public VulkanPass
    {
    public:
        SunContactPass();
        ~SunContactPass() override;

        void Init(RenderContext& ctx) override;
        bool Declare(const RenderContext& ctx, const RenderData& renderData, PassResources& resources) override;
        void Execute(vk::CommandBuffer commands, RenderData& renderData) override;

    private:
        void CreatePipeline(const Shader& shader);

    private:
        struct VulkanObjects;
        std::unique_ptr<VulkanObjects> m_Vulkan;
        PipelineState m_PipelineState;
    };
}
