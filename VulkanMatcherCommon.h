#pragma once

#include "VulkanDefines.h"
#include <array>
#include <memory>

NSP_VULKAN_LYJ_BEGIN
namespace matcher {

template <typename T>
void destroyPtr(std::shared_ptr<T>& ptr)
{
	if (ptr) {
		ptr->destroy();
		ptr.reset();
	}
}

inline bool ensureVulkan()
{
	return GetLYJVKInstance()->init() == VK_SUCCESS;
}

inline VkQueue getComputeQueue(unsigned int queueIndex)
{
	auto* instance = GetLYJVKInstance();
	VkQueue queue = instance->getComputeQueue(static_cast<int>(queueIndex));
	if (queue == VK_NULL_HANDLE)
		queue = instance->getComputeQueue(0);
	return queue;
}

inline void setIdentity(std::array<float, 12>& transform)
{
	transform.fill(0.0f);
	transform[0] = 1.0f;
	transform[4] = 1.0f;
	transform[8] = 1.0f;
}

inline void copyTransform(std::array<float, 12>& destination, const float* source)
{
	if (source)
		std::copy(source, source + 12, destination.begin());
}

inline void makeTransformRows(float* rows, const std::array<float, 12>& transform)
{
	rows[0] = transform[0];
	rows[1] = transform[3];
	rows[2] = transform[6];
	rows[3] = transform[9];
	rows[4] = transform[1];
	rows[5] = transform[4];
	rows[6] = transform[7];
	rows[7] = transform[10];
	rows[8] = transform[2];
	rows[9] = transform[5];
	rows[10] = transform[8];
	rows[11] = transform[11];
}

inline void initializeComputeBuffer(std::shared_ptr<VKBufferDevice>& buffer, VkDeviceSize size)
{
	// Repeated descriptor reads stay in device memory on discrete GPUs.
	if (GetLYJVKInstance()->m_devProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
		buffer = std::make_shared<VKBufferHostStorage>();
	else
		buffer = std::make_shared<VKBufferCompute>();
	buffer->resize(size);
}

template <typename T>
void uploadValues(VKBufferDevice& buffer, const T* values, size_t count, VkQueue queue)
{
	if (count)
		buffer.upload(count * sizeof(T), const_cast<T*>(values), queue);
}

inline void downloadMatches(VKBufferHostStorage& output, int queryCount, int trainCount,
	short* matched2to1, short* matched1to2)
{
	const auto* gpuMatches = static_cast<const int*>(output.download(queryCount * sizeof(int)));
	if (!gpuMatches)
		return;
	for (int i = 0; i < queryCount; ++i) {
		const int match = gpuMatches[i];
		if (match < 0 || match >= trainCount)
			continue;
		matched2to1[i] = static_cast<short>(match);
		if (matched1to2 && matched1to2[match] == -1)
			matched1to2[match] = static_cast<short>(i);
	}
}

} // namespace matcher

class MatcherDispatch
{
public:
	void run(VKPipelineCompute& pipeline, VkQueue queue, uint32_t queryCount)
	{
		constexpr uint32_t localSize = 64;
		const uint32_t groups = (queryCount + localSize - 1) / localSize;
		if (groups != groupCount) {
			pipeline.setRunKernel(queryCount, 1, 1, localSize, 1, 1);
			submission.setCmds({ &pipeline, &toHost });
			groupCount = groups;
		}
		submission.run(queue, fence.ptr());
		fence.wait();
		fence.reset();
	}

	void destroy() { submission.destroy(); }

private:
	VKImp submission{ 0 };
	VKFence fence;
	VKCommandMemoryBarrier toHost{ VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT };
	uint32_t groupCount = 0;
};

NSP_VULKAN_LYJ_END
