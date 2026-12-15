#version 450
layout(location=0) in vec2 vUV;
layout(location=0) out vec4 oHDR;
layout(std140) uniform FSParams {
    mat4 uViewProjection;
    vec3 uEye;
    vec3 uCameraRight;
    vec3 uCameraUp;
    vec3 uCameraBackward;
    vec4 uFrustum;
    float uNearDistance;
};

vec2 lineDistance(vec2 worldXZ, float spacing)
{
    return abs(fract(worldXZ / spacing + 0.5) - 0.5) * spacing;
}

float lineCoverage(float pixelDistance)
{
    return 1.0 - smoothstep(0.35, 1.15, pixelDistance);
}

void main()
{
    // Depth 1 fails the Less test even where SceneDepth is clear.
    gl_FragDepth = 1.0;
    oHDR = vec4(0.0);
    float x = mix(uFrustum.x, uFrustum.y, vUV.x);
    float y = mix(uFrustum.z, uFrustum.w, vUV.y);
    bool ortho = uNearDistance < 0.0;
    vec3 origin = ortho ? uEye + x * uCameraRight + y * uCameraUp : uEye;
    vec3 ray = ortho ? -uCameraBackward : normalize(-uNearDistance * uCameraBackward + x * uCameraRight + y * uCameraUp);

    float maxDistance = ortho ? max(1000.0, abs(origin.y) * 2.0 + 1.0) : 90.0;
    float rayY = (ray.y < 0.0 ? -1.0 : 1.0) * max(abs(ray.y), 0.0001);
    float distanceToGrid = -origin.y / rayY;
    vec3 hit = origin + clamp(distanceToGrid, 0.0, maxDistance) * ray;
    hit.y = 0.0;
    vec2 footprint = max(fwidth(hit.xz), vec2(0.0001));
    if (abs(ray.y) < 0.0001 || distanceToGrid <= 0.0 || distanceToGrid >= maxDistance)
        return;

    vec4 clip = uViewProjection * vec4(hit, 1.0);
    if (clip.w <= 0.0)
        return;
    float depth = clip.z / clip.w;
    if (depth < 0.0 || depth > 1.0)
        return;

    vec2 minor = lineDistance(hit.xz, 1.0) / footprint;
    vec2 major = lineDistance(hit.xz, 10.0) / footprint;
    vec2 axes = abs(hit.xz) / footprint;
    float minorAlpha = 0.26 * lineCoverage(min(minor.x, minor.y));
    float majorAlpha = 0.44 * lineCoverage(min(major.x, major.y) / 1.35);
    float xAlpha = 0.68 * lineCoverage(axes.y / 1.5);
    float zAlpha = 0.68 * lineCoverage(axes.x / 1.5);
    float fade = (ortho ? 1.0 : (1.0 - smoothstep(20.0, maxDistance, distanceToGrid)))
        * smoothstep(0.015, 0.14, abs(ray.y));
    float alpha = max(max(minorAlpha, majorAlpha), max(xAlpha, zAlpha)) * fade;
    if (alpha <= 0.0)
        return;

    vec3 color = mix(vec3(0.045, 0.052, 0.065), vec3(0.095, 0.11, 0.135), majorAlpha / 0.44);
    color = mix(color, vec3(0.43, 0.065, 0.052), xAlpha / 0.68);
    color = mix(color, vec3(0.039, 0.12, 0.53), zAlpha / 0.68);
    gl_FragDepth = depth;
    oHDR = vec4(color, alpha);
}
