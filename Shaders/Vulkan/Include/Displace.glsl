// Edge samples depend only on the two endpoints. At a control vertex all
// incident edges must agree, so use the original map there.
TESS_CODE(
// A split edge uses a single incident face's real UV segment in both
// patches. Never interpolate the independent corner representatives.
vec4 edgeChart(int edge, int i, int j)
{
    return cp[edge].displacementNormal.w != 0.0 ? cp[edge].edgeUV : vec4(cp[i].uv, cp[j].uv);
}

float edgeMip(int edge, int i, int j, vec2 dimensions, bool boundary)
{
    float segments = 2.0 * ceil(gl_TessLevelOuter[edge] * 0.5);
    float pixels = max(patchPixels[edge], 0.0001);
    float subEdgePixels = pixels / segments;
    vec4 chart = boundary ? edgeChart(edge, i, j) : vec4(cp[i].uv, cp[j].uv);
    precise vec2 delta = chart.xy - chart.zw;
    float texelsPerPixel = length(delta * dimensions) / pixels;
    return log2(max(1.0, texelsPerPixel * max(1.0, subEdgePixels)));
}

float heightMip(vec2 tiling)
{
    vec3 w = gl_TessCoord;
    if (max(w.x, max(w.y, w.z)) == 1.0) return 0.0;
    vec2 dimensions = vec2(textureSize(uDisplacementTexture, 0)) * tiling;
    if (w.x == 0.0) return edgeMip(0, 1, 2, dimensions, true);
    if (w.y == 0.0) return edgeMip(1, 2, 0, dimensions, true);
    if (w.z == 0.0) return edgeMip(2, 0, 1, dimensions, true);
    return max(edgeMip(0, 1, 2, dimensions, false),
               max(edgeMip(1, 2, 0, dimensions, false), edgeMip(2, 0, 1, dimensions, false)));
}

void evaluatePosition(vec2 tiling)
{
    vec3 w = gl_TessCoord;
    precise vec3 position = w.x * cp[0].worldPosition + w.y * cp[1].worldPosition + w.z * cp[2].worldPosition;
    precise vec3 normal = w.x * cp[0].shadingNormal + w.y * cp[1].shadingNormal + w.z * cp[2].shadingNormal;
    precise vec2 uv = w.x * cp[0].uv + w.y * cp[1].uv + w.z * cp[2].uv;
    normal *= inversesqrt(max(dot(normal, normal), 1e-20));
    if (uDisplacement.w != 0.0) {
        precise vec3 direction = w.x * cp[0].displacementNormal.xyz + w.y * cp[1].displacementNormal.xyz + w.z * cp[2].displacementNormal.xyz;
        direction *= inversesqrt(max(dot(direction, direction), 1e-20));
        precise vec2 heightUV = uv;
        for (int e = 0; e < 3; ++e) {
            if (w[e] == 1.0) {
                heightUV = cp[e].displacementUV;
                break;
            }
            if (w[e] == 0.0 && max(w.x, max(w.y, w.z)) < 1.0) {
                int i = (e + 1) % 3;
                int j = (e + 2) % 3;
                vec4 chart = edgeChart(e, i, j);
                heightUV = w[i] * chart.xy + w[j] * chart.zw;
            }
        }
        vec2 tiled = heightUV * tiling;
        vec2 addressed = uDisplacement.z != 0.0 ? fract(tiled) : clamp(tiled, 0.0, 1.0);
        float h = textureLod(uDisplacementTexture, addressed, heightMip(tiling)).r;
        position += direction * ((h - uDisplacement.y) * uDisplacement.x);
    }
    vsOut.worldPosition = position;
    vsOut.shadingNormal = normal;
    vsOut.uv = uv;
    gl_Position = uViewProjection * vec4(position, 1.0);
}
)
