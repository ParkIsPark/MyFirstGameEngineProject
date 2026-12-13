// Shared with the GL 4.0 source in DisplacementShaders.h. TESS_CODE emits
// GLSL directly for glslc and a string literal for the embedded GL compiler.
TESS_CODE(
float edgePixels(vec4 a, vec4 b, int i, int j)
{
    // Inside the near plane the perspective divide can become unbounded.
    // Project the edge at its radial distance, bounded by the near plane.
    // Keep the rule symmetric and identical in the receiver and shadow TCS.
    if (min(a.w, b.w) < uLevelEye.w) {
        vec3 p = receiverPosition(i) - vec3(uLevelEye);
        vec3 q = receiverPosition(j) - vec3(uLevelEye);
        float distanceToEye = max(uLevelEye.w, min(length(p), length(q)));
        float focal = 0.5f * max(uPatchViewport.x * length(vec3(vec4(1,0,0,0) * uLevelProjection)),
                                 uPatchViewport.y * length(vec3(vec4(0,1,0,0) * uLevelProjection)));
        float limit = max(a.w, b.w) <= 0.0f ? 8.0f : 16.0f;
        return min(8.0f * limit, length(p - q) * focal / distanceToEye);
    }
    precise vec2 delta = vec2(a) / a.w - vec2(b) / b.w;
    return length(delta * (0.5f * vec2(uPatchViewport)));
}

bool outsidePlane(vec4 plane)
{
    // A patch just outside the original frustum may displace into view.
    float reach = abs(uDisplacement.x) * max(abs(uDisplacement.y), abs(1.0f - uDisplacement.y));
    float margin = reach * length(vec3(plane * uViewProjection));
    return dot(plane, gl_in[0].gl_Position) < -margin &&
           dot(plane, gl_in[1].gl_Position) < -margin &&
           dot(plane, gl_in[2].gl_Position) < -margin;
}

void patchLevels()
{
    vec4 a = gl_in[0].gl_Position;
    vec4 b = gl_in[1].gl_Position;
    vec4 c = gl_in[2].gl_Position;
    float area = determinant(mat3(vec3(a.x,a.y,a.w), vec3(b.x,b.y,b.w), vec3(c.x,c.y,c.w)));
    // Bound the change of det([x y w]) under independent corner
    // displacements. The linear terms are cofactors, the quadratic and
    // cubic terms use the radius of the projected displacement ball.
    float reach = abs(uDisplacement.x) * max(abs(uDisplacement.y), abs(1.0f - uDisplacement.y));
    vec3 x = vec3(a.x, a.y, a.w);
    vec3 y = vec3(b.x, b.y, b.w);
    vec3 z = vec3(c.x, c.y, c.w);
    vec3 radius = reach * vec3(length(vec3(vec4(1,0,0,0) * uViewProjection)),
                               length(vec3(vec4(0,1,0,0) * uViewProjection)),
                               length(vec3(vec4(0,0,0,1) * uViewProjection)));
    float margin = dot(radius, abs(cross(x,y)) + abs(cross(y,z)) + abs(cross(z,x)));
    margin += dot(radius, radius) * (length(x) + length(y) + length(z) + length(radius));
    bool culled = uPatchViewport.z * area < -margin ||
        outsidePlane(vec4( 1, 0, 0, 1)) || outsidePlane(vec4(-1, 0, 0, 1)) ||
        outsidePlane(vec4( 0, 1, 0, 1)) || outsidePlane(vec4( 0,-1, 0, 1)) ||
        outsidePlane(vec4( 0, 0, 1, uPatchViewport.w)) || outsidePlane(vec4(0, 0,-1, 1));
    // Cull and rasterize in the active view, but use the receiver's exact
    // edge factors and mip footprint even on cube faces and the sun.
    a = receiverClip(0);
    b = receiverClip(1);
    c = receiverClip(2);
    vec3 pixels = vec3(edgePixels(b, c, 1, 2), edgePixels(c, a, 2, 0), edgePixels(a, b, 0, 1));
    vec3 levels = culled ? vec3(0) : clamp(pixels / 8.0f, 1.0f, float(gl_MaxTessGenLevel));
    gl_TessLevelOuter[0] = levels.x;
    gl_TessLevelOuter[1] = levels.y;
    gl_TessLevelOuter[2] = levels.z;
    gl_TessLevelInner[0] = max(levels.x, max(levels.y, levels.z));
    patchPixels = pixels;
}
)
