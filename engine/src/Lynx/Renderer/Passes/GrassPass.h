#pragma once
#include "Lynx/Renderer/Graph/RenderGraph.h"

namespace Lynx
{
    // What a grass pass does.
    enum class GrassPassStep
    {
        // Makes the blades of the frame with a compute shader, see GrassGrow.slang.
        Grow,

        // Draws their depth, after everything that is tested against the depth buffer has looked at
        // it: grass hides little, and blades are no surface to work ambient occlusion out from.
        Depth,

        // Draws their lit colour where their depth is the one in the depth buffer. Blades lie many
        // deep behind each other, and so none is lit that ends up hidden.
        Colour
    };

    // Makes and draws the grass of the scene's terrains as GrassRenderer laid it out for the frame
    // (RenderData::Terrain.Grass): two draw calls, for the near blades and the far ones.
    // Grass casts no shadow.
    class GrassPass : public VulkanPass
    {
    public:
        explicit GrassPass(GrassPassStep step);
        ~GrassPass() override;

        void Init(RenderContext& ctx) override;
        bool Declare(const RenderContext& ctx, const RenderData& renderData, PassResources& resources) override;
        void Execute(vk::CommandBuffer commands, RenderData& renderData) override;

    private:
        void CreatePipeline(const Shader& shader);

    private:
        struct VulkanObjects;
        std::unique_ptr<VulkanObjects> m_Vulkan;

        GrassPassStep m_Step;
        PipelineState m_PipelineState;
    };
}
