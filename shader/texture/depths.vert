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
	// CPU ray-cast (MeshKeypointDepth / fisheye_geometry::unproject) is the
	// reference.  A triangle with a vertex behind the camera plane (z <= 0)
	// folds in the nonlinear fisheye projection and pollutes the depth image,
	// so drop the whole primitive (same as the CUDA rasterizer's z <= 0 test).
	// NaN in the clip position makes the rasterizer discard the triangle.
	// Triangles fully in front are clipped in homogeneous space (w = z), which
	// matches the pinhole projective case exactly.
	if (uvds.z <= 0.0) {
		gl_Position = vec4(uintBitsToFloat(0x7fc00000u));
		return;
	}
	gl_Position.x = (uvds.x - ubo.halfW) / ubo.halfW * uvds.z;
	gl_Position.y = (uvds.y - ubo.halfH) / ubo.halfH * uvds.z;
	gl_Position.z = uvds.z / ubo.maxD * uvds.z;
	gl_Position.w = uvds.z;
}
