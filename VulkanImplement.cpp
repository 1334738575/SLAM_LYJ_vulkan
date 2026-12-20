#include "VulkanImplement.h"

#include <mutex>
#include <unordered_map>
#include <utility>


NSP_VULKAN_LYJ_BEGIN

namespace {

	std::mutex& commandPoolMutex(VkCommandPool commandPool)
	{
		static std::mutex mapMutex;
		static std::unordered_map<VkCommandPool, std::shared_ptr<std::mutex>> mutexes;
		std::lock_guard<std::mutex> lock(mapMutex);
		auto& mutex = mutexes[commandPool];
		if (!mutex)
			mutex.reset(new std::mutex());
		return *mutex;
	}

	std::mutex& queueSubmitMutex(VkQueue queue)
	{
		static std::mutex mapMutex;
		static std::unordered_map<VkQueue, std::shared_ptr<std::mutex>> mutexes;
		std::lock_guard<std::mutex> lock(mapMutex);
		auto& mutex = mutexes[queue];
		if (!mutex)
			mutex.reset(new std::mutex());
		return *mutex;
	}

} // namespace

VKImp::VKImp(VkCommandBufferUsageFlags _cmdUsageFlag)
	:m_usageFlag(_cmdUsageFlag)
{
	m_device = GetLYJVKInstance()->m_device;
}
VKImp::~VKImp()
{
	// Command buffers submitted by run() may still be in flight. Callers that
	// own a one-shot command buffer use runAndWait(), while persistent command
	// buffers are released explicitly by their owning cache.
}
// 头文件里没有声明 inline，这里不能加，否则其它 TU 可能链接不到该符号
void VKImp::setCmds(std::vector<VKCommandAbr*> _cmds)
{
	m_cmds = std::move(_cmds);
	m_needBuild = true;
}
void VKImp::signalFence(VkQueue queue, VkFence fence)
{
	std::lock_guard<std::mutex> lock(queueSubmitMutex(queue));
	VK_CHECK_RESULT(vkQueueSubmit(queue, 0, nullptr, fence));
}
void VKImp::run(VkQueue _queue, VkFence _fence, std::vector<VkSemaphore> _waitSemaphores, std::vector<VkSemaphore> _signalSemaphores,
	const VkPipelineStageFlags* _waitStageMask)
{
	if (_queue == VK_NULL_HANDLE) {
		std::cerr << "VKImp::run: queue is null" << std::endl;
		return;
	}
	if (m_commandBuffer == VK_NULL_HANDLE) {
		m_commandPool = GetLYJVKInstance()->getCommandPool(_queue);
		VkCommandBufferAllocateInfo cmdBufferAllocateInfo{};
		cmdBufferAllocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		cmdBufferAllocateInfo.commandPool = m_commandPool;
		cmdBufferAllocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cmdBufferAllocateInfo.commandBufferCount = 1;
		std::lock_guard<std::mutex> lock(commandPoolMutex(m_commandPool));
		VK_CHECK_RESULT(vkAllocateCommandBuffers(m_device, &cmdBufferAllocateInfo, &m_commandBuffer));
	}
	if (m_needBuild) {
		build();
		m_needBuild = false;
	}
	// 等待信号量时必须给 pWaitDstStageMask 一个合法值，否则是非法用法
	std::vector<VkPipelineStageFlags> defaultWaitStages;
	if (!_waitStageMask && !_waitSemaphores.empty()) {
		defaultWaitStages.assign(_waitSemaphores.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
		_waitStageMask = defaultWaitStages.data();
	}
	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &m_commandBuffer;
	submitInfo.waitSemaphoreCount = static_cast<uint32_t>(_waitSemaphores.size());
	submitInfo.pWaitSemaphores = _waitSemaphores.empty() ? nullptr : _waitSemaphores.data();
	submitInfo.pWaitDstStageMask = _waitStageMask;
	submitInfo.signalSemaphoreCount = static_cast<uint32_t>(_signalSemaphores.size());
	submitInfo.pSignalSemaphores = _signalSemaphores.empty() ? nullptr : _signalSemaphores.data();
	std::lock_guard<std::mutex> lock(queueSubmitMutex(_queue));
	VK_CHECK_RESULT(vkQueueSubmit(_queue, 1, &submitInfo, _fence));
}
void VKImp::runAndWait(VkQueue _queue, VkFence _fence)
{
	if (_queue == VK_NULL_HANDLE)
		return;
	if (_fence != VK_NULL_HANDLE)
	{
		run(_queue, _fence);
		VK_CHECK_RESULT(vkWaitForFences(m_device, 1, &_fence, VK_TRUE, UINT64_MAX));
	}
	else
	{
		VKFence fence;
		run(_queue, fence.ptr());
		fence.wait();
	}
	destroy();
}
void VKImp::destroy()
{
	if (m_commandBuffer) {
		std::lock_guard<std::mutex> lock(commandPoolMutex(m_commandPool));
		vkFreeCommandBuffers(m_device, m_commandPool, 1, &m_commandBuffer);
		m_commandBuffer = VK_NULL_HANDLE;
	}
	m_commandPool = VK_NULL_HANDLE;
	m_needBuild = true;
}
bool VKImp::build()
{
	std::lock_guard<std::mutex> lock(commandPoolMutex(m_commandPool));
	VkCommandBufferBeginInfo cmdBufferBeginInfo{};
	cmdBufferBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cmdBufferBeginInfo.flags = m_usageFlag;
	VK_CHECK_RESULT(vkBeginCommandBuffer(m_commandBuffer, &cmdBufferBeginInfo));
	for (auto& cmd : m_cmds)
	{
		cmd->record(m_commandBuffer);
	}
	VK_CHECK_RESULT(vkEndCommandBuffer(m_commandBuffer));
	return true;
}




VKImpPresent::VKImpPresent()
{
}
VKImpPresent::~VKImpPresent()
{
}

VkResult VKImpPresent::present(VkQueue _queue,
	std::vector<VkSwapchainKHR>& _swapChains, std::vector<uint32_t>& _imageIndexs,
	std::vector<VkSemaphore>& _waitSemaphores)
{
	VkPresentInfoKHR presentInfo{};
	presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	presentInfo.waitSemaphoreCount = static_cast<uint32_t>(_waitSemaphores.size());
	presentInfo.pWaitSemaphores = _waitSemaphores.empty() ? nullptr : _waitSemaphores.data();
	presentInfo.swapchainCount = static_cast<uint32_t>(std::min(_swapChains.size(), _imageIndexs.size()));
	presentInfo.pSwapchains = _swapChains.data();
	presentInfo.pImageIndices = _imageIndexs.data();
	std::lock_guard<std::mutex> lock(queueSubmitMutex(_queue));
	return vkQueuePresentKHR(_queue, &presentInfo);
}







NSP_VULKAN_LYJ_END
