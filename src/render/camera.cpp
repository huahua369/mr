#include "render/camera.h"

#include "core/log.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace mr {
namespace {

constexpr float kFovYDegrees = kCameraFovYDegrees;
constexpr float kMouseSensitivity = 0.004f;
constexpr float kMaxPitch = glm::radians(89.0f);

float clampPitch(float pitch)
{
    return std::clamp(pitch, -kMaxPitch, kMaxPitch);
}

glm::vec3 forwardFromAngles(float yaw, float pitch)
{
    return glm::normalize(glm::vec3(
        std::cos(pitch) * std::sin(yaw),
        std::sin(pitch),
        -std::cos(pitch) * std::cos(yaw)));
}

}

void Camera::frame(
    const glm::vec3& boundsMin,
    const glm::vec3& boundsMax,
    CameraMode mode,
    float aspect)
{
    const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
    const glm::vec3 extents = glm::max(boundsMax - boundsMin, glm::vec3(0.0f));

    target_ = center;
    radius_ = std::max(glm::length(extents) * 0.5f, 0.1f);
    nearPlane_ = std::max(0.02f, radius_ * 0.005f);
    farPlane_ = std::max(1000.0f, radius_ * 500.0f);

    yaw_ = glm::radians(35.0f);
    pitch_ = glm::radians(-22.0f);

    // Fit the world AABB to the view frustum instead of using the bounding
    // sphere, which leaves large empty margins for flat scenes.
    const glm::vec3 forward = forwardFromAngles(yaw_, pitch_);
    const glm::vec3 right = glm::normalize(
        glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));
    const float tanY = std::tan(glm::radians(kFovYDegrees) * 0.5f);
    const float tanX = tanY * std::max(aspect, 0.1f);

    float fittedDistance = 0.0f;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point(
            (corner & 1) ? boundsMax.x : boundsMin.x,
            (corner & 2) ? boundsMax.y : boundsMin.y,
            (corner & 4) ? boundsMax.z : boundsMin.z);
        const glm::vec3 offset = point - center;
        const float forwardOffset = glm::dot(offset, forward);
        fittedDistance = std::max(
            fittedDistance,
            std::abs(glm::dot(offset, right)) / tanX - forwardOffset);
        fittedDistance = std::max(
            fittedDistance,
            std::abs(glm::dot(offset, up)) / tanY - forwardOffset);
    }

    distance_ = std::clamp(
        fittedDistance * 1.08f,
        radius_ * 1.2f,
        radius_ * 20.0f);
    flySpeedScale_ = 1.0f;
    flyPosition_ = position();
    mode_ = mode;
    rotating_ = false;
    panning_ = false;
    mouseCaptured_ = false;

    logInfo("Camera framed: radius %.2f, distance %.2f, near %.3f, far %.0f",
        radius_,
        distance_,
        nearPlane_,
        farPlane_);
}

void Camera::setOrbitView(float yawDegrees, float pitchDegrees, float zoom)
{
    yaw_ = glm::radians(yawDegrees);
    pitch_ = clampPitch(glm::radians(pitchDegrees));
    distance_ = std::max(distance_ * std::clamp(zoom, 0.1f, 10.0f), 0.05f);
    flyPosition_ = position();
    rotating_ = false;
    panning_ = false;
    logInfo("Camera override: yaw %.1f, pitch %.1f, zoom %.2f -> distance %.2f",
        yawDegrees,
        pitchDegrees,
        zoom,
        distance_);
}

namespace {
// Two pose families alternate. The far overview frames the whole block from
// above. The street pose shrinks the orbit radius to the tower ring and uses a
// positive pitch, which puts the camera at about 2 m — ground level between the
// towers — looking up at the plaza; most of the block then falls outside the
// frustum and the cull ratio gate becomes measurable. Zoom alternates with the
// family, so one sweep brackets both cost and culling.
constexpr float kBenchmarkOverviewPitchDegrees = -32.0f;
constexpr float kBenchmarkStreetPitchDegrees = 27.0f;
constexpr float kBenchmarkOverviewZoom = 2.5f;
constexpr float kBenchmarkStreetZoom = 0.25f;
} // namespace

std::vector<BenchmarkPose> benchmarkPoses(std::size_t count)
{
    std::vector<BenchmarkPose> poses;
    poses.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const double yaw =
            360.0 * static_cast<double>(index) / static_cast<double>(count);
        const bool street = (index % 2) != 0;
        BenchmarkPose pose;
        pose.yawDegrees = static_cast<float>(yaw);
        pose.pitchDegrees = street
            ? kBenchmarkStreetPitchDegrees
            : kBenchmarkOverviewPitchDegrees;
        pose.zoom = street ? kBenchmarkStreetZoom : kBenchmarkOverviewZoom;
        poses.push_back(pose);
    }
    return poses;
}

void Camera::handleEvent(const SDL_Event& event, SDL_Window* window)
{
    switch (event.type) {
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        lastMouseX_ = event.button.x;
        lastMouseY_ = event.button.y;
        if (mode_ == CameraMode::Orbit) {
            if (event.button.button == SDL_BUTTON_LEFT) {
                rotating_ = true;
            } else if (event.button.button == SDL_BUTTON_RIGHT ||
                event.button.button == SDL_BUTTON_MIDDLE) {
                panning_ = true;
            }
        } else if (event.button.button == SDL_BUTTON_RIGHT) {
            setMouseCaptured(window, true);
        }
        break;

    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.button == SDL_BUTTON_LEFT) {
            rotating_ = false;
        } else if (event.button.button == SDL_BUTTON_RIGHT ||
            event.button.button == SDL_BUTTON_MIDDLE) {
            panning_ = false;
        }
        if (mode_ == CameraMode::Fly && event.button.button == SDL_BUTTON_RIGHT) {
            setMouseCaptured(window, false);
        }
        break;

    case SDL_EVENT_MOUSE_MOTION:
        if (mode_ == CameraMode::Fly && mouseCaptured_) {
            applyMouseLook(event.motion.xrel, -event.motion.yrel);
        } else if (mode_ == CameraMode::Orbit) {
            const float deltaX = event.motion.x - lastMouseX_;
            const float deltaY = event.motion.y - lastMouseY_;
            lastMouseX_ = event.motion.x;
            lastMouseY_ = event.motion.y;

            if (rotating_) {
                applyMouseLook(deltaX, deltaY);
            }
            if (panning_) {
                applyOrbitPan(deltaX, deltaY);
            }
        }
        break;

    case SDL_EVENT_MOUSE_WHEEL:
        if (event.wheel.y == 0.0f) {
            break;
        }
        if (mode_ == CameraMode::Orbit) {
            distance_ = std::clamp(
                distance_ * std::exp(-event.wheel.y * 0.12f),
                radius_ * 0.02f,
                radius_ * 100.0f);
        } else {
            flySpeedScale_ = std::clamp(
                flySpeedScale_ * std::exp(event.wheel.y * 0.12f),
                0.1f,
                20.0f);
        }
        break;

    default:
        break;
    }
}

void Camera::update(float deltaSeconds)
{
    if (mode_ != CameraMode::Fly) {
        return;
    }

    const bool* keys = externalInput_ ? externalKeys_ : SDL_GetKeyboardState(nullptr);
    if (!keys) {
        return;
    }

    const glm::vec3 forward = this->forward();
    const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    glm::vec3 movement(0.0f);

    if (keys[SDL_SCANCODE_W]) {
        movement += forward;
    }
    if (keys[SDL_SCANCODE_S]) {
        movement -= forward;
    }
    if (keys[SDL_SCANCODE_D]) {
        movement += right;
    }
    if (keys[SDL_SCANCODE_A]) {
        movement -= right;
    }
    if (keys[SDL_SCANCODE_E]) {
        movement += glm::vec3(0.0f, 1.0f, 0.0f);
    }
    if (keys[SDL_SCANCODE_Q]) {
        movement -= glm::vec3(0.0f, 1.0f, 0.0f);
    }

    if (glm::dot(movement, movement) <= 0.0f) {
        return;
    }

    float speed = std::max(0.5f, radius_ * 0.8f) * flySpeedScale_;
    if (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) {
        speed *= 4.0f;
    }
    if (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL]) {
        speed *= 0.25f;
    }

    flyPosition_ += glm::normalize(movement) * speed * deltaSeconds;
}

void Camera::setMode(CameraMode mode, SDL_Window* window)
{
    if (mode == mode_) {
        return;
    }

    setMouseCaptured(window, false);
    rotating_ = false;
    panning_ = false;

    if (mode == CameraMode::Fly) {
        flyPosition_ = position();
    } else {
        target_ = flyPosition_ + forward() * distance_;
    }
    mode_ = mode;
    logInfo("Camera mode: %s", modeName());
}

void Camera::toggleMode(SDL_Window* window)
{
    setMode(mode_ == CameraMode::Orbit ? CameraMode::Fly : CameraMode::Orbit, window);
}

void Camera::releaseMouse(SDL_Window* window)
{
    rotating_ = false;
    panning_ = false;
    if (mouseCaptured_) {
        setMouseCaptured(window, false);
    }
}

void Camera::setExternalInput(bool enabled)
{
    externalInput_ = enabled;
    for (bool& key : externalKeys_) {
        key = false;
    }
}

void Camera::setExternalKey(SDL_Scancode scancode, bool down)
{
    const int index = static_cast<int>(scancode);
    if (index >= 0 && index < SDL_SCANCODE_COUNT) {
        externalKeys_[index] = down;
    }
}

glm::mat4 Camera::viewMatrix() const
{
    if (poseOverride_) {
        return glm::lookAtRH(overridePosition_, overrideTarget_, overrideUp_);
    }
    const glm::vec3 eye = position();
    return glm::lookAtRH(eye, eye + forward(), glm::vec3(0.0f, 1.0f, 0.0f));
}

glm::mat4 Camera::projectionMatrix(float aspect) const
{
    return glm::perspectiveRH_ZO(
        glm::radians(kFovYDegrees),
        std::max(aspect, 0.0001f),
        nearPlane_,
        farPlane_);
}

glm::vec3 Camera::position() const
{
    if (poseOverride_) {
        return overridePosition_;
    }
    if (mode_ == CameraMode::Orbit) {
        return target_ - forward() * distance_;
    }
    return flyPosition_;
}

glm::vec3 Camera::forward() const
{
    if (poseOverride_) {
        return glm::normalize(overrideTarget_ - overridePosition_);
    }
    return forwardFromAngles(yaw_, pitch_);
}

void Camera::setPoseOverride(
    const glm::vec3& position,
    const glm::vec3& target,
    const glm::vec3& up)
{
    overridePosition_ = position;
    overrideTarget_ = target;
    overrideUp_ = glm::normalize(up);
    poseOverride_ = true;
}

void Camera::clearPoseOverride()
{
    poseOverride_ = false;
}

const char* Camera::modeName() const
{
    return mode_ == CameraMode::Orbit ? "orbit" : "fly";
}

void Camera::applyMouseLook(float deltaX, float deltaY)
{
    yaw_ += deltaX * kMouseSensitivity;
    pitch_ = clampPitch(pitch_ + deltaY * kMouseSensitivity);
}

void Camera::applyOrbitPan(float deltaX, float deltaY)
{
    const glm::vec3 eye = position();
    const glm::vec3 forward = glm::normalize(target_ - eye);
    const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));
    const float scale = distance_ * 0.0015f;

    target_ -= right * deltaX * scale;
    target_ += up * deltaY * scale;
}

void Camera::setMouseCaptured(SDL_Window* window, bool captured)
{
    if (!window || mouseCaptured_ == captured) {
        mouseCaptured_ = captured;
        return;
    }

    if (!SDL_SetWindowRelativeMouseMode(window, captured)) {
        logWarn("Could not change relative mouse mode: %s", SDL_GetError());
        mouseCaptured_ = false;
        return;
    }
    mouseCaptured_ = captured;
}

}
