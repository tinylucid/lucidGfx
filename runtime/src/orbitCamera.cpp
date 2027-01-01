#include "runtime/src/orbitCamera.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>


static constexpr f32 MaxPitch = 1.55f; // Just short of straight up or down, where the view would flip.
static constexpr f32 MinZoom = 0.02f;
static constexpr f32 MaxZoom = 10.0f;
static constexpr f32 ZoomPerScrollUnit = 0.01f;
static constexpr f32 NearPlaneScale = 0.0005f;
static constexpr f32 MoveSpeed = 0.5f; // Distances to the target per second, so that zooming out also moves faster.
static constexpr f32 MaxMoveSeconds = 0.1f; // Keeps the camera from jumping after a long frame.

struct OrbitBasis
{
    glm::vec3 right;
    glm::vec3 up;
    glm::vec3 backward;
};

static void dragCamera(OrbitCamera *pCamera, const OrbitCameraLens &lens, glm::vec2 pointerDelta, bool isPan);
static void moveCamera(OrbitCamera *pCamera, f32 distance, glm::vec2 direction, f32 deltaSeconds);
static OrbitBasis getBasis(const OrbitCamera &camera);

OrbitCamera orbitCameraLookFrom(const glm::dvec3 &position, const glm::vec3 &backward, f32 zoom, f32 fitDistance)
{
    OrbitCamera camera{};
    camera.yaw = glm::mod(glm::atan(backward.x, backward.z), glm::two_pi<f32>());
    camera.pitch = glm::clamp(glm::asin(glm::clamp(backward.y, -1.0f, 1.0f)), -MaxPitch, MaxPitch);
    camera.zoom = glm::clamp(zoom, MinZoom, MaxZoom);
    camera.target = position - glm::dvec3(getBasis(camera).backward * (fitDistance * camera.zoom));
    return camera;
}

void orbitCameraUpdate(OrbitCamera *pCamera, const OrbitCameraLens &lens, const OrbitCameraInput &input)
{
    const bool isDragging = input.rotateHeld || input.panHeld;
    const bool isMoving = input.moveDirection != glm::vec2(0.0f);
    const f32 distance = lens.fitDistance * pCamera->zoom;
    if (isDragging && pCamera->isDragging)
    {
        const glm::vec3 oldBackward = getBasis(*pCamera).backward;
        dragCamera(pCamera, lens, input.pointerPos - pCamera->lastPointerPos, input.panHeld);
        if (isMoving)
        {
            // Looks around from where the camera is. Orbiting would swing it sideways while it moves.
            pCamera->target += glm::dvec3((oldBackward - getBasis(*pCamera).backward) * distance);
        }
    }
    if (isMoving)
    {
        moveCamera(pCamera, distance, input.moveDirection, input.deltaSeconds);
    }
    pCamera->isDragging = isDragging;
    pCamera->lastPointerPos = input.pointerPos;

    // An exponential step makes every notch feel the same at any distance.
    const f32 zoom = pCamera->zoom * glm::exp(input.scrollDelta * ZoomPerScrollUnit);
    if (lens.canPassTarget && (zoom < MinZoom))
    {
        // MinZoom would otherwise be a wall in the middle of a large scene.
        const f32 pushDistance = (MinZoom - zoom) * lens.fitDistance;
        pCamera->target -= glm::dvec3(getBasis(*pCamera).backward * pushDistance);
    }
    pCamera->zoom = glm::clamp(zoom, MinZoom, MaxZoom);
    pCamera->isUserControlled = pCamera->isUserControlled || isDragging || isMoving ||
                                (input.scrollDelta != 0.0f);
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

// Moves along the view, with the target ahead of the camera.
static void moveCamera(OrbitCamera *pCamera, f32 distance, glm::vec2 direction, f32 deltaSeconds)
{
    const OrbitBasis basis = getBasis(*pCamera);
    const f32 step = distance * MoveSpeed * glm::min(deltaSeconds, MaxMoveSeconds);
    const glm::vec2 offset = glm::normalize(direction) * step;
    pCamera->target += glm::dvec3((basis.right * offset.x) - (basis.backward * offset.y));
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
