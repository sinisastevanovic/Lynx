#pragma once

#include <Lynx/Renderer/EditorView.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Lynx
{
    // What the viewport hands the camera of a frame's input. The camera reads no input itself.
    struct EditorCameraInput
    {
        // The time since the last frame in seconds, how far the mouse moved in pixels, and how far
        // its wheel turned in notches.
        float DeltaTime = 0.0f;
        glm::vec2 MouseDelta{ 0.0f };
        float Wheel = 0.0f;

        // True while the mouse is over the picture of the scene and nothing else wants it: only
        // then does a press of a button begin to steer, and only then does the wheel count. What a
        // press began goes on until the button is let go, wherever the mouse is by then.
        bool CanBegin = false;

        bool IsLeftButtonDown = false;
        bool IsMiddleButtonDown = false;
        bool IsRightButtonDown = false;
        bool IsAltDown = false;
        bool IsShiftDown = false;

        // The keys that move the camera while it flies, each from -1 to 1: to the right, up, forwards.
        glm::vec3 Move{ 0.0f };
    };

    // The camera a scene is looked at through in the editor, steered as the viewport of Unreal Engine is.
    //
    // It is a place and a direction, nothing else: it circles no point, so nothing about it slows
    // down or stops as it nears something.
    // - Right mouse button: look around. With it held, W, A, S and D fly, E and Q rise and sink,
    //   Shift flies faster, and the wheel sets how fast.
    // - Wheel alone: a step forwards or back, the same step wherever the camera is.
    // - Middle mouse button: slide sideways and up and down.
    // - Alt with the left button circles the point ahead of the camera, Alt with the right button
    //   moves towards and away from it. Focus puts that point onto something.
    class EditorCamera
    {
    public:
        EditorCamera();

        void SetViewportSize(float width, float height);
        void Update(const EditorCameraInput& input);

        // Moves the camera back along its line of sight until a sphere fills the view.
        void Focus(const glm::vec3& centre, float radius);

        // True while a held button steers the camera: the mouse then belongs to it, hidden and
        // free to move without end.
        bool HoldsMouse() const { return m_Steering != Steering::None; }

        // True while it flies: the keys that move it then mean nothing else.
        bool IsFlying() const { return m_Steering == Steering::Fly; }

        // How fast it flies, in units a second.
        float GetSpeed() const { return m_Speed; }
        void SetSpeed(float speed);

        EditorView GetView() const { return { m_ViewMatrix, m_Projection, m_Position }; }
        const glm::mat4& GetViewMatrix() const { return m_ViewMatrix; }
        const glm::mat4& GetProjection() const { return m_Projection; }

    private:
        // What a held mouse button is doing.
        enum class Steering
        {
            None,
            Fly,
            Pan,
            Orbit,
            Dolly
        };

        Steering BegunBy(const EditorCameraInput& input) const;
        bool IsStillHeld(const EditorCameraInput& input) const;

        void Turn(const glm::vec2& mouse);
        void UpdateProjection();
        void UpdateView();

        glm::quat Orientation() const;
        glm::vec3 Forward() const;
        glm::vec3 Right() const;
        glm::vec3 Up() const;

    private:
        glm::vec3 m_Position{ 0.0f, 2.0f, 10.0f };

        // The turn about the upward axis and the tilt up or down, in radians.
        float m_Yaw = 0.0f;
        float m_Pitch = -0.1f;

        float m_Speed = 8.0f;
        glm::vec3 m_Velocity{ 0.0f };

        // How far ahead the point lies that the camera circles and that sliding keeps under the mouse.
        float m_PivotDistance = 10.0f;

        Steering m_Steering = Steering::None;

        float m_ViewportWidth = 1280.0f;
        float m_ViewportHeight = 720.0f;
        glm::mat4 m_Projection{ 1.0f };
        glm::mat4 m_ViewMatrix{ 1.0f };
    };
}
