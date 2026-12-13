// Shared with the GL 4.0 source in DisplacementShaders.h. TESS_CODE emits
// GLSL directly for glslc and a string literal for the embedded GL compiler.
TESS_CODE(
float edgePixels(vec4 a, vec4 b)
{
    // Never divide by zero at the eye plane. Saturate a crossing edge.
    if (min(a.w, b.w) <= 0.00001f) return 8.0f * float(gl_MaxTessGenLevel);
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
    bool culled = uPatchViewport.z * area < 0.0f ||
        outsidePlane(vec4( 1, 0, 0, 1)) || outsidePlane(vec4(-1, 0, 0, 1)) ||
        outsidePlane(vec4( 0, 1, 0, 1)) || outsidePlane(vec4( 0,-1, 0, 1)) ||
        outsidePlane(vec4( 0, 0, 1, uPatchViewport.w)) || outsidePlane(vec4(0, 0,-1, 1));
    // Cull and rasterize in the active view, but use the receiver's exact
    // edge factors and mip footprint even on cube faces and the sun.
    a = receiverClip(0);
    b = receiverClip(1);
    c = receiverClip(2);
    vec3 pixels = vec3(edgePixels(b, c), edgePixels(c, a), edgePixels(a, b));
    vec3 levels = culled ? vec3(0) : clamp(pixels / 8.0f, 1.0f, float(gl_MaxTessGenLevel));
    gl_TessLevelOuter[0] = levels.x;
    gl_TessLevelOuter[1] = levels.y;
    gl_TessLevelOuter[2] = levels.z;
    gl_TessLevelInner[0] = max(levels.x, max(levels.y, levels.z));
    patchPixels = pixels;
}
)
