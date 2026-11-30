#pragma once

#include "Lynx/Physics/PhysicsTypes.h"
#include <glm/glm.hpp>

namespace JPH
{
    class CharacterVirtual;
}

namespace Lynx
{
    struct RigidBodyComponent
    {
        BodyType Type = BodyType::Static;
        float Mass = 1.0f;
        float Friction = 0.5f;
        float Restitution = 0.0f;
        float LinearDamping = 0.05f;
        float AngularDamping = 0.05f;
        float GravityFactor = 1.0f;

        // Continuous unless said otherwise: a body is then swept along its way in every step and
        // cannot skip what lies in it. A terrain is a surface without thickness, and a small body
        // that falls onto it is past it between two steps: a bottle 20 cm thin, dropped from 4
        // units, fell through (30 November 2026). It costs a little more per moving body, which
        // counts only with very many: those can be set to discrete. A body that never moves
        // does not care.
        MotionQuality MotionQuality = MotionQuality::Continuous;
        uint8_t Layer = CollisionLayer::Static;
        
        BodyId BodyId = INVALID_BODY;

        // TODO: Implement these!
        bool LockRotationX = false;
        bool LockRotationY = false;
        bool LockRotationZ = false;

        void LockAllRotation() { LockRotationX = true; LockRotationY = true; LockRotationZ = true; }

        RigidBodyComponent() = default;
        RigidBodyComponent(const RigidBodyComponent&) = default;
        RigidBodyComponent(BodyType type) : Type(type) {}
    };

    struct BoxColliderComponent
    {
        glm::vec3 HalfSize = { 0.5f, 0.5f, 0.5f };
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        bool IsTrigger = false;

        BoxColliderComponent() = default;
        BoxColliderComponent(const BoxColliderComponent&) = default;
    };

    struct SphereColliderComponent
    {
        float Radius = 0.5f;
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        bool IsTrigger = false;

        SphereColliderComponent() = default;
        SphereColliderComponent(const SphereColliderComponent&) = default;
    };

    struct CapsuleColliderComponent
    {
        float Radius = 0.5f;
        float HalfHeight = 0.5f;
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
        bool IsTrigger = false;

        CapsuleColliderComponent() = default;
        CapsuleColliderComponent(const CapsuleColliderComponent&) = default;
    };
    
    struct MeshColliderComponent
    {
        AssetRef<StaticMesh> Mesh;
        bool IsTrigger = false;
    };
    
    // Makes the terrain of the same entity solid: things stand on its ground and rays hit it. Needs
    // no rigid body. The ground collided with is the one that is drawn, see PhysicsSystem.
    struct TerrainColliderComponent
    {
        float Friction = 0.7f;
        float Restitution = 0.0f;
    };

    struct CharacterControllerComponent
    {
        // Shape Settings
        float CapsuleRadius = 0.4f;
        float CapsuleHalfHeight = 0.9f;
        
        // Movement Settings
        float MaxSlopeAngle = 45.0f;
        float Mass = 80.0f;
        float MaxStrength = 100.0f;
        float CharacterPadding = 0.02f;
        float StepHeight = 0.4f; // TODO: ??
        float Gravity = -20.0f;
        float AirControlFactor = 0.3f;
        uint8_t Layer = CollisionLayer::Character;
        
        // Input
        glm::vec3 DesiredVelocity{0.0f};
        
        // State
        glm::vec3 Velocity{0.0f};
        GroundState GroundState = GroundState::InAir;
        glm::vec3 GroundNormal{0.0f, 1.0f, 0.0f};
        glm::vec3 GroundVelocity{0.0f}; // Velocity of ground (moving platforms)
        
        CharacterId CharacterId = INVALID_CHARACTER;
        
        CharacterControllerComponent() = default;
        CharacterControllerComponent(const CharacterControllerComponent&) = default;
    };
}