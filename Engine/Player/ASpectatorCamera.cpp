#include "ASpectatorCamera.h"
#include "../Input/FInputState.h"
#include "ACamera.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>

void ASpectatorCamera::Tick(ACamera& camera, const FInputState& input, float dt)
{
    if (input.MouseButton(GLFW_MOUSE_BUTTON_RIGHT))
    {
        const glm::vec2 delta = input.MouseDelta();
        camera.SetOrientation(camera.yaw + delta.x * 0.15f, camera.pitch - delta.y * 0.15f);
    }
    const float speed = 5.0f * dt;
    if (input.Key(GLFW_KEY_W)) camera.eye -= camera.w * speed;
    if (input.Key(GLFW_KEY_S)) camera.eye += camera.w * speed;
    if (input.Key(GLFW_KEY_D)) camera.eye += camera.u * speed;
    if (input.Key(GLFW_KEY_A)) camera.eye -= camera.u * speed;
}
