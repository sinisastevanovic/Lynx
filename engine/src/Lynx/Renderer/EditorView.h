#pragma once

#include <glm/glm.hpp>

namespace Lynx
{
    // Where a scene that is not being played is looked at from: all the engine knows of the editor's
    // camera. The editor owns the camera and how it is steered, and hands this over every frame
    // (Engine::SetEditorView).
    struct EditorView
    {
        glm::mat4 View{ 1.0f };
        glm::mat4 Projection{ 1.0f };
        glm::vec3 Position{ 0.0f };
    };
}
