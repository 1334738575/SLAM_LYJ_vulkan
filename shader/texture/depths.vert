#version 450

layout (location = 0) in vec3 uvds;
// layout (location = 1) in vec3 normals;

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

out gl_PerVertex 
{
    vec4 gl_Position;   
};

void main() 
{
	// Emit a proper homogeneous clip-space position: w = camera-space z.
	// With w = 1 the hardware only clips the already-divided NDC position,
	// so vertices behind the camera plane (z <= 0, they occur when the
	// camera is inside the mesh) kept their mirrored projection and the
	// triangles crossing z = 0 smeared across the whole depth image.
	// Dividing by w in the clipper gives the correct near-plane clipping.
	gl_Position.x = (uvds.x - ubo.halfW) / ubo.halfW * uvds.z;
	gl_Position.y = (uvds.y - ubo.halfH) / ubo.halfH * uvds.z;
	gl_Position.z = uvds.z / ubo.maxD * uvds.z;
	gl_Position.w = uvds.z;
}
