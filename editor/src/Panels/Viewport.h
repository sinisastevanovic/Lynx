#pragma once
#include <glm/vec2.hpp>

#include "EditorPanel.h"
#include "../Camera/EditorCamera.h"

namespace Lynx
{
    class Viewport : public EditorPanel
    {
    public:
        Viewport(const std::function<void(entt::entity)>& selectionChangedCallback)
            : OnSelectionChangedCallback(selectionChangedCallback) {}
        
        virtual void OnImGuiRender() override;
        virtual void OnSelectedEntityChanged(entt::entity selectedEntity) override;
        virtual void OnSelectedUIElementChanged(std::shared_ptr<UIElement> uiElement) override;

        glm::vec2 GetPos() const { return m_Bounds[0]; }
        glm::vec2 GetSize() const { return m_Bounds[1] - m_Bounds[0]; }
        bool IsFocused() const { return m_IsFocused; }
        bool IsHovered() const { return m_IsHovered; }
        bool IsClicked() const { return m_IsClicked; }

    private:
        // The row above the picture: what the view shows.
        void DrawViewSettings();

        // Steers the camera with the frame's input and hands the engine what it sees.
        void UpdateCamera(const glm::vec2& viewportSize);

        // Brings the selected entity into view.
        void FocusOnSelection();

    private:
        entt::entity m_Selection{ entt::null };
        std::shared_ptr<UIElement> m_SelectedUIElement = nullptr;
        std::function<void(entt::entity)> OnSelectionChangedCallback = nullptr;
        int m_CurrentGizmoOperation = 7;

        // The corners of the picture of the scene on screen, top left and bottom right. Not those of the
        // panel: the panel also holds controls.
        glm::vec2 m_Bounds[2];
        bool m_IsFocused = false;
        bool m_IsHovered = false;
        bool m_IsClicked = false;

        // What the scene is looked at through while it is not played.
        EditorCamera m_Camera;

        // True while the camera has the mouse hidden and to itself.
        bool m_CameraHoldsMouse = false;

        // The speed the camera had in the last frame, and until when a change of it is shown.
        float m_CameraSpeed = 0.0f;
        double m_ShowSpeedUntil = 0.0;
    };

}
