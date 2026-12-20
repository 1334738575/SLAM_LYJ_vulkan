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

bool selectedPoint(uint id)
{
    return (pointMask[id / 32u] & (1u << (id % 32u))) != 0u;
}

void main() 
{
    if (gl_FragCoord.z * ubo.maxD <= ubo.minD)
        discard;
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
    if (fncs[fid * 3 + 2] >= ubo.csTh)
        discard;

	fId = gl_PrimitiveID + 1;
}
