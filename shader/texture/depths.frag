#version 450

layout (location = 0) out uint fId;

layout (binding = 0) uniform UBO 
{
    float halfW;
    float halfH;
    float maxD;
    float csTh;
    uint useFaceIds;
    uint usePointIds;
    float minD;
    uint padding2;
    float fx;
    float fy;
    float cx;
    float cy;
    float k1;
    float k2;
    float k3;
    float k4;
    uint cameraModel;
    uint pad3;
    uint pad4;
    uint pad5;
} ubo;

layout(binding = 1) buffer NormalData
{
    float fncs[];
};

layout(binding = 2) buffer FaceIdData
{
    uint faceIds[];
};

layout(binding = 3) buffer FaceData
{
    uint faces[];
};

layout(binding = 4) buffer PointMaskData
{
    uint pointMask[];
};

// per-face camera-space plane offset (d = n_cam . p_cam)
layout(binding = 5) buffer FacePlaneData
{
    float faceD[];
};

bool selectedPoint(uint id)
{
    return (pointMask[id / 32u] & (1u << (id % 32u))) != 0u;
}

void main()
{
    uint fid = uint(gl_PrimitiveID);
    if (ubo.useFaceIds != 0)
        fid = faceIds[fid];
    if (ubo.usePointIds != 0) {
        uint p0 = faces[fid * 3 + 0];
        uint p1 = faces[fid * 3 + 1];
        uint p2 = faces[fid * 3 + 2];
        if (!selectedPoint(p0) || !selectedPoint(p1) || !selectedPoint(p2))
            discard;
    }

    // Vulkan samples pixel (u, v) at framebuffer coordinate (u + 0.5, v + 0.5);
    // subtract the half pixel to recover the image coordinate used by CUDA.
    vec2 pixel = gl_FragCoord.xy - 0.5;
    float xd = (pixel.x - ubo.cx) / ubo.fx;
    float yd = (pixel.y - ubo.cy) / ubo.fy;
    vec3 ray;
    if (ubo.cameraModel != 0u)
    {
        // Fisheye: the projected triangles are nonlinear, so the interpolated
        // depth is inaccurate at large angles.  Do what the CUDA projector does:
        // unproject this pixel into a camera ray (Newton) and intersect the
        // face plane: depth = faceD / dot(n_cam, ray).
        float r = sqrt(xd * xd + yd * yd);
        float th = min(r, 1.57079632679);
        for (int i = 0; i < 8; ++i)
        {
            float t2 = th * th;
            float t4 = t2 * t2;
            float t6 = t4 * t2;
            float t8 = t4 * t4;
            float value = th * (1.0 + ubo.k1 * t2 + ubo.k2 * t4 + ubo.k3 * t6 + ubo.k4 * t8) - r;
            float derivative = 1.0 + 3.0 * ubo.k1 * t2 + 5.0 * ubo.k2 * t4 +
                7.0 * ubo.k3 * t6 + 9.0 * ubo.k4 * t8;
            if (abs(derivative) < 1e-8)
                break;
            th = clamp(th - value / derivative, 0.0, 1.57079632679);
        }
        float scale = r > 1e-12 ? tan(th) / r : 1.0;
        ray = vec3(xd * scale, yd * scale, 1.0);
    }
    else
    {
        // Pinhole: intersect the same camera ray with the face plane so the
        // result is independent of the rasterizer's depth interpolation.
        ray = vec3(xd, yd, 1.0);
    }
    float den = fncs[fid * 3 + 0] * ray.x + fncs[fid * 3 + 1] * ray.y + fncs[fid * 3 + 2];
    if (den == 0.0)
        discard;
    float depth = faceD[fid] / den;
    if (!(depth > ubo.minD) || depth >= ubo.maxD)
        discard;
    gl_FragDepth = clamp(depth / ubo.maxD, 0.0, 1.0);
    fId = gl_PrimitiveID + 1;
}
