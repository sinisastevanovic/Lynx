#include "EditorCamera.h"

#include <glm/gtc/matrix_transform.hpp>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/quaternion.hpp>

#include <algorithm>

namespace Lynx
{
    namespace
    {
        constexpr float MouseScale = 0.003f;
        constexpr float RotationSpeed = 0.8f;
    }

    EditorCamera::EditorCamera()
    {
        UpdateProjection();
        UpdateView();
    }

    void EditorCamera::UpdateProjection()
    {
        m_Projection = glm::perspective(glm::radians(m_FOV), m_ViewportWidth / m_ViewportHeight, m_NearClip, m_FarClip);
    }

    void EditorCamera::UpdateView()
    {
        m_Position = m_FocalPoint - GetForwardDirection() * m_Distance;
        m_ViewMatrix = glm::inverse(glm::translate(glm::mat4(1.0f), m_Position) * glm::toMat4(GetOrientation()));
    }

    std::pair<float, float> EditorCamera::PanSpeed() const
    {
        const float x = std::min(m_ViewportWidth / 1000.0f, 2.4f);
        const float y = std::min(m_ViewportHeight / 1000.0f, 2.4f);
        return { 0.0366f * (x * x) - 0.1778f * x + 0.3021f, 0.0366f * (y * y) - 0.1778f * y + 0.3021f };
    }

    float EditorCamera::ZoomSpeed() const
    {
        const float distance = std::max(m_Distance * 0.2f, 0.0f);
        return std::min(distance * distance, 100.0f);
    }

    void EditorCamera::Update(const EditorCameraInput& input)
    {
        const glm::vec2 delta = input.MouseDelta * MouseScale;
        if (input.IsMiddleButtonDown)
        {
            if (input.IsShiftDown)
                MousePan(delta);
            else if (input.IsControlDown)
                MouseZoom(delta.y);
            else
                MouseRotate(delta);
        }
        if (input.Wheel != 0.0f)
            MouseZoom(input.Wheel * 0.1f);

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

    void EditorCamera::MousePan(const glm::vec2& delta)
    {
        const auto [xSpeed, ySpeed] = PanSpeed();
        m_FocalPoint += -GetRightDirection() * delta.x * xSpeed * m_Distance;
        m_FocalPoint += GetUpDirection() * delta.y * ySpeed * m_Distance;
    }

    void EditorCamera::MouseRotate(const glm::vec2& delta)
    {
        const float yawSign = GetUpDirection().y < 0 ? -1.0f : 1.0f;
        m_Yaw += yawSign * delta.x * RotationSpeed;
        m_Pitch += delta.y * RotationSpeed;
    }

    void EditorCamera::MouseZoom(float delta)
    {
        m_Distance -= delta * ZoomSpeed();
        if (m_Distance < 1.0f)
        {
            m_FocalPoint += GetForwardDirection();
            m_Distance = 1.0f;
        }
    }

    glm::vec3 EditorCamera::GetUpDirection() const
    {
        return glm::rotate(GetOrientation(), glm::vec3(0.0f, 1.0f, 0.0f));
    }

    glm::vec3 EditorCamera::GetRightDirection() const
    {
        return glm::rotate(GetOrientation(), glm::vec3(1.0f, 0.0f, 0.0f));
    }

    glm::vec3 EditorCamera::GetForwardDirection() const
    {
        return glm::rotate(GetOrientation(), glm::vec3(0.0f, 0.0f, -1.0f));
    }

    glm::quat EditorCamera::GetOrientation() const
    {
        return glm::quat(glm::vec3(-m_Pitch, -m_Yaw, 0.0f));
    }
}
