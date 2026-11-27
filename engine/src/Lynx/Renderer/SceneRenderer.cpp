#include "SceneRenderer.h"

#include "DebugRenderer.h"
#include "EditorCamera.h"
#include "GpuScene.h"
#include "Renderer.h"
#include "Lynx/Asset/StaticMesh.h"
#include "Lynx/Asset/Terrain.h"
#include "Lynx/Profiling/FrameProfiler.h"
#include "Lynx/Scene/Components/Components.h"
#include "Lynx/Scene/Components/PhysicsComponents.h"
#include "Lynx/Scene/Components/TerrainComponent.h"
#include "Lynx/Scene/Components/UIComponents.h"
#include "Lynx/Scene/Scatter.h"
#include "Lynx/Scene/Scene.h"

namespace Lynx
{
    namespace
    {
        // What the renderer keeps about a mesh entity. It lives in the scene's registry next to the
        // entity's own components, so it is found as fast as they are and goes away with the entity.
        // It is not a registered component: it is never saved, shown or copied into a played scene.
        struct MeshInstances
        {
            GpuScene::Range Range;

            // The mesh the instances were made from. Null for an entity whose mesh is not set or not loaded.
            const StaticMesh* Asset = nullptr;

            // The entity's place in the list of the mesh's users.
            size_t IndexAmongUsers = 0;
        };

        // What the renderer keeps about an entity's scattered instances (ScatterComponent), in the
        // scene's registry like MeshInstances and as little a registered component.
        struct DrawnScatter
        {
            // A patch as it was handed over, and what GpuScene::AddScatter returned for it.
            struct Patch
            {
                ScatterComponent::Patch Instances;
                uint32_t Scatter = 0;
            };
            std::map<uint64_t, Patch> Patches;

            // The kinds the patches were handed over with, without the meshes that were not loaded
            // yet, and the state of every kind's mesh then, see StateOf.
            std::vector<ScatteredKind> Kinds;
            std::vector<uint64_t> KindStates;
        };

        // Changes when a mesh is loaded or reloaded: then what was made from it is out of date.
        uint64_t StateOf(const std::shared_ptr<StaticMesh>& mesh)
        {
            if (!mesh)
                return 0;
            return (static_cast<uint64_t>(mesh->GetVersion()) << 1) | (mesh->IsLoaded() ? 1u : 0u);
        }

        int EntityId(entt::entity entity)
        {
            return static_cast<int>(entity);
        }
    }

    SceneRenderer::SceneRenderer(Renderer& renderer, FrameProfiler& profiler, std::shared_ptr<Scene> scene)
        : m_Renderer(renderer), m_Profiler(profiler), m_Scene(std::move(scene))
    {
        if (m_Scene)
            Follow(*m_Scene);
    }

    SceneRenderer::~SceneRenderer()
    {
        if (m_Scene)
            Unfollow(*m_Scene);
    }

    void SceneRenderer::SetScene(std::shared_ptr<Scene> scene)
    {
        if (m_Scene)
            Unfollow(*m_Scene);

        m_Scene = std::move(scene);
        m_ViewportDirty = true;

        if (m_Scene)
            Follow(*m_Scene);
    }

    void SceneRenderer::Follow(Scene& scene)
    {
        entt::registry& registry = scene.Reg();

        // Left over if the scene was drawn before, by instances that are long gone.
        registry.clear<MeshInstances>();
        registry.clear<DrawnScatter>();

        // Added, or given another mesh or other materials: both end in new instances.
        registry.on_construct<MeshComponent>().connect<&SceneRenderer::OnMeshAdded>(this);
        registry.on_update<MeshComponent>().connect<&SceneRenderer::OnMeshAdded>(this);
        registry.on_destroy<MeshComponent>().connect<&SceneRenderer::OnMeshRemoved>(this);
        registry.on_construct<DisabledComponent>().connect<&SceneRenderer::OnEntityDisabled>(this);
        registry.on_destroy<DisabledComponent>().connect<&SceneRenderer::OnEntityEnabled>(this);
        registry.on_destroy<MeshInstances>().connect<&SceneRenderer::OnInstancesRemoved>(this);

        // Scattered instances are replaced as a whole, so every change is one of these.
        registry.on_construct<ScatterComponent>().connect<&SceneRenderer::OnScatterChanged>(this);
        registry.on_update<ScatterComponent>().connect<&SceneRenderer::OnScatterChanged>(this);
        registry.on_destroy<ScatterComponent>().connect<&SceneRenderer::OnScatterRemoved>(this);
        registry.on_destroy<DrawnScatter>().connect<&SceneRenderer::OnDrawnScatterRemoved>(this);

        for (const entt::entity entity : registry.view<MeshComponent>(entt::exclude<DisabledComponent>))
            m_PendingEntities.push_back(entity);
        for (const entt::entity entity : registry.view<ScatterComponent>())
            m_PendingScatter.push_back(entity);

        // Everything in the scene is new to the renderer, so what moved before now does not matter.
        scene.ClearMovedEntities();
    }

    void SceneRenderer::Unfollow(Scene& scene)
    {
        entt::registry& registry = scene.Reg();
        registry.on_construct<MeshComponent>().disconnect(this);
        registry.on_update<MeshComponent>().disconnect(this);
        registry.on_destroy<MeshComponent>().disconnect(this);
        registry.on_construct<DisabledComponent>().disconnect(this);
        registry.on_destroy<DisabledComponent>().disconnect(this);
        registry.on_destroy<MeshInstances>().disconnect(this);
        registry.on_construct<ScatterComponent>().disconnect(this);
        registry.on_update<ScatterComponent>().disconnect(this);
        registry.on_destroy<ScatterComponent>().disconnect(this);
        registry.on_destroy<DrawnScatter>().disconnect(this);
        m_PendingScatter.clear();

        m_Renderer.GetGpuScene().Clear();
        m_Renderer.ResetHistory();
        m_MeshUses.clear();
        m_PendingEntities.clear();
    }

    void SceneRenderer::OnMeshAdded(entt::registry&, entt::entity entity)
    {
        m_PendingEntities.push_back(entity);
    }

    void SceneRenderer::OnMeshRemoved(entt::registry& registry, entt::entity entity)
    {
        registry.remove<MeshInstances>(entity);
    }

    void SceneRenderer::OnScatterChanged(entt::registry&, entt::entity entity)
    {
        m_PendingScatter.push_back(entity);
    }

    void SceneRenderer::OnScatterRemoved(entt::registry& registry, entt::entity entity)
    {
        registry.remove<DrawnScatter>(entity);
    }

    void SceneRenderer::OnDrawnScatterRemoved(entt::registry& registry, entt::entity entity)
    {
        for (const auto& [number, patch] : registry.get<DrawnScatter>(entity).Patches)
            m_Renderer.GetGpuScene().RemoveScatter(patch.Scatter);
    }

    void SceneRenderer::OnEntityEnabled(entt::registry&, entt::entity entity)
    {
        m_PendingEntities.push_back(entity);
    }

    void SceneRenderer::OnEntityDisabled(entt::registry& registry, entt::entity entity)
    {
        registry.remove<MeshInstances>(entity);
    }

    void SceneRenderer::OnInstancesRemoved(entt::registry& registry, entt::entity entity)
    {
        const MeshInstances& instances = registry.get<MeshInstances>(entity);
        m_Renderer.GetGpuScene().Remove(instances.Range);

        const auto use = m_MeshUses.find(instances.Asset);
        if (use == m_MeshUses.end())
            return;

        // The last user takes the place of the one that leaves.
        std::vector<entt::entity>& users = use->second.Users;
        const entt::entity last = users.back();
        users[instances.IndexAmongUsers] = last;
        users.pop_back();
        if (last != entity)
            registry.get<MeshInstances>(last).IndexAmongUsers = instances.IndexAmongUsers;

        if (users.empty())
            m_MeshUses.erase(use);
    }

    void SceneRenderer::AddInstances(entt::entity entity, bool isEditor, float physicsAlpha)
    {
        entt::registry& registry = m_Scene->Reg();
        if (!registry.valid(entity) || registry.all_of<MeshInstances>(entity) || registry.all_of<DisabledComponent>(entity))
            return;

        const MeshComponent* meshComponent = registry.try_get<MeshComponent>(entity);
        const TransformComponent* transform = registry.try_get<TransformComponent>(entity);
        if (!meshComponent || !transform)
            return;

        // An entity without a mesh gets the component too, with nothing in it.
        MeshInstances instances;
        if (std::shared_ptr<StaticMesh> mesh = meshComponent->GetMesh().Get())
        {
            // A character moves in physics steps, which are fewer than frames, so it is drawn between its last two poses.
            const bool isInterpolated = !isEditor && registry.all_of<CharacterControllerComponent>(entity);
            const glm::mat4 matrix = isInterpolated ? transform->GetPhysicsInterpolatedTransform(physicsAlpha) : transform->GetWorldMatrix();

            m_GivenMaterials.clear();
            for (const AssetRef<Material>& material : meshComponent->GetMaterials())
                m_GivenMaterials.push_back(material.Get());

            instances.Asset = mesh.get();
            instances.Range = m_Renderer.GetGpuScene().Add(mesh, m_GivenMaterials, matrix, EntityId(entity));

            MeshUse& use = m_MeshUses[mesh.get()];
            if (!use.Mesh)
            {
                use.Mesh = mesh;
                use.Version = mesh->GetVersion();
            }
            instances.IndexAmongUsers = use.Users.size();
            use.Users.push_back(entity);
        }

        registry.emplace<MeshInstances>(entity, instances);
    }

    void SceneRenderer::SyncMeshes(bool isEditor, float physicsAlpha)
    {
        entt::registry& registry = m_Scene->Reg();
        GpuScene& gpuScene = m_Renderer.GetGpuScene();

        // A mesh that was loaded or reloaded since its instances were made: they are made anew.
        for (auto& [asset, use] : m_MeshUses)
        {
            if (use.Version == use.Mesh->GetVersion())
                continue;

            use.Version = use.Mesh->GetVersion();
            m_PendingEntities.insert(m_PendingEntities.end(), use.Users.begin(), use.Users.end());
        }

        // Pending entities get their instances, in place of the ones they had.
        std::vector<entt::entity> pending = std::move(m_PendingEntities);
        m_PendingEntities.clear();
        for (const entt::entity entity : pending)
        {
            if (registry.valid(entity))
                registry.remove<MeshInstances>(entity);
        }
        for (const entt::entity entity : pending)
            AddInstances(entity, isEditor, physicsAlpha);

        // The scene says which entities moved. Only their instances are written again.
        for (const entt::entity entity : m_Scene->GetMovedEntities())
        {
            if (!registry.valid(entity))
                continue;

            if (const MeshInstances* instances = registry.try_get<MeshInstances>(entity); instances && instances->Range.Count > 0)
                gpuScene.SetTransform(instances->Range, registry.get<TransformComponent>(entity).GetWorldMatrix());
        }
        m_Scene->ClearMovedEntities();

        if (isEditor)
            return;

        // A character is drawn between its last two physics poses, which is a new place in every frame.
        const auto characters = registry.view<TransformComponent, CharacterControllerComponent, MeshInstances>();
        for (const entt::entity entity : characters)
        {
            const MeshInstances& instances = characters.get<MeshInstances>(entity);
            if (instances.Range.Count > 0)
                gpuScene.SetTransform(instances.Range, characters.get<TransformComponent>(entity).GetPhysicsInterpolatedTransform(physicsAlpha));
        }
    }

    void SceneRenderer::SyncScatter()
    {
        entt::registry& registry = m_Scene->Reg();

        // A kind whose mesh was loaded or reloaded since: the instances are handed over again.
        const auto drawn = registry.view<ScatterComponent, DrawnScatter>();
        for (const entt::entity entity : drawn)
        {
            const ScatterComponent& scatter = drawn.get<ScatterComponent>(entity);
            const DrawnScatter& state = drawn.get<DrawnScatter>(entity);
            for (size_t kind = 0; kind < scatter.Kinds.size() && kind < state.KindStates.size(); ++kind)
            {
                if (StateOf(scatter.Kinds[kind].Mesh) != state.KindStates[kind])
                {
                    m_PendingScatter.push_back(entity);
                    break;
                }
            }
        }

        std::vector<entt::entity> pending = std::move(m_PendingScatter);
        m_PendingScatter.clear();
        GpuScene& gpuScene = m_Renderer.GetGpuScene();
        for (const entt::entity entity : pending)
        {
            if (!registry.valid(entity))
                continue;

            const ScatterComponent* scatter = registry.try_get<ScatterComponent>(entity);
            if (!scatter)
            {
                registry.remove<DrawnScatter>(entity);
                continue;
            }

            // A kind whose mesh is still being loaded is left out until it is there.
            std::vector<ScatteredKind> kinds;
            std::vector<uint64_t> kindStates;
            for (const ScatteredKind& kind : scatter->Kinds)
            {
                const bool isLoaded = kind.Mesh && kind.Mesh->IsLoaded();
                kinds.push_back({ isLoaded ? kind.Mesh : nullptr, kind.FarthestDistance });
                kindStates.push_back(StateOf(kind.Mesh));
            }

            // With other kinds, no patch that is drawn is still right. Otherwise only the patches
            // that came, went or were replaced are touched.
            DrawnScatter& drawn = registry.get_or_emplace<DrawnScatter>(entity);
            const bool hasSameKinds = drawn.Kinds == kinds && drawn.KindStates == kindStates;
            std::vector<uint32_t> gone;
            for (auto patch = drawn.Patches.begin(); patch != drawn.Patches.end();)
            {
                const auto wanted = scatter->Patches.find(patch->first);
                if (hasSameKinds && wanted != scatter->Patches.end() && wanted->second == patch->second.Instances)
                {
                    ++patch;
                    continue;
                }
                gone.push_back(patch->second.Scatter);
                patch = drawn.Patches.erase(patch);
            }

            // The new ones first: a kind that old and new share then keeps what it holds on the GPU.
            for (const auto& [number, instances] : scatter->Patches)
            {
                if (instances && !drawn.Patches.contains(number))
                    drawn.Patches[number] = { instances, gpuScene.AddScatter(kinds, *instances) };
            }
            for (const uint32_t scatterSet : gone)
                gpuScene.RemoveScatter(scatterSet);

            drawn.Kinds = std::move(kinds);
            drawn.KindStates = std::move(kindStates);
        }
    }

    void SceneRenderer::SetViewportSize(uint32_t width, uint32_t height)
    {
        if (m_ViewportWidth != width || m_ViewportHeight != height)
        {
            m_ViewportWidth = width;
            m_ViewportHeight = height;
            m_ViewportDirty = true;
        }
    }

    void SceneRenderer::RenderEditor(EditorCamera& camera, float deltaTime)
    {
        if (!m_Scene)
            return;

        if (m_ViewportDirty)
            camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
        m_ViewportDirty = false;

        Extract(camera.GetView(), camera.GetProjection(), camera.GetPosition(), deltaTime, true, 0.0f);
        m_Renderer.RenderScene(m_Extracted);
    }

    void SceneRenderer::RenderRuntime(float deltaTime, float physicsAlpha)
    {
        if (!m_Scene)
            return;

        auto& registry = m_Scene->Reg();
        const auto cameras = registry.view<TransformComponent, CameraComponent>();
        for (auto entity : cameras)
        {
            auto [transform, camera] = cameras.get<TransformComponent, CameraComponent>(entity);
            if (!camera.Primary)
                continue;

            if (!camera.FixedAspectRatio && m_ViewportDirty)
                camera.Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
            m_ViewportDirty = false;

            // TODO: Take a look at this whole physics interpolated transform thing in the future...
            // The camera's pose between the last two physics steps, through every parent it is attached to.
            glm::mat4 worldMatrix = transform.GetPhysicsInterpolatedTransform(physicsAlpha);
            entt::entity current = entity;
            while (registry.all_of<RelationshipComponent>(current))
            {
                const entt::entity parent = registry.get<RelationshipComponent>(current).Parent;
                if (parent == entt::null)
                    break;

                current = parent;
                if (const TransformComponent* parentTransform = registry.try_get<TransformComponent>(current))
                    worldMatrix = parentTransform->GetPhysicsInterpolatedTransform(physicsAlpha) * worldMatrix;
            }

            Extract(glm::inverse(worldMatrix), camera.Camera.GetProjection(), transform.GetTranslation(), deltaTime, false, physicsAlpha);
            m_Renderer.RenderScene(m_Extracted);
            return;
        }
    }

    void SceneRenderer::Extract(const glm::mat4& view, const glm::mat4& projection, const glm::vec3& cameraPosition, float deltaTime, bool isEditor, float physicsAlpha)
    {
        ProfileScope extractScope(m_Profiler, "Extract");
        auto& registry = m_Scene->Reg();

        m_Extracted.Clear();
        m_Extracted.View = view;
        m_Extracted.Projection = projection;
        m_Extracted.CameraPosition = cameraPosition;
        m_Extracted.IsEditorView = isEditor;
        m_Extracted.Viewing = m_Viewing;
        m_Extracted.DeltaTime = deltaTime;
        m_Extracted.PreviousWindTime = static_cast<float>(m_WindTime);
        m_WindTime += deltaTime;
        m_Extracted.WindTime = static_cast<float>(m_WindTime);

        // The first enabled sun lights the scene. Without one, the defaults of ExtractedScene apply.
        const ExtractedScene defaults;
        m_Extracted.SunDirection = defaults.SunDirection;
        m_Extracted.SunColor = defaults.SunColor;
        m_Extracted.SunIntensity = defaults.SunIntensity;
        m_Extracted.SunAngularSize = defaults.SunAngularSize;

        const auto suns = registry.view<TransformComponent, DirectionalLightComponent>(entt::exclude<DisabledComponent>);
        for (auto entity : suns)
        {
            auto [transform, light] = suns.get<TransformComponent, DirectionalLightComponent>(entity);
            m_Extracted.SunDirection = glm::rotate(transform.GetRotation(), glm::vec3(0.0f, 0.0f, -1.0f));
            m_Extracted.SunColor = light.Color;
            m_Extracted.SunIntensity = light.Intensity;
            m_Extracted.SunAngularSize = light.AngularSize;
            break;
        }

        // The same for the air: the first enabled one, or the Earth's.
        m_Extracted.Atmosphere = defaults.Atmosphere;
        const auto atmospheres = registry.view<AtmosphereSettings>(entt::exclude<DisabledComponent>);
        for (auto entity : atmospheres)
        {
            m_Extracted.Atmosphere = atmospheres.get<AtmosphereSettings>(entity);
            break;
        }

        // Every terrain, where its entity stands in the world.
        const auto terrains = registry.view<TransformComponent, TerrainComponent>(entt::exclude<DisabledComponent>);
        for (auto entity : terrains)
        {
            auto [transform, terrain] = terrains.get<TransformComponent, TerrainComponent>(entity);
            if (std::shared_ptr<Terrain> asset = terrain.Terrain.Get())
                m_Extracted.Terrains.push_back({ std::move(asset), glm::vec3(transform.GetWorldMatrix()[3]) });
        }

        // And for the wind.
        m_Extracted.Wind = defaults.Wind;
        const auto winds = registry.view<WindSettings>(entt::exclude<DisabledComponent>);
        for (auto entity : winds)
        {
            m_Extracted.Wind = winds.get<WindSettings>(entity);
            break;
        }

        // And for the exposure.
        m_Extracted.Exposure = defaults.Exposure;
        const auto exposures = registry.view<ExposureSettings>(entt::exclude<DisabledComponent>);
        for (auto entity : exposures)
        {
            m_Extracted.Exposure = exposures.get<ExposureSettings>(entity);
            break;
        }

        SyncMeshes(isEditor, physicsAlpha);
        SyncScatter();

        if (m_Renderer.GetShowColliders())
            DrawColliders(cameraPosition);
        m_Extracted.DebugLines = DebugRenderer::GetLines();

        m_Scene->GetParticleSystem()->Extract(*m_Scene, cameraPosition, m_Extracted.Particles);

        for (auto entity : registry.view<UICanvasComponent>())
        {
            if (const std::shared_ptr<UICanvas>& canvas = registry.get<UICanvasComponent>(entity).Canvas)
                m_Extracted.Canvases.push_back(canvas);
        }
    }

    void SceneRenderer::DrawColliders(const glm::vec3& cameraPosition)
    {
        auto& registry = m_Scene->Reg();
        const glm::vec4 color = { 0.0f, 1.0f, 0.0f, 1.0f };

        const auto boxes = registry.view<TransformComponent, BoxColliderComponent>();
        for (auto entity : boxes)
        {
            auto [transform, collider] = boxes.get<TransformComponent, BoxColliderComponent>(entity);
            const glm::vec3 position = transform.GetTranslation() + transform.GetRotation() * collider.Offset;
            const glm::mat4 colliderTransform = glm::translate(glm::mat4(1.0f), position)
                * glm::toMat4(transform.GetRotation())
                * glm::scale(glm::mat4(1.0f), collider.HalfSize * 2.0f);

            DebugRenderer::DrawBox(colliderTransform, color);
        }

        const auto spheres = registry.view<TransformComponent, SphereColliderComponent>();
        for (auto entity : spheres)
        {
            auto [transform, collider] = spheres.get<TransformComponent, SphereColliderComponent>(entity);
            DebugRenderer::DrawSphere(transform.GetTranslation() + transform.GetRotation() * collider.Offset, collider.Radius, color);
        }

        const auto capsules = registry.view<TransformComponent, CapsuleColliderComponent>();
        for (auto entity : capsules)
        {
            auto [transform, collider] = capsules.get<TransformComponent, CapsuleColliderComponent>(entity);
            DebugRenderer::DrawCapsule(transform.GetTranslation() + transform.GetRotation() * collider.Offset, collider.Radius, collider.HalfHeight, transform.GetRotation(), color);
        }

        const auto characters = registry.view<TransformComponent, CharacterControllerComponent>();
        for (auto entity : characters)
        {
            auto [transform, character] = characters.get<TransformComponent, CharacterControllerComponent>(entity);
            DebugRenderer::DrawCapsule(transform.GetTranslation(), character.CapsuleRadius, character.CapsuleHalfHeight, transform.GetRotation(), color);
        }

        // A terrain's collider is far too many triangles to draw: only those around the camera, which
        // is where one looks whether the ground that is walked on is the ground that is seen.
        constexpr int32_t quadsAround = 24;
        const auto terrains = registry.view<TransformComponent, TerrainComponent, TerrainColliderComponent>();
        for (auto entity : terrains)
        {
            auto [transform, terrain, collider] = terrains.get<TransformComponent, TerrainComponent, TerrainColliderComponent>(entity);
            const std::shared_ptr<Terrain> asset = terrain.Terrain.Get();
            if (!asset || asset->GetTilesPerSide() == 0)
                continue;

            const glm::vec3 origin(transform.GetWorldMatrix()[3]);
            const float spacing = asset->GetSpacing();
            const int32_t last = static_cast<int32_t>(asset->GetResolution()) - 1;
            const int32_t middleX = static_cast<int32_t>((cameraPosition.x - origin.x) / spacing);
            const int32_t middleZ = static_cast<int32_t>((cameraPosition.z - origin.z) / spacing);
            const auto corner = [&](int32_t x, int32_t z)
            {
                return origin + glm::vec3(static_cast<float>(x) * spacing, asset->GetHeightAt(static_cast<uint32_t>(x), static_cast<uint32_t>(z)), static_cast<float>(z) * spacing);
            };

            for (int32_t z = std::max(middleZ - quadsAround, 0); z < std::min(middleZ + quadsAround, last); ++z)
            {
                for (int32_t x = std::max(middleX - quadsAround, 0); x < std::min(middleX + quadsAround, last); ++x)
                {
                    DebugRenderer::DrawLine(corner(x, z), corner(x + 1, z), color);
                    DebugRenderer::DrawLine(corner(x, z), corner(x, z + 1), color);
                    DebugRenderer::DrawLine(corner(x, z), corner(x + 1, z + 1), color);
                }
            }
        }
    }
}
