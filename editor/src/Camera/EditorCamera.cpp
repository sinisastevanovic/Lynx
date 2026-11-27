#include "EditorCamera.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace Lynx
{
    namespace
    {
        // The angle the view covers from top to bottom, in degrees, and where it begins. Drawing has
        // no far plane: this one only says beyond what distance nothing is drawn.
        constexpr float FieldOfView = 60.0f;
        constexpr float NearPlane = 0.1f;
        constexpr float FarPlane = 20000.0f;

        // How far a pixel of mouse movement turns the camera, in radians.
        constexpr float TurnPerPixel = 0.0025f;

        // Straight up and straight down are left out, where left and right lose their meaning.
        constexpr float SteepestPitch = 1.553f;

        constexpr float SlowestSpeed = 0.1f;
        constexpr float FastestSpeed = 2000.0f;

        // A notch of the wheel changes the speed by this factor, and Shift flies this many times faster.
        constexpr float SpeedPerNotch = 1.2f;
        constexpr float FastFactor = 4.0f;

        // The camera reaches its speed and comes to rest over about this many seconds: at once feels
        // like a machine, and longer feels like ice.
        constexpr float TimeToSpeed = 0.06f;

        // A notch of the wheel moves the camera as far as it flies in this many seconds.
        constexpr float SecondsPerNotch = 0.35f;

        // The nearest the camera goes to the point it circles.
        constexpr float NearestPivot = 0.1f;

        // How much a pixel of mouse movement changes the distance to that point, as a share of it.
        constexpr float DollyPerPixel = 0.005f;
    }

    EditorCamera::EditorCamera()
    {
        UpdateProjection();
        UpdateView();
    }

    void EditorCamera::SetViewportSize(float width, float height)
    {
        if (width <= 0.0f || height <= 0.0f || (width == m_ViewportWidth && height == m_ViewportHeight))
            return;

        m_ViewportWidth = width;
        m_ViewportHeight = height;
        UpdateProjection();
    }

    void EditorCamera::SetSpeed(float speed)
    {
        m_Speed = std::clamp(speed, SlowestSpeed, FastestSpeed);
    }

    EditorCamera::Steering EditorCamera::BegunBy(const EditorCameraInput& input) const
    {
        if (!input.CanBegin)
            return Steering::None;

        if (input.IsAltDown)
        {
            if (input.IsLeftButtonDown)
                return Steering::Orbit;
            if (input.IsRightButtonDown)
                return Steering::Dolly;
        }
        if (input.IsRightButtonDown)
            return Steering::Fly;
        if (input.IsMiddleButtonDown)
            return Steering::Pan;
        return Steering::None;
    }

    bool EditorCamera::IsStillHeld(const EditorCameraInput& input) const
    {
        switch (m_Steering)
        {
            case Steering::Fly:
            case Steering::Dolly: return input.IsRightButtonDown;
            case Steering::Pan: return input.IsMiddleButtonDown;
            case Steering::Orbit: return input.IsLeftButtonDown;
            case Steering::None: return false;
        }
        return false;
    }

    void EditorCamera::Turn(const glm::vec2& mouse)
    {
        m_Yaw -= mouse.x * TurnPerPixel;
        m_Pitch = std::clamp(m_Pitch - mouse.y * TurnPerPixel, -SteepestPitch, SteepestPitch);
    }

    void EditorCamera::Update(const EditorCameraInput& input)
    {
        // The frame a button goes down only begins the steering: the mouse is taken hold of with
        // it, and what it reports in that frame is not movement.
        glm::vec2 mouse = input.MouseDelta;
        if (m_Steering == Steering::None)
        {
            m_Steering = BegunBy(input);
            mouse = glm::vec2(0.0f);
        }
        else if (!IsStillHeld(input))
        {
            m_Steering = Steering::None;
        }

        glm::vec3 wanted(0.0f);
        switch (m_Steering)
        {
            case Steering::Fly:
            {
                Turn(mouse);
                if (input.Wheel != 0.0f)
                    SetSpeed(m_Speed * std::pow(SpeedPerNotch, input.Wheel));

                // Up and down are the world's, as in Unreal: a camera that looks at the ground
                // still rises on E.
                const glm::vec3 direction = Right() * input.Move.x + glm::vec3(0.0f, 1.0f, 0.0f) * input.Move.y + Forward() * input.Move.z;
                if (glm::dot(direction, direction) > 0.0f)
                    wanted = glm::normalize(direction) * (m_Speed * (input.IsShiftDown ? FastFactor : 1.0f));
                break;
            }
            case Steering::Pan:
            {
                // The point ahead of the camera stays under the mouse.
                const float unitsPerPixel = 2.0f * m_PivotDistance * std::tan(glm::radians(FieldOfView) * 0.5f) / m_ViewportHeight;
                m_Position += (Up() * mouse.y - Right() * mouse.x) * unitsPerPixel;
                break;
            }
            case Steering::Orbit:
            {
                const glm::vec3 pivot = m_Position + Forward() * m_PivotDistance;
                Turn(mouse);
                m_Position = pivot - Forward() * m_PivotDistance;
                break;
            }
            case Steering::Dolly:
            {
                const glm::vec3 pivot = m_Position + Forward() * m_PivotDistance;
                m_PivotDistance = std::max(m_PivotDistance * std::exp((mouse.y - mouse.x) * DollyPerPixel), NearestPivot);
                m_Position = pivot - Forward() * m_PivotDistance;
                break;
            }
            case Steering::None:
            {
                // The same step at any place: the wheel never slows down near something.
                if (input.CanBegin && input.Wheel != 0.0f)
                    m_Position += Forward() * (input.Wheel * m_Speed * SecondsPerNotch);
                break;
            }
        }

        // Towards the wanted speed by the same share of what is missing in the same time, whatever
        // the length of a frame.
        const float reached = 1.0f - std::exp(-input.DeltaTime / TimeToSpeed);
        m_Velocity += (wanted - m_Velocity) * reached;
        m_Position += m_Velocity * input.DeltaTime;

        UpdateView();
    }

    void EditorCamera::Focus(const glm::vec3& centre, float radius)
    {
        // Far enough for the sphere to fit between the top and the bottom of the view, and a little more.
        m_PivotDistance = std::max(radius / std::sin(glm::radians(FieldOfView) * 0.5f) * 1.2f, NearestPivot);
        m_Position = centre - Forward() * m_PivotDistance;
        m_Velocity = glm::vec3(0.0f);
        UpdateView();
    }

    void EditorCamera::UpdateProjection()
    {
        m_Projection = glm::perspective(glm::radians(FieldOfView), m_ViewportWidth / m_ViewportHeight, NearPlane, FarPlane);
    }

    void EditorCamera::UpdateView()
    {
        m_ViewMatrix = glm::inverse(glm::translate(glm::mat4(1.0f), m_Position) * glm::mat4_cast(Orientation()));
    }

    glm::quat EditorCamera::Orientation() const
    {
        return glm::angleAxis(m_Yaw, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(m_Pitch, glm::vec3(1.0f, 0.0f, 0.0f));
    }

    glm::vec3 EditorCamera::Forward() const
    {
        return Orientation() * glm::vec3(0.0f, 0.0f, -1.0f);
    }

    glm::vec3 EditorCamera::Right() const
    {
        return Orientation() * glm::vec3(1.0f, 0.0f, 0.0f);
    }

    glm::vec3 EditorCamera::Up() const
    {
        return Orientation() * glm::vec3(0.0f, 1.0f, 0.0f);
    }
}
