// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: The compute shaders of the macOS engines of the native rendering example: BoingScene.comp and GlassPanel.comp in Metal.
// Thread: worker-safe | Alloc: unrestricted
// LLM: compiled by the engine at run time; boing::pixel() is the reference, the surface test `gpu-frame` compares them

#pragma once

#include <string_view>

namespace nativerender::metal {

/// The Boing Ball of examples/host-loop/BoingScene.hpp, one ray per pixel. Change it with the C++ reference and BoingScene.comp.
/// Its entry point is `boing`: the pixels (B, G, R, A in memory order) in buffer 0, `Scene` in buffer 1.
inline constexpr std::string_view boingShader = R"msl(#include <metal_stdlib>
using namespace metal;

struct Scene {
    float4 ball;   // xyz: centre, w: cosine of the spin
    float4 light;  // xyz: position, w: sine of the spin
    uint4  size;   // x: width, y: height, z: 1 for the glass ball
};

constant float pi = 3.14159265;

float daylight(constant Scene& scene) {
    return scene.size.z != 0u ? 0.4 : 1.0;
}

float hitBall(constant Scene& scene, float3 origin, float3 direction) {
    float3  toOrigin     = origin - scene.ball.xyz;
    float halfB        = dot(toOrigin, direction);
    float discriminant = halfB * halfB - (dot(toOrigin, toOrigin) - 1.0);
    if (discriminant < 0.0)
        return 0.0;
    float distance_ = -halfB - sqrt(discriminant);
    return distance_ > 1e-3 ? distance_ : 0.0;
}

float hitFloor(float3 origin, float3 direction) {
    return direction.y < -1e-4 ? -origin.y / direction.y : 0.0;
}

float3 sky(constant Scene& scene, float3 direction) {
    float up = direction.y < 0.0 ? 0.0 : (direction.y > 0.6 ? 1.0 : direction.y / 0.6);
    return mix(float3(0.72, 0.74, 0.78), float3(0.30, 0.38, 0.55), up) * daylight(scene);
}

int squareAt(constant Scene& scene, float3 normal) {
    const float tiltCos = 0.9394, tiltSin = 0.3429;  // 0.35 rad
    float spinCos = scene.ball.w, spinSin = scene.light.w;
    float3  tilted  = float3(normal.x * tiltCos + normal.y * tiltSin, normal.y * tiltCos - normal.x * tiltSin, normal.z);
    float3  local_  = float3(tilted.x * spinCos + tilted.z * spinSin, tilted.y, tilted.z * spinCos - tilted.x * spinSin);
    float bands   = 8.0 / pi;
    int   latitude  = int(acos(clamp(local_.y, -1.0, 1.0)) * bands);
    int   longitude = int((atan2(local_.z, local_.x) + pi) * bands);
    return latitude * 16 + (longitude & 15);
}

bool redSquare(constant Scene& scene, float3 normal) {
    int square = squareAt(scene, normal);
    return (((square >> 4) + square) & 1) != 0;
}

float3 beam(constant Scene& scene, float3 fromBall) {
    int square = squareAt(scene, fromBall);
    if ((((square >> 4) + square) & 1) == 0)
        return float3(0.0);
    const float3 colours[6] = {float3(1.0, 0.15, 0.15), float3(1.0, 0.7, 0.1), float3(0.2, 1.0, 0.25),
                                    float3(0.1, 0.9, 1.0), float3(0.25, 0.35, 1.0), float3(1.0, 0.2, 0.9)};
    return colours[(square * 7) % 6];
}

float3 beamsAlong(constant Scene& scene, float3 origin, float3 direction, float length_, float shift) {
    const int samples = 32;
    float     step_   = (length_ > 0.0 && length_ < 24.0 ? length_ : 24.0) / float(samples);
    float3      sum     = float3(0.0);
    for (int i = 0; i < samples; ++i) {
        float3  fromBall = origin + direction * ((float(i) + shift) * step_) - scene.ball.xyz;
        float square   = dot(fromBall, fromBall);
        if (square > 1.0)
            sum += beam(scene, fromBall * (1.0 / sqrt(square))) * (step_ * 0.6 / (1.0 + square));
    }
    return sum;
}

float3 floorColor(constant Scene& scene, float3 point, float distance_) {
    float lineWidth = 0.025 + 0.0015 * distance_;
    bool  onLine    = abs(point.x - floor(point.x + 0.5)) < lineWidth || abs(point.z - floor(point.z + 0.5)) < lineWidth;
    float3  toLight   = normalize(scene.light.xyz - point);
    float shadow    = hitBall(scene, point, toLight) > 0.0 ? (scene.size.z != 0u ? 0.7 : 0.25) : 1.0;
    float3  base      = onLine ? float3(0.55, 0.10, 0.60) : float3(0.66);
    float3  lit       = base * ((0.3 + 0.7 * toLight.y * shadow) * daylight(scene));
    if (scene.size.z != 0u) {
        float3  fromBall = point - scene.ball.xyz;
        float square   = dot(fromBall, fromBall);
        float3  down     = fromBall * (1.0 / sqrt(square));
        lit += base * beam(scene, down) * (-down.y * 4.0 / square);
    }
    return mix(float3(0.72, 0.74, 0.78) * daylight(scene), lit, exp(-0.022 * distance_));
}

float3 surroundings(constant Scene& scene, float3 origin, float3 direction) {
    float distance_ = hitFloor(origin, direction);
    return distance_ > 0.0 ? floorColor(scene, origin + direction * distance_, distance_) : sky(scene, direction);
}

float3 ballColor(constant Scene& scene, float3 point, float3 direction) {
    float3  normal   = point - scene.ball.xyz;
    float3  toLight  = normalize(scene.light.xyz - point);
    float diffuse  = max(dot(normal, toLight), 0.0);
    float specular = max(dot(normal, normalize(toLight - direction)), 0.0);
    for (int i = 0; i < 5; ++i)
        specular *= specular;  // exponent 32
    float3 highlight = float3(specular);
    bool red       = redSquare(scene, normal);
    if (scene.size.z == 0u)
        return (red ? float3(0.90, 0.07, 0.05) : float3(0.95)) * (0.25 + 0.75 * diffuse) + highlight * 0.6;

    const float index     = 1.5;
    float       cosIn     = -dot(direction, normal);
    float       graze     = 1.0 - cosIn;
    float       fresnel   = 0.04 + 0.96 * graze * graze * graze * graze * graze;
    float3        reflected = surroundings(scene, point, direction + normal * (2.0 * cosIn));
    float3        inside    = direction * (1.0 / index) + normal * (cosIn / index - sqrt(1.0 - (1.0 - cosIn * cosIn) / (index * index)));
    float3        leave     = point + inside * (-2.0 * dot(inside, normal));
    float3        outNormal = leave - scene.ball.xyz;
    float       cosOut    = dot(inside, outNormal);
    float       leaving   = 1.0 - index * index * (1.0 - cosOut * cosOut);
    float3        outside   = inside * index - outNormal * (index * cosOut - sqrt(max(leaving, 0.0)));
    float3        redTint   = float3(1.0, 0.28, 0.22), clearTint = float3(0.93, 0.97, 1.0);
    float3        tint      = (red ? redTint : clearTint) * (redSquare(scene, outNormal) ? redTint : clearTint);
    return reflected * fresnel + surroundings(scene, leave, outside) * tint * (1.0 - fresnel) + highlight;
}

float3 trace(constant Scene& scene, float3 origin, float3 direction) {
    float toBall  = hitBall(scene, origin, direction);
    float toFloor = hitFloor(origin, direction);
    if (toBall > 0.0 && (toFloor <= 0.0 || toBall < toFloor))
        return ballColor(scene, origin + direction * toBall, direction);
    if (toFloor <= 0.0)
        return sky(scene, direction);
    float3  point         = origin + direction * toFloor;
    float3  mirrored      = float3(direction.x, -direction.y, direction.z);
    float reflectedBall = hitBall(scene, point, mirrored);
    float3  reflection    = reflectedBall > 0.0 ? ballColor(scene, point + mirrored * reflectedBall, mirrored) : sky(scene, mirrored);
    float fade          = 0.22 * exp(-0.022 * toFloor);
    return floorColor(scene, point, toFloor) * (1.0 - fade) + reflection * fade;
}

kernel void boing(device uint* pixels [[buffer(0)]], constant Scene& scene [[buffer(1)]], uint2 at [[thread_position_in_grid]]) {
    if (at.x >= scene.size.x || at.y >= scene.size.y)
        return;
    const float3 camera   = float3(0.0, 2.3, 8.5);
    const float  halfView = 0.42;
    float        aspect   = float(scene.size.x) / float(scene.size.y);
    float        u        = (float(at.x) + 0.5) / float(scene.size.x);
    float        v        = (float(at.y) + 0.5) / float(scene.size.y);
    float3       direction = normalize(float3((2.0 * u - 1.0) * aspect * halfView, (1.0 - 2.0 * v) * halfView - 0.12, -1.0));
    float3       sum       = trace(scene, camera, direction);
    if (scene.size.z != 0u) {
        float toBall = hitBall(scene, camera, direction), toFloor = hitFloor(camera, direction);
        uint  ray    = at.x * 1973u + at.y * 9277u;
        sum += beamsAlong(scene, camera, direction, toBall > 0.0 && (toFloor <= 0.0 || toBall < toFloor) ? toBall : toFloor, float(ray & 255u) / 256.0);
    }
    float3 shown = min(sqrt(sum), float3(1.0));  // gamma 2
    pixels[at.y * scene.size.x + at.x] = pack_float_to_unorm4x8(float4(shown.z, shown.y, shown.x, 1.0));
}
)msl";

/// The frosted glass under a panel of the page (GlassPanel.comp; its reference is in GlassPanel.hpp). Its entry point is `glass`: the
/// image in buffer 0, `Panel` in buffer 1, the copy of the image it reads in buffer 2.
inline constexpr std::string_view glassShader = R"msl(#include <metal_stdlib>
using namespace metal;

struct Panel {
    float4 box;   // x, y, width, height, in pixels of the image
    float4 look;  // x: radius of the corners, y: opacity, z: radius of the blur, w: how much of the light goes through
    uint4  size;  // x: width, y: height of the image, z, w: the pixel where the panel starts
};

constant int   samples = 48;
constant float turn    = 2.39996323;  // the golden angle: the samples fill the disc evenly

kernel void glass(device uint* pixels [[buffer(0)]], constant Panel& panel [[buffer(1)]], const device uint* source [[buffer(2)]],
                  uint2 place [[thread_position_in_grid]]) {
    uint2 at = place + panel.size.zw;
    if (at.x >= panel.size.x || at.y >= panel.size.y)
        return;
    float2 centre  = float2(at) + 0.5;
    float2 half_   = panel.box.zw * 0.5;
    float2 outside = abs(centre - panel.box.xy - half_) - half_ + panel.look.x;
    float  away    = length(max(outside, float2(0.0))) + min(max(outside.x, outside.y), 0.0) - panel.look.x;
    float  shown   = clamp(0.5 - away, 0.0, 1.0) * panel.look.y;
    if (shown <= 0.0)
        return;
    float4 sum = float4(0.0);
    for (int i = 0; i < samples; ++i) {
        float reach = panel.look.z * sqrt((float(i) + 0.5) / float(samples)), angle = float(i) * turn;
        int2  from  = clamp(int2(floor(centre + reach * float2(cos(angle), sin(angle)))), int2(0), int2(panel.size.xy) - 1);
        sum += unpack_unorm4x8_to_float(source[uint(from.y) * panel.size.x + uint(from.x)]);
    }
    uint   index   = at.y * panel.size.x + at.x;
    float4 glassy  = float4(sum.rgb / float(samples) * panel.look.w, 1.0);
    pixels[index] = pack_float_to_unorm4x8(mix(unpack_unorm4x8_to_float(pixels[index]), glassy, shown));
}
)msl";

/// The interface texture over the image (InterfaceCompose.comp): out = ui + scene * (1 - ui.alpha), the interface being premultiplied.
/// Its entry point is `interface_`: the image in buffer 0, `Target` in buffer 1, the interface in texture 0.
inline constexpr std::string_view interfaceShader = R"msl(#include <metal_stdlib>
using namespace metal;

struct Target {
    uint2 size;    // of the buffer, in pixels
    int2  origin;  // of the texture in the buffer: a popup is not at the top left
};

kernel void interface_(device uint* pixels [[buffer(0)]], constant Target& target [[buffer(1)]], texture2d<float, access::read> ui [[texture(0)]],
                       uint2 at [[thread_position_in_grid]]) {
    // An interface of another size than the target is composed unscaled; what falls outside either one is left as it is.
    int2 texel = int2(at) - target.origin;
    if (any(at >= target.size) || any(texel < int2(0)) || any(texel >= int2(ui.get_width(), ui.get_height())))
        return;
    float4 over  = ui.read(uint2(texel));
    uint   index = at.y * target.size.x + at.x;
    float4 under = unpack_unorm4x8_to_float(pixels[index]).zyxw;
    float4 both  = over + under * (1.0 - over.a);
    pixels[index] = pack_float_to_unorm4x8(float4(both.bgr, 1.0));
}
)msl";

}  // namespace nativerender::metal
