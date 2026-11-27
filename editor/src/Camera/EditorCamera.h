#pragma once

#include <Lynx/Renderer/EditorView.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <utility>

namespace Lynx
{
    // What the viewport hands the camera of a frame's input.
    struct EditorCameraInput
    {
        // How far the mouse moved since the last frame, in pixels, and how far its wheel turned.
        glm::vec2 MouseDelta{ 0.0f };
        float Wheel = 0.0f;

        bool IsMiddleButtonDown = false;
        bool IsShiftDown = false;
        bool IsControlDown = false;
    };

    // The camera a scene is looked at through in the editor. It circles a point: the middle mouse
    // button turns it about the point, with Shift moves the point, and the wheel moves it nearer.
    class EditorCamera
    {
    public:
        EditorCamera();

        void SetViewportSize(float width, float height);
        void Update(const EditorCameraInput& input);

        EditorView GetView() const { return { m_ViewMatrix, m_Projection, m_Position }; }
        const glm::mat4& GetViewMatrix() const { return m_ViewMatrix; }
        const glm::mat4& GetProjection() const { return m_Projection; }

    private:
        void UpdateProjection();
        void UpdateView();

        void MousePan(const glm::vec2& delta);
        void MouseRotate(const glm::vec2& delta);
        void MouseZoom(float delta);

        glm::vec3 GetUpDirection() const;
        glm::vec3 GetRightDirection() const;
        glm::vec3 GetForwardDirection() const;
        glm::quat GetOrientation() const;

        std::pair<float, float> PanSpeed() const;
        float ZoomSpeed() const;

    private:
        float m_FOV = 45.0f;
        float m_NearClip = 0.1f;
        float m_FarClip = 1000.0f;

        glm::mat4 m_Projection{ 1.0f };
        glm::mat4 m_ViewMatrix{ 1.0f };
        glm::vec3 m_Position{ 0.0f };
        glm::vec3 m_FocalPoint{ 0.0f };

        float m_Distance = 10.0f;
        float m_Pitch = 0.0f;
        float m_Yaw = 0.0f;

        float m_ViewportWidth = 1280.0f;
        float m_ViewportHeight = 720.0f;
    };
}
