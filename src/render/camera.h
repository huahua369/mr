#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>

#include <glm/glm.hpp>

#include <cstddef>
#include <vector>

struct SDL_Window;

namespace mr {

enum class CameraMode
{
    Orbit,
    Fly
};

// A benchmark orbit pose. The generator is a pure function of the pose count,
// so a `--benchmark-poses N` run is byte-reproducible across processes; the
// `mr_render` test pins the exact sequence.
struct BenchmarkPose
{
    float yawDegrees = 0.0f;
    float pitchDegrees = 0.0f;
    float zoom = 1.0f;

    bool operator==(const BenchmarkPose&) const = default;
};

std::vector<BenchmarkPose> benchmarkPoses(std::size_t count);

// Vertical field of view the viewer always uses. The LOD screen-coverage metric
// reads the same value, so a chain cannot select one level for the projection it
// draws with and another for the constant it was written against.
inline constexpr float kCameraFovYDegrees = 60.0f;

class Camera
{
public:
    void frame(
        const glm::vec3& boundsMin,
        const glm::vec3& boundsMax,
        CameraMode mode = CameraMode::Orbit,
        float aspect = 16.0f / 9.0f);

    void handleEvent(const SDL_Event& event, SDL_Window* window);
    void update(float deltaSeconds);
    // Attached-form input (M8-01 batch E7): the host owns the input device, so
    // the facade writes the key state here instead of SDL's global array. Off
    // by default, which keeps the convenience form reading SDL.
    void setExternalInput(bool enabled);
    void setExternalKey(SDL_Scancode scancode, bool down);
    void setOrbitView(float yawDegrees, float pitchDegrees, float zoom);
    void setMode(CameraMode mode, SDL_Window* window);
    void toggleMode(SDL_Window* window);
    void releaseMouse(SDL_Window* window);

    // Main-camera pose override (M12-01 E1). The read path (view matrix,
    // position, forward) uses the override while it is set; the orbit / fly
    // state keeps evolving underneath, so clearing it returns to whatever the
    // convenience camera holds. up is normalized by the caller.
    void setPoseOverride(
        const glm::vec3& position,
        const glm::vec3& target,
        const glm::vec3& up);
    void clearPoseOverride();
    bool hasPoseOverride() const { return poseOverride_; }
    void poseOverride(glm::vec3& position, glm::vec3& target, glm::vec3& up) const
    {
        position = overridePosition_;
        target = overrideTarget_;
        up = overrideUp_;
    }

    glm::mat4 viewMatrix() const;
    glm::mat4 projectionMatrix(float aspect) const;
    glm::vec3 position() const;
    glm::vec3 forward() const;

    CameraMode mode() const { return mode_; }
    const char* modeName() const;
    bool mouseCaptured() const { return mouseCaptured_; }
    float radius() const { return radius_; }
    float nearPlane() const { return nearPlane_; }
    float farPlane() const { return farPlane_; }
    float flySpeedScale() const { return flySpeedScale_; }

private:
    void applyMouseLook(float deltaX, float deltaY);
    void applyOrbitPan(float deltaX, float deltaY);
    void setMouseCaptured(SDL_Window* window, bool captured);

    CameraMode mode_ = CameraMode::Orbit;

    glm::vec3 target_{ 0.0f };
    float distance_ = 5.0f;
    float yaw_ = 0.61f;
    float pitch_ = -0.38f;

    glm::vec3 flyPosition_{ 0.0f, 0.0f, 5.0f };
    float flySpeedScale_ = 1.0f;

    float radius_ = 1.0f;
    float nearPlane_ = 0.05f;
    float farPlane_ = 1000.0f;

    bool rotating_ = false;
    bool panning_ = false;
    bool mouseCaptured_ = false;
    float lastMouseX_ = 0.0f;
    float lastMouseY_ = 0.0f;

    bool externalInput_ = false;
    bool externalKeys_[SDL_SCANCODE_COUNT] = {};

    bool poseOverride_ = false;
    glm::vec3 overridePosition_{ 0.0f };
    glm::vec3 overrideTarget_{ 0.0f, 0.0f, -1.0f };
    glm::vec3 overrideUp_{ 0.0f, 1.0f, 0.0f };
};

}
