#pragma once

#include "shared/baseTypes.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>


// Orbits a target point. The default state looks along -Z at the origin from the lens fit distance.
struct OrbitCamera
{
    glm::dvec3 target{ 0.0 };
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    f32 zoom = 1.0f; // Scales the lens fit distance; smaller is closer.
    glm::vec2 lastPointerPos{ 0.0f };
    bool isDragging = false;
    bool isUserControlled = false; // Set by the first interaction and cleared by a reset.
};

struct OrbitCameraLens
{
    f32 verticalFov;
    f32 fitDistance; // Distance at which the whole scene is visible.
    glm::vec2 viewExtent;
};

struct OrbitCameraInput
{
    glm::vec2 pointerPos;
    f32 scrollDelta;
    bool rotateHeld;
    bool panHeld;
    bool resetPressed;
};

struct OrbitCameraView
{
    glm::dvec3 position;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
};

void orbitCameraUpdate(OrbitCamera *pCamera, const OrbitCameraLens &lens, const OrbitCameraInput &input);
[[nodiscard]] OrbitCameraView orbitCameraGetView(const OrbitCamera &camera, const OrbitCameraLens &lens);
