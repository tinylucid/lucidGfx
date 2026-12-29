#include "runtime/src/orbitCamera.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>


static constexpr f32 MaxPitch = 1.55f; // Just short of straight up or down, where the view would flip.
static constexpr f32 MinZoom = 0.02f;
static constexpr f32 MaxZoom = 10.0f;
static constexpr f32 ZoomPerScrollUnit = 0.01f;
static constexpr f32 NearPlaneScale = 0.0005f;

struct OrbitBasis
{
    glm::vec3 right;
    glm::vec3 up;
    glm::vec3 backward;
};

static void dragCamera(OrbitCamera *pCamera, const OrbitCameraLens &lens, glm::vec2 pointerDelta, bool isPan);
static OrbitBasis getBasis(const OrbitCamera &camera);

void orbitCameraUpdate(OrbitCamera *pCamera, const OrbitCameraLens &lens, const OrbitCameraInput &input)
{
    if (input.resetPressed)
    {
        *pCamera = OrbitCamera{};
    }

    const bool isDragging = input.rotateHeld || input.panHeld;
    if (isDragging && pCamera->isDragging)
    {
        dragCamera(pCamera, lens, input.pointerPos - pCamera->lastPointerPos, input.panHeld);
    }
    pCamera->isDragging = isDragging;
    pCamera->lastPointerPos = input.pointerPos;

    // An exponential step makes every notch feel the same at any distance.
    pCamera->zoom = glm::clamp(pCamera->zoom * glm::exp(input.scrollDelta * ZoomPerScrollUnit), MinZoom, MaxZoom);
    pCamera->isUserControlled = pCamera->isUserControlled || isDragging || (input.scrollDelta != 0.0f);
}

OrbitCameraView orbitCameraGetView(const OrbitCamera &camera, const OrbitCameraLens &lens)
{
    const OrbitBasis basis = getBasis(camera);
    const f32 distance = lens.fitDistance * camera.zoom;
    const f32 tanHalfFov = glm::tan(lens.verticalFov * 0.5f);

    // Reverse-Z projection with an infinite far plane; +Y points up on screen.
    glm::mat4 viewToClip(0.0f);
    viewToClip[0][0] = lens.viewExtent.y / (tanHalfFov * lens.viewExtent.x);
    viewToClip[1][1] = -1.0f / tanHalfFov;
    viewToClip[2][3] = -1.0f;
    viewToClip[3][2] = lens.fitDistance * NearPlaneScale;

    OrbitCameraView view{};
    view.position = camera.target + glm::dvec3(basis.backward * distance);
    view.relativeToClip = viewToClip * glm::mat4(glm::transpose(glm::mat3(basis.right, basis.up, basis.backward)));
    return view;
}

// Moves the scene with the pointer, as if it had been grabbed.
static void dragCamera(OrbitCamera *pCamera, const OrbitCameraLens &lens, glm::vec2 pointerDelta, bool isPan)
{
    if (isPan)
    {
        const OrbitBasis basis = getBasis(*pCamera);
        const f32 viewHeightAtTarget = 2.0f * glm::tan(lens.verticalFov * 0.5f) * lens.fitDistance * pCamera->zoom;
        const glm::vec2 worldDelta = pointerDelta * (viewHeightAtTarget / lens.viewExtent.y);
        pCamera->target += glm::dvec3((basis.up * worldDelta.y) - (basis.right * worldDelta.x));
        return;
    }

    // Dragging across the full window height turns the camera by half a revolution.
    const glm::vec2 angleDelta = pointerDelta * (glm::pi<f32>() / lens.viewExtent.y);
    pCamera->yaw = glm::mod(pCamera->yaw - angleDelta.x, glm::two_pi<f32>());
    pCamera->pitch = glm::clamp(pCamera->pitch + angleDelta.y, -MaxPitch, MaxPitch);
}

static OrbitBasis getBasis(const OrbitCamera &camera)
{
    const f32 sinYaw = glm::sin(camera.yaw);
    const f32 cosYaw = glm::cos(camera.yaw);
    const f32 sinPitch = glm::sin(camera.pitch);
    const f32 cosPitch = glm::cos(camera.pitch);

    OrbitBasis basis{};
    basis.right = glm::vec3(cosYaw, 0.0f, -sinYaw);
    basis.up = glm::vec3(-sinPitch * sinYaw, cosPitch, -sinPitch * cosYaw);
    basis.backward = glm::vec3(cosPitch * sinYaw, sinPitch, cosPitch * cosYaw);
    return basis;
}
