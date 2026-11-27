#include "GrassPass.h"

#include "Lynx/Asset/Shader.h"
#include "Lynx/Renderer/GraphicsContext.h"
#include "Lynx/Renderer/GrassRenderer.h"
#include "Lynx/Renderer/RenderFormats.h"
#include "Lynx/Renderer/Vulkan/ComputePipeline.h"
#include "Lynx/Renderer/Vulkan/GpuBuffer.h"
#include "Lynx/Renderer/Vulkan/GraphicsPipeline.h"
#include "Lynx/Renderer/Vulkan/SharedBindings.h"

namespace Lynx
{
    namespace
    {
        // Has to match GrowConstants in GrassGrow.slang.
        struct GrowPushData
        {
            uint64_t Frame;
        };

        // Has to match BladeConstants in GrassBlades.slang.
        struct BladePushData
        {
            uint64_t Frame;
            ViewMode Mode;
            uint32_t AmbientOcclusionTexture;
            uint32_t Rows;
            uint32_t IsFar;
            uint32_t DrawsDepthAlone;
            uint32_t SunContactTexture;
        };
    }

    struct GrassPass::VulkanObjects
    {
        GraphicsContext* Context = nullptr;
        SharedBindings* Shared = nullptr;
        vk::Device Device;
        vk::Pipeline Pipeline;

        // The renderer waits for the GPU before it destroys its passes, so nothing here is still in use.
        ~VulkanObjects()
        {
            if (Device)
                Device.destroyPipeline(Pipeline);
        }
    };

    GrassPass::GrassPass(GrassPassStep step)
        : m_Step(step)
    {
    }

    GrassPass::~GrassPass() = default;

    void GrassPass::Init(RenderContext& ctx)
    {
        m_Vulkan = std::make_unique<VulkanObjects>();
        m_Vulkan->Context = ctx.Graphics;
        m_Vulkan->Shared = ctx.Shared;
        m_Vulkan->Device = ctx.Graphics->Device();

        m_PipelineState.SetShader(m_Step == GrassPassStep::Grow ? "Shaders/GrassGrow.slang" : "Shaders/GrassBlades.slang");
        m_PipelineState.Update([this](std::shared_ptr<Shader> shader) { CreatePipeline(*shader); });
    }

    void GrassPass::CreatePipeline(const Shader& shader)
    {
        const std::shared_ptr<const ShaderProgram> program = shader.GetProgram();
        if (!program)
            return;

        // The pass and its shader are written together. If they stop agreeing, the pipeline that works is kept.
        vk::Pipeline pipeline;
        if (m_Step == GrassPassStep::Grow)
        {
            if (!m_Vulkan->Shared->Supports(*program, "GrassGrow.slang", sizeof(GrowPushData)))
                return;
            pipeline = CreateComputePipeline(m_Vulkan->Device, *program, m_Vulkan->Shared->PipelineLayout());
        }
        else
        {
            if (!m_Vulkan->Shared->Supports(*program, "GrassBlades.slang", sizeof(BladePushData)))
                return;

            // No vertex data: the shader works out where a vertex is from its index. A blade is seen from both sides.
            GraphicsPipelineDesc desc;
            desc.Program = program.get();
            desc.Layout = m_Vulkan->Shared->PipelineLayout();
            desc.CullMode = vk::CullModeFlagBits::eNone;
            desc.DepthFormat = RenderFormats::SceneDepth;
            desc.DepthTest = true;
            if (m_Step == GrassPassStep::Depth)
            {
                desc.DepthWrite = true;
                desc.UseFragmentStage = false;
            }
            else
            {
                desc.ColorFormat = RenderFormats::SceneColor;
                desc.MotionFormat = RenderFormats::SceneMotion;
                desc.DepthWrite = false;
                desc.DepthCompare = vk::CompareOp::eEqual;
            }
            pipeline = CreateGraphicsPipeline(m_Vulkan->Device, desc);
        }
        if (!pipeline)
            return;

        // A reloaded shader replaces a pipeline that frames still on the GPU may be using.
        m_Vulkan->Context->Deletions().Retire([device = m_Vulkan->Device, old = m_Vulkan->Pipeline]() { device.destroyPipeline(old); });
        m_Vulkan->Pipeline = pipeline;
    }

    bool GrassPass::Declare(const RenderContext&, const RenderData& renderData, PassResources& resources)
    {
        m_PipelineState.Update([this](std::shared_ptr<Shader> shader) { CreatePipeline(*shader); });

        // The view of the triangles' edges shows the ground bare: a meadow of edges shows nothing.
        const GrassDraws& grass = renderData.Terrain.Grass;
        if (!m_Vulkan->Pipeline || grass.ChunkCount == 0 || renderData.Viewing.Mode == ViewMode::Wireframe)
            return false;

        if (m_Step == GrassPassStep::Grow)
        {
            resources.Computes = true;
            return true;
        }

        resources.DepthTarget = renderData.SceneDepth;
        if (m_Step == GrassPassStep::Colour)
        {
            // The same light as the ground gets: the sun's shadow, and the sky.
            resources.ColorTarget = renderData.SceneColor;
            resources.MotionTarget = renderData.SceneMotion;
            for (GpuTexture* shadowMap : renderData.ShadowMaps)
                resources.Sample(shadowMap);
            if (GpuTexture* transmittance = renderData.AtmosphereTables[static_cast<size_t>(AtmosphereTable::Transmittance)])
                resources.Sample(transmittance);
            if (renderData.SkyReflection)
                resources.Sample(renderData.SkyReflection);
            if (renderData.SceneOcclusion)
                resources.Sample(renderData.SceneOcclusion);
            if (renderData.SunContact)
                resources.Sample(renderData.SunContact);
        }
        return resources.DepthTarget != nullptr;
    }

    void GrassPass::Execute(vk::CommandBuffer commands, RenderData& renderData)
    {
        const GrassDraws& grass = renderData.Terrain.Grass;
        if (m_Step == GrassPassStep::Grow)
        {
            commands.bindPipeline(vk::PipelineBindPoint::eCompute, m_Vulkan->Pipeline);
            m_Vulkan->Shared->Push(commands, GrowPushData{ grass.FrameAddress });
            commands.dispatch(grass.ChunkCount, 1, 1);
            return;
        }

        commands.bindPipeline(vk::PipelineBindPoint::eGraphics, m_Vulkan->Pipeline);
        commands.bindIndexBuffer(grass.Indices->Handle(), 0, vk::IndexType::eUint16);

        BladePushData push{};
        push.Frame = grass.FrameAddress;
        push.Mode = renderData.Viewing.Mode;
        push.AmbientOcclusionTexture = renderData.SceneOcclusionIndex;
        push.DrawsDepthAlone = m_Step == GrassPassStep::Depth ? 1 : 0;
        push.SunContactTexture = renderData.SunContactIndex;

        // The near blades, then the far ones: a draw command each, whose count the compute shader set.
        const uint32_t commandSize = sizeof(vk::DrawIndexedIndirectCommand);
        for (uint32_t isFar = 0; isFar < 2; ++isFar)
        {
            push.Rows = isFar ? GrassFarBladeRows : GrassNearBladeRows;
            push.IsFar = isFar;
            m_Vulkan->Shared->Push(commands, push);
            commands.drawIndexedIndirect(grass.Commands->Handle(), vk::DeviceSize(isFar) * commandSize, 1, commandSize);
            renderData.DrawCalls++;
        }
    }
}
