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

        // Has to match SmoothConstants in SunContactSmooth.slang.
        struct SmoothPushData
        {
            glm::ivec2 Size;
            uint32_t DepthTexture;
            uint32_t FoundTexture;
            uint32_t OutputTexture;
            uint32_t Padding;
        };
    }

    struct SunContactPictures
    {
        struct Picture
        {
            GpuTexture Texture;
            TextureSlot Read;
            TextureSlot Write;
        };

        // What was found, all or nothing, and the same smoothed, each as large as the scene's picture.
        Picture Found;
        Picture Smoothed;

        // Set by the first step in a frame that looks for these shadows: the second then smooths them.
        bool IsFound = false;
    };

    std::shared_ptr<SunContactPictures> SunContactPass::MakePictures()
    {
        return std::make_shared<SunContactPictures>();
    }

    struct SunContactPass::VulkanObjects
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

    SunContactPass::SunContactPass(SunContactStep step, std::shared_ptr<SunContactPictures> pictures)
        : m_Step(step), m_Pictures(std::move(pictures))
    {
    }

    SunContactPass::~SunContactPass() = default;

    void SunContactPass::Init(RenderContext& ctx)
    {
        m_Vulkan = std::make_unique<VulkanObjects>();
        m_Vulkan->Context = ctx.Graphics;
        m_Vulkan->Shared = ctx.Shared;
        m_Vulkan->Device = ctx.Graphics->Device();

        m_PipelineState.SetShader(m_Step == SunContactStep::Find ? "Shaders/SunContact.slang" : "Shaders/SunContactSmooth.slang");
        m_PipelineState.Update([this](std::shared_ptr<Shader> shader) { CreatePipeline(*shader); });
    }

    void SunContactPass::CreatePipeline(const Shader& shader)
    {
        const std::shared_ptr<const ShaderProgram> program = shader.GetProgram();
        if (!program)
            return;

        // The pass and its shader are written together. If they stop agreeing, the pipeline that works is kept.
        const bool isSupported = m_Step == SunContactStep::Find
            ? m_Vulkan->Shared->Supports(*program, "SunContact.slang", sizeof(ContactPushData))
            : m_Vulkan->Shared->Supports(*program, "SunContactSmooth.slang", sizeof(SmoothPushData));
        if (!isSupported)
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

        VulkanObjects& vulkan = *m_Vulkan;
        SunContactPictures& pictures = *m_Pictures;
        if (m_Step == SunContactStep::Smooth)
        {
            if (!pictures.IsFound || !renderData.SunContactShadows.Smooths || !vulkan.Pipeline || !renderData.SceneDepth)
                return false;

            resources.Sample(renderData.SceneDepth);
            resources.Sample(&pictures.Found.Texture);
            resources.Write(&pictures.Smoothed.Texture);
            resources.Computes = true;
            return true;
        }

        // A view of raw colours shows no light, and the ray is walked in a perspective.
        pictures.IsFound = false;
        const SunContactSettings& settings = renderData.SunContactShadows;
        const bool isPerspective = renderData.Projection[2][3] != 0.0f;
        const bool isWanted = settings.Enabled && (settings.Everywhere || renderData.Terrain.Grass.ChunkCount > 0);
        if (!isWanted || !isPerspective || !renderData.SceneDepth || !vulkan.Pipeline || ShowsRawColours(renderData.Viewing.Mode))
            return false;

        const GpuTextureDesc& depth = renderData.SceneDepth->Desc();
        const auto make = [&](SunContactPictures::Picture& picture, const char* name)
        {
            GpuTextureDesc desc;
            desc.Width = depth.Width;
            desc.Height = depth.Height;
            desc.Format = vk::Format::eR8Unorm;
            desc.Usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
            desc.Name = name;

            // The places in the tables go before the picture they point at.
            picture.Read = {};
            picture.Write = {};
            picture.Texture = GpuTexture(*vulkan.Context, desc);
            picture.Read = TextureSlot(*vulkan.Shared, vulkan.Shared->AddTexture(picture.Texture.View()));
            picture.Write = TextureSlot(*vulkan.Shared, vulkan.Shared->AddWritableTexture(picture.Texture.View()), TextureTable::Writable);
        };
        if (!pictures.Found.Texture || pictures.Found.Texture.Desc().Width != depth.Width || pictures.Found.Texture.Desc().Height != depth.Height)
        {
            make(pictures.Found, "SunContactFound");
            make(pictures.Smoothed, "SunContact");
        }

        resources.Sample(renderData.SceneDepth);
        resources.Write(&pictures.Found.Texture);
        resources.Computes = true;
        pictures.IsFound = true;
        return true;
    }

    void SunContactPass::Execute(vk::CommandBuffer commands, RenderData& renderData)
    {
        VulkanObjects& vulkan = *m_Vulkan;
        SunContactPictures& pictures = *m_Pictures;
        const GpuTextureDesc& size = pictures.Found.Texture.Desc();
        commands.bindPipeline(vk::PipelineBindPoint::eCompute, vulkan.Pipeline);

        if (m_Step == SunContactStep::Find)
        {
            const SunContactSettings& settings = renderData.SunContactShadows;
            ContactPushData push{};
            push.FromScreen = glm::inverse(renderData.ClipViewProjection);
            push.Size = { size.Width, size.Height };
            push.DepthTexture = renderData.SceneDepthIndex;
            push.OutputTexture = pictures.Found.Write.Index();
            push.Reach = settings.Reach;
            push.Steps = settings.Steps;
            push.Nearest = settings.Nearest;
            vulkan.Shared->Push(commands, push);

            // What the frame uses, unless the second step smooths it.
            renderData.SunContact = &pictures.Found.Texture;
            renderData.SunContactIndex = pictures.Found.Read.Index();
        }
        else
        {
            SmoothPushData push{};
            push.Size = { size.Width, size.Height };
            push.DepthTexture = renderData.SceneDepthIndex;
            push.FoundTexture = pictures.Found.Read.Index();
            push.OutputTexture = pictures.Smoothed.Write.Index();
            vulkan.Shared->Push(commands, push);

            renderData.SunContact = &pictures.Smoothed.Texture;
            renderData.SunContactIndex = pictures.Smoothed.Read.Index();
        }

        commands.dispatch(GroupCountFor(size.Width, PixelsPerGroup), GroupCountFor(size.Height, PixelsPerGroup), 1);
    }
}
