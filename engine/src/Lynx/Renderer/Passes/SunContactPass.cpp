#include "SunContactPass.h"

#include "Lynx/Asset/Shader.h"
#include "Lynx/Renderer/GraphicsContext.h"
#include "Lynx/Renderer/Vulkan/ComputePipeline.h"
#include "Lynx/Renderer/Vulkan/GpuTexture.h"
#include "Lynx/Renderer/Vulkan/SharedBindings.h"

namespace Lynx
{
    namespace
    {
        // Has to match the numthreads of SunContact.slang: a group looks at this many pixels a side.
        constexpr uint32_t PixelsPerGroup = 8;

        // Has to match ContactConstants in SunContact.slang.
        struct ContactPushData
        {
            glm::mat4 FromScreen;
            glm::ivec2 Size;
            uint32_t DepthTexture;
            uint32_t OutputTexture;
            float Reach;
            uint32_t Steps;
            float Nearest;
            float Padding;
        };
    }

    struct SunContactPass::VulkanObjects
    {
        GraphicsContext* Context = nullptr;
        SharedBindings* Shared = nullptr;
        vk::Device Device;
        vk::Pipeline Pipeline;

        // The result, as large as the scene's picture, and its places in the tables of textures
        // and of writable pictures.
        GpuTexture Picture;
        TextureSlot Read;
        TextureSlot Write;

        // The renderer waits for the GPU before it destroys its passes, so nothing here is still in use.
        ~VulkanObjects()
        {
            if (Device)
                Device.destroyPipeline(Pipeline);
        }
    };

    SunContactPass::SunContactPass() = default;
    SunContactPass::~SunContactPass() = default;

    void SunContactPass::Init(RenderContext& ctx)
    {
        m_Vulkan = std::make_unique<VulkanObjects>();
        m_Vulkan->Context = ctx.Graphics;
        m_Vulkan->Shared = ctx.Shared;
        m_Vulkan->Device = ctx.Graphics->Device();

        m_PipelineState.SetShader("Shaders/SunContact.slang");
        m_PipelineState.Update([this](std::shared_ptr<Shader> shader) { CreatePipeline(*shader); });
    }

    void SunContactPass::CreatePipeline(const Shader& shader)
    {
        const std::shared_ptr<const ShaderProgram> program = shader.GetProgram();
        if (!program)
            return;

        // The pass and its shader are written together. If they stop agreeing, the pipeline that works is kept.
        if (!m_Vulkan->Shared->Supports(*program, "SunContact.slang", sizeof(ContactPushData)))
            return;

        const vk::Pipeline pipeline = CreateComputePipeline(m_Vulkan->Device, *program, m_Vulkan->Shared->PipelineLayout());
        if (!pipeline)
            return;

        // A reloaded shader replaces a pipeline that frames still on the GPU may be using.
        m_Vulkan->Context->Deletions().Retire([device = m_Vulkan->Device, old = m_Vulkan->Pipeline]() { device.destroyPipeline(old); });
        m_Vulkan->Pipeline = pipeline;
    }

    bool SunContactPass::Declare(const RenderContext&, const RenderData& renderData, PassResources& resources)
    {
        m_PipelineState.Update([this](std::shared_ptr<Shader> shader) { CreatePipeline(*shader); });

        // A view of raw colours shows no light, and the ray is walked in a perspective.
        const SunContactSettings& settings = renderData.SunContactShadows;
        const bool isPerspective = renderData.Projection[2][3] != 0.0f;
        const bool isWanted = settings.Enabled && (settings.Everywhere || renderData.Terrain.Grass.ChunkCount > 0);
        if (!isWanted || !isPerspective || !renderData.SceneDepth || !m_Vulkan->Pipeline || ShowsRawColours(renderData.Viewing.Mode))
            return false;

        VulkanObjects& vulkan = *m_Vulkan;
        const GpuTextureDesc& depth = renderData.SceneDepth->Desc();
        if (!vulkan.Picture || vulkan.Picture.Desc().Width != depth.Width || vulkan.Picture.Desc().Height != depth.Height)
        {
            GpuTextureDesc desc;
            desc.Width = depth.Width;
            desc.Height = depth.Height;
            desc.Format = vk::Format::eR8Unorm;
            desc.Usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
            desc.Name = "SunContact";

            // The places in the tables go before the picture they point at.
            vulkan.Read = {};
            vulkan.Write = {};
            vulkan.Picture = GpuTexture(*vulkan.Context, desc);
            vulkan.Read = TextureSlot(*vulkan.Shared, vulkan.Shared->AddTexture(vulkan.Picture.View()));
            vulkan.Write = TextureSlot(*vulkan.Shared, vulkan.Shared->AddWritableTexture(vulkan.Picture.View()), TextureTable::Writable);
        }

        resources.Sample(renderData.SceneDepth);
        resources.Write(&vulkan.Picture);
        resources.Computes = true;
        return true;
    }

    void SunContactPass::Execute(vk::CommandBuffer commands, RenderData& renderData)
    {
        VulkanObjects& vulkan = *m_Vulkan;
        const GpuTextureDesc& size = vulkan.Picture.Desc();
        const SunContactSettings& settings = renderData.SunContactShadows;

        ContactPushData push{};
        push.FromScreen = glm::inverse(renderData.ClipViewProjection);
        push.Size = { size.Width, size.Height };
        push.DepthTexture = renderData.SceneDepthIndex;
        push.OutputTexture = vulkan.Write.Index();
        push.Reach = settings.Reach;
        push.Steps = settings.Steps;
        push.Nearest = settings.Nearest;

        commands.bindPipeline(vk::PipelineBindPoint::eCompute, vulkan.Pipeline);
        vulkan.Shared->Push(commands, push);
        commands.dispatch(GroupCountFor(size.Width, PixelsPerGroup), GroupCountFor(size.Height, PixelsPerGroup), 1);

        renderData.SunContact = &vulkan.Picture;
        renderData.SunContactIndex = vulkan.Read.Index();
    }
}
