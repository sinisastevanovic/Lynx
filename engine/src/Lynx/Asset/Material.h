#pragma once
#include "Asset.h"
#include <glm/glm.hpp>

namespace Lynx
{
    enum class AlphaMode { Opaque, Mask, Translucent, Additive };
    
    class LX_API Material : public Asset
    {
    public:
        Material(const std::string& filepath);
        Material();
        ~Material() = default;

        static AssetType GetStaticType() { return AssetType::Material; }
        virtual AssetType GetType() const override { return GetStaticType(); }

        bool DependsOn(AssetHandle handle) const override;

        glm::vec4 AlbedoColor = { 1.0f, 1.0f, 1.0f, 1.0f };
        float Metallic = 0.0f;
        float Roughness = 0.5f;
        glm::vec3 EmissiveColor = { 0.0f, 0.0f, 0.0f };
        float EmissiveStrength = 0.0f;
        AlphaMode Mode = AlphaMode::Opaque;
        float AlphaCutoff = 0.5f;

        // Seen from both sides, like a leaf or a sheet of cloth. Otherwise the side that faces away is not drawn.
        bool TwoSided = false;

        // How strongly the red channel of the metallic-roughness picture keeps the light of the sky
        // out of the surface's own cracks and grooves, from 0 to 1 (an occlusion map, baked from the
        // shape the surface was scanned or modelled with). Zero for a picture whose red holds no
        // such thing, which nothing can tell from the picture: a model file says so, or a person.
        // It is a number of the material because there is no material system yet. With one, a kind
        // of material would say what each channel of each of its pictures holds, and this goes.
        float Occlusion = 0.0f;

        glm::vec2 Tiling = { 1.0f, 1.0f };

        AssetHandle AlbedoTexture = AssetHandle::Null();
        AssetHandle NormalMap = AssetHandle::Null();
        AssetHandle MetallicRoughnessTexture = AssetHandle::Null();
        AssetHandle EmissiveTexture = AssetHandle::Null();
        AssetHandle OcclusionTexture = AssetHandle::Null();

        bool UseNormalMap = false;

        virtual bool Reload() override;

    protected:
        virtual bool LoadSourceData() override;
    };

}
