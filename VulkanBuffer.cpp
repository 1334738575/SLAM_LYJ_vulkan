#include "VulkanBuffer.h"
#include "VulkanCommon.h"
#include "VulkanImplement.h"
#include "VulkanCommand.h"

NSP_VULKAN_LYJ_BEGIN

VKBufferAbr::VKBufferAbr()
{
	m_device = GetLYJVKInstance()->m_device;
}
VKBufferAbr::~VKBufferAbr()
{
	// destroy();
}
void VKBufferAbr::resize(VkDeviceSize _size)
{
	if (_size == 0)
		return;
	if (_size <= m_size && m_buffer && m_memory) {
		m_bufferInfo.range = std::max(m_bufferInfo.range, _size);
		return;
	}
	destroy(true, false);
	m_size = (_size + 63) / 64 * 64;
	if (m_size < _size || createVkBuffer() != VK_SUCCESS || createVkMemory() != VK_SUCCESS)
		return destroy();
	if (vkBindBufferMemory(m_device, m_buffer, m_memory, 0) != VK_SUCCESS)
		return destroy();
	setupDescriptor(_size, 0);
}
VkResult VKBufferAbr::createVkBuffer()
{
	VkBufferCreateInfo bufferCreateInfo{};
	bufferCreateInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufferCreateInfo.usage = m_bufferUsageFlags;
	bufferCreateInfo.size = m_size;
	// VK_SHARING_MODE_EXCLUSIVE = 0, 资源被队列访问时独占
	// VK_SHARING_MODE_CONCURRENT = 1, 允许多个队列访问
	bufferCreateInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	return vkCreateBuffer(m_device, &bufferCreateInfo, nullptr, &m_buffer);
}
VkResult VKBufferAbr::createVkMemory()
{
	VkMemoryRequirements memoryRequires;
	vkGetBufferMemoryRequirements(m_device, m_buffer, &memoryRequires);
	if (m_memory && m_capacity >= memoryRequires.size && m_memoryType != UINT32_MAX &&
		(memoryRequires.memoryTypeBits & (1u << m_memoryType)))
		return VK_SUCCESS;
	destroy(false, true);
	VkMemoryAllocateInfo memoryAllocateInfo{};
	memoryAllocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memoryAllocateInfo.allocationSize = memoryRequires.size;
	auto* instance = GetLYJVKInstance();
	uint32_t type = instance->getMemoryTypeIndex(memoryRequires.memoryTypeBits, m_memoryPropertyFlags);
	if (type == UINT32_MAX && (m_memoryPropertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
		type = instance->getMemoryTypeIndex(memoryRequires.memoryTypeBits,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	}
	if (type == UINT32_MAX)
		return VK_ERROR_FEATURE_NOT_PRESENT;
	memoryAllocateInfo.memoryTypeIndex = type;
	const VkResult result = vkAllocateMemory(m_device, &memoryAllocateInfo, nullptr, &m_memory);
	if (result == VK_SUCCESS) {
		m_capacity = memoryRequires.size;
		m_memoryType = type;
		m_allocatedFlags = instance->m_memProperties.memoryTypes[type].propertyFlags;
	}
	return result;
}
VkResult VKBufferAbr::syncMappedRange(VkDeviceSize size, VkDeviceSize offset, bool hostWrite)
{
	if (!size || (m_allocatedFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
		return VK_SUCCESS;
	// Each buffer owns a dedicated, fully mapped allocation. The last atom can be partial.
	if (offset >= m_capacity || (size != VK_WHOLE_SIZE && size > m_capacity - offset))
		return VK_ERROR_MEMORY_MAP_FAILED;
	const VkDeviceSize atom = GetLYJVKInstance()->m_devProperties.limits.nonCoherentAtomSize;
	const VkDeviceSize end = size == VK_WHOLE_SIZE ? m_capacity : std::min(m_capacity, (offset + size + atom - 1) / atom * atom);
	VkMappedMemoryRange range{};
	range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
	range.memory = m_memory;
	range.offset = offset - offset % atom;
	range.size = end - range.offset;
	if (hostWrite)
		return vkFlushMappedMemoryRanges(m_device, 1, &range);
	return vkInvalidateMappedMemoryRanges(m_device, 1, &range);
}
VkResult VKBufferAbr::flush(VkDeviceSize size, VkDeviceSize offset)
{
	return syncMappedRange(size, offset, true);
}
VkResult VKBufferAbr::invalidate(VkDeviceSize size, VkDeviceSize offset)
{
	return syncMappedRange(size, offset, false);
}
void VKBufferAbr::setupDescriptor(VkDeviceSize size, VkDeviceSize offset)
{
	m_bufferInfo.offset = offset;
	m_bufferInfo.buffer = m_buffer;
	m_bufferInfo.range = size;
}

VKBufferTrans::VKBufferTrans()
{
	m_bufferUsageFlags = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	m_memoryPropertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	m_type = BUFFERTYPE::TRANSFER;
}
VKBufferTrans::~VKBufferTrans()
{
}
void* VKBufferTrans::mapGPU2CPU(VkDeviceSize size)
{
	resize(size);
	if (!m_memory)
		return nullptr;
	if (!m_mapped && vkMapMemory(m_device, m_memory, 0, VK_WHOLE_SIZE, 0, &m_mapped) != VK_SUCCESS) {
		m_mapped = nullptr;
		return nullptr;
	}
	return m_mapped;
}
void VKBufferTrans::upload(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (!_data || !_size || !mapGPU2CPU(_size))
		return;
	memcpy(m_mapped, _data, static_cast<size_t>(_size));
	VK_CHECK_RESULT(flush(_size));
}
void VKBufferTrans::download(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_data && _size) {
		if (const void* src = download(_size, _queue, _fence))
			memcpy(_data, src, static_cast<size_t>(_size));
	}
}
void* VKBufferTrans::download(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	if (!mapGPU2CPU(_size))
		return nullptr;
	VK_CHECK_RESULT(invalidate(_size));
	return m_mapped;
}
VkResult VKBufferTrans::invalidateHost(VkDeviceSize size, VkDeviceSize offset)
{
	return invalidate(size, offset);
}
void VKBufferTrans::resetData(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	if (!_size || !mapGPU2CPU(_size))
		return;
	memset(m_mapped, 0, static_cast<size_t>(_size));
	VK_CHECK_RESULT(flush(_size));
}
void VKBufferTrans::destroy(bool _bf, bool _mem)
{
	if (m_mapped)
		unmapGPU2CPU();
	if (m_buffer && _bf)
	{
		vkDestroyBuffer(m_device, m_buffer, nullptr);
		m_buffer = VK_NULL_HANDLE;
		m_size = 0;
		m_bufferInfo = VkDescriptorBufferInfo{};
	}
	if (m_memory && _mem)
	{
		vkFreeMemory(m_device, m_memory, nullptr);
		m_memory = VK_NULL_HANDLE;
		m_capacity = 0;
	}
}
void VKBufferTrans::unmapGPU2CPU()
{
	if (m_mapped)
	{
		vkUnmapMemory(m_device, m_memory);
		m_mapped = nullptr;
	}
}

VKBufferDownload::VKBufferDownload()
{
	m_memoryPropertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
}
VKBufferDownload::~VKBufferDownload()
{
}

VKBufferDevice::VKBufferDevice()
{
	m_memoryPropertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
}
VKBufferDevice::~VKBufferDevice()
{
}
void VKBufferDevice::upload(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_queue == VK_NULL_HANDLE)
	{
		std::cout << "need queue!" << std::endl;
		return;
	}
	if (!_size || !_data)
		return;
	resize(_size);
	if (!m_buffer)
		return;
	if (!m_bufferCopy)
		m_bufferCopy = std::make_shared<VKBufferTrans>();
	m_bufferCopy->upload(_size, _data);
	if (!m_bufferCopy->getBuffer())
		return;

	// Queue submission makes prior host writes visible to the transfer.
	VKCommandTransfer copy(m_bufferCopy->getBuffer(), m_buffer, _size);
	VKCommandBufferBarrier ready({ m_buffer },
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
	VKImp submit(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
	submit.setCmds({ &copy, &ready });
	submit.runAndWait(_queue, _fence);
}
VKBufferTrans* VKBufferDevice::appendDownload(VKCommandList& commands, VkDeviceSize size)
{
	if (!m_buffer || !size || size > m_size)
		return nullptr;
	if (!m_bufferCopy)
		m_bufferCopy = std::make_shared<VKBufferDownload>();
	m_bufferCopy->resize(size);
	if (!m_bufferCopy->getBuffer())
		return nullptr;
	commands.add(std::make_shared<VKCommandBufferBarrier>(std::vector<VkBuffer>{ m_buffer },
		VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
		VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT));
	commands.add(std::make_shared<VKCommandTransfer>(m_buffer, m_bufferCopy->getBuffer(), size));
	commands.add(std::make_shared<VKCommandBufferBarrier>(std::vector<VkBuffer>{ m_bufferCopy->getBuffer() },
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT));
	return m_bufferCopy.get();
}
void VKBufferDevice::download(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_data) {
		if (const void* src = download(_size, _queue, _fence))
			memcpy(_data, src, static_cast<size_t>(_size));
	}
}
void* VKBufferDevice::download(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	VKCommandList commands;
	if (!_queue || !appendDownload(commands, _size))
		return nullptr;
	VKImp submit(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
	submit.setCmds({ &commands });
	submit.runAndWait(_queue, _fence);
	return m_bufferCopy->download(_size);
}
void VKBufferDevice::resetData(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	if (_queue == VK_NULL_HANDLE)
	{
		std::cout << "need queue!" << std::endl;
		return;
	}
	if (_size == 0 && m_size == 0)
		return;
	if (_size != 0)
		resize(_size);
	if (!m_buffer)
		return;

	LYJ_VK::VKCommandBufferBarrier cmdBufferBarrierSrc(
		{ m_buffer },
		VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
		VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
	LYJ_VK::VKCommandBufferBarrier cmdBufferBarrierDst(
		{ m_buffer },
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
	LYJ_VK::VKCommandFiller cmdFiller(m_buffer, m_size);

	LYJ_VK::VKImp vkImp(0);
	vkImp.setCmds({ &cmdBufferBarrierSrc, &cmdFiller, &cmdBufferBarrierDst });
	vkImp.runAndWait(_queue, _fence);
}
void VKBufferDevice::invalidateBufferCopy(VkDeviceSize size)
{
	if (m_bufferCopy)
		VK_CHECK_RESULT(m_bufferCopy->invalidateHost(size));
}
void VKBufferDevice::releaseBufferCopy()
{
	if (m_bufferCopy)
		m_bufferCopy->destroy();
	m_bufferCopy.reset();
}
void VKBufferDevice::destroy(bool _bf, bool _mem)
{
	if (m_bufferCopy)
		m_bufferCopy->destroy();
	if (m_buffer && _bf)
	{
		vkDestroyBuffer(m_device, m_buffer, nullptr);
		m_buffer = VK_NULL_HANDLE;
		m_size = 0;
		m_bufferInfo = VkDescriptorBufferInfo{};
	}
	if (m_memory && _mem)
	{
		vkFreeMemory(m_device, m_memory, nullptr);
		m_memory = VK_NULL_HANDLE;
		m_capacity = 0;
	}
}

VKBufferHost::VKBufferHost()
{
	// 每次 upload 只做一次 memcpy；HOST_COHERENT 省掉 flush，读取时再做 invalidate
	m_memoryPropertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}
VKBufferHost::~VKBufferHost()
{
}
void* VKBufferHost::hostPtr(bool _bWrite)
{
	if (m_buffer == VK_NULL_HANDLE || m_memory == VK_NULL_HANDLE)
		return nullptr;
	if (m_hostMapped == nullptr) {
		if (vkMapMemory(m_device, m_memory, 0, VK_WHOLE_SIZE, 0, &m_hostMapped) != VK_SUCCESS) {
			m_hostMapped = nullptr;
			return nullptr;
		}
	}
	if (!_bWrite)
		VK_CHECK_RESULT(invalidate());
	return m_hostMapped;
}
void VKBufferHost::upload(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_data == nullptr || _size == 0)
		return;
	resize(_size);
	void* dst = hostPtr(true);
	if (dst == nullptr)
		return;
	memcpy(dst, _data, static_cast<size_t>(_size));
	VK_CHECK_RESULT(flush(_size));
	if (_fence && _queue)
		VKImp::signalFence(_queue, _fence);
}
void VKBufferHost::download(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_data == nullptr || _size == 0 || _size > m_size)
		return;
	const void* src = hostPtr(false);
	if (src == nullptr)
		return;
	memcpy(_data, src, static_cast<size_t>(_size));
}
void* VKBufferHost::download(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	resize(_size);
	return hostPtr(false);
}
void VKBufferHost::resetData(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	if (_size == 0 || m_size == 0)
		return;
	void* dst = hostPtr(true);
	if (dst == nullptr)
		return;
	memset(dst, 0, static_cast<size_t>(std::min(_size, m_size)));
	VK_CHECK_RESULT(flush(std::min(_size, m_size)));
}
void VKBufferHost::releaseBufferCopy()
{
}
void VKBufferHost::destroy(bool _bf, bool _mem)
{
	if (m_hostMapped != nullptr && m_memory != VK_NULL_HANDLE) {
		vkUnmapMemory(m_device, m_memory);
	}
	m_hostMapped = nullptr;
	VKBufferDevice::destroy(_bf, _mem);
}

VKBufferCompute::VKBufferCompute()
{
	m_bufferUsageFlags = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	m_type = BUFFERTYPE::COMPUTE;
}
VKBufferCompute::~VKBufferCompute()
{
}

VKBufferHostStorage::VKBufferHostStorage(bool preferCached)
{
	m_bufferUsageFlags = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	m_type = BUFFERTYPE::COMPUTE;
	if (preferCached)
		m_memoryPropertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
}

VKBufferUniform::VKBufferUniform()
{
	m_bufferUsageFlags = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	m_type = BUFFERTYPE::UNIFORM;
}
VKBufferUniform::~VKBufferUniform()
{
}

VKBufferVertex::VKBufferVertex()
{
	m_bufferUsageFlags = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	m_type = BUFFERTYPE::VERTEX;
}
VKBufferVertex::~VKBufferVertex()
{
}

VKBufferIndex::VKBufferIndex()
{
	m_bufferUsageFlags = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	m_type = BUFFERTYPE::INDEX;
}
VKBufferIndex::~VKBufferIndex()
{
}

VKBufferImage::VKBufferImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type)
{
	create(_w, _h, _c, _step, _imageValueType, _type);
}
VKBufferImage::VKBufferImage(VkImage _image, VkImageView _imageView, uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type)
{
	create(_image, _imageView, _w, _h, _c, _step, _imageValueType, _type);
}
VKBufferImage::~VKBufferImage()
{
}
void VKBufferImage::upload(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_queue == VK_NULL_HANDLE)
	{
		std::cout << "need queue!" << std::endl;
		return;
	}
	if (_data == nullptr || _size < m_size)
	{
		std::cout << "insufficient image data!" << std::endl;
		return;
	}
	if (m_bufferCopy == nullptr)
		m_bufferCopy.reset(new VKBufferTrans());
	m_bufferCopy->upload(m_size, _data);
	if (!m_bufferCopy->getBuffer())
		return;

	// VKCommandTransfer 的 BUFFER2IMAGE 分支里已经插入了 UNDEFINED -> TRANSFER_DST_OPTIMAL 的布局转换，
	// 这里不要再额外插一条（oldLayout 会被写成 UNDEFINED，而图像实际布局已不是它，属于非法用法）
	LYJ_VK::VKCommandImageBarrier cmdImageBarrier2(
		{ m_image },
		{ m_subResourceRange },
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
	LYJ_VK::VKCommandTransfer cmdTransfer(m_bufferCopy->getBuffer(), m_image,
		{ m_width, m_height, 1 }, m_subResourceRange);
	LYJ_VK::VKImp vkImp(0);
	vkImp.setCmds({ &cmdTransfer, &cmdImageBarrier2 });
	vkImp.runAndWait(_queue, _fence);
}
void VKBufferImage::download(VkDeviceSize _size, void* _data, VkQueue _queue, VkFence _fence)
{
	if (_data) {
		if (const void* src = download(_size, _queue, _fence))
			memcpy(_data, src, static_cast<size_t>(m_size));
	}
}
void* VKBufferImage::download(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	VKCommandList commands;
	if (!_queue || !appendDownload(commands, _size))
		return nullptr;
	VKImp submit(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
	submit.setCmds({ &commands });
	submit.runAndWait(_queue, _fence);
	return m_bufferCopy->download(m_size);
}
VKBufferTrans* VKBufferImage::appendDownload(VKCommandList& commands, VkDeviceSize size)
{
	if (!m_image || size < m_size)
		return nullptr;
	if (!m_bufferCopy)
		m_bufferCopy = std::make_shared<VKBufferDownload>();
	m_bufferCopy->resize(m_size);
	if (!m_bufferCopy->getBuffer())
		return nullptr;

	VkImageLayout imgLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	VkAccessFlags srcAccess = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	if (m_type == BUFFERTYPE::SAMPLER && m_ownsImage) {
		imgLayout = VK_IMAGE_LAYOUT_GENERAL;
		srcAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		dstStage = srcStage;
	}
	if (m_type == BUFFERTYPE::DEPTH)
	{
		if (m_imageInfo.imageLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			imgLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			srcAccess = VK_ACCESS_SHADER_READ_BIT;
			srcStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
			dstStage = srcStage;
		}
		else
		{
			imgLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			srcAccess = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			srcStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			dstStage = srcStage;
		}
	}
	const std::vector<VkImage> images{ m_image };
	const std::vector<VkImageSubresourceRange> ranges{ m_subResourceRange };
	commands.add(std::make_shared<VKCommandImageBarrier>(images, ranges,
		srcAccess, VK_ACCESS_TRANSFER_READ_BIT, imgLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		srcStage, VK_PIPELINE_STAGE_TRANSFER_BIT));
	commands.add(std::make_shared<VKCommandTransfer>(m_image, m_bufferCopy->getBuffer(),
		VkExtent3D{ m_width, m_height, 1 }, m_subResourceRange));
	commands.add(std::make_shared<VKCommandBufferBarrier>(std::vector<VkBuffer>{ m_bufferCopy->getBuffer() },
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT));
	commands.add(std::make_shared<VKCommandImageBarrier>(images, ranges,
		VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, imgLayout,
		VK_PIPELINE_STAGE_TRANSFER_BIT, dstStage));
	return m_bufferCopy.get();
}
void VKBufferImage::invalidateBufferCopy(VkDeviceSize size)
{
	if (m_bufferCopy)
		VK_CHECK_RESULT(m_bufferCopy->invalidateHost(size));
}
void VKBufferImage::resetData(VkDeviceSize _size, VkQueue _queue, VkFence _fence)
{
	return;
}
void VKBufferImage::releaseBufferCopy()
{
	if (m_bufferCopy)
		m_bufferCopy->destroy();
	m_bufferCopy.reset();
}
void VKBufferImage::destroy(bool _bf, bool _mem)
{
	if (m_bufferCopy)
		m_bufferCopy->destroy();
	if (m_image && _bf)
	{
		if (m_ownsImage) {
			if (m_imageInfo.imageView != VK_NULL_HANDLE)
				vkDestroyImageView(m_device, m_imageInfo.imageView, nullptr);
			if (m_imageInfo.sampler != VK_NULL_HANDLE)
				vkDestroySampler(m_device, m_imageInfo.sampler, nullptr);
			vkDestroyImage(m_device, m_image, nullptr);
		}
		m_image = VK_NULL_HANDLE;
		m_imageInfo.imageView = VK_NULL_HANDLE;
		m_imageInfo.sampler = VK_NULL_HANDLE;
	}
	if (m_memory && _mem)
	{
		vkFreeMemory(m_device, m_memory, nullptr);
		m_memory = VK_NULL_HANDLE;
		m_capacity = 0;
	}
}
void VKBufferImage::create(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step,
	IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type)
{
	m_width = _w;
	m_height = _h;
	m_channels = _c;
	m_step = _step;
	m_format = getFormat(_c, _imageValueType, _type);
	m_type = _type;
	if (m_type == BUFFERTYPE::COLOR)
		m_imageUsageFlags = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
	else if (m_type == BUFFERTYPE::COLOR_SAMPLER)
		m_imageUsageFlags = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	else if (m_type == BUFFERTYPE::SAMPLER)
		m_imageUsageFlags = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	else if (m_type == BUFFERTYPE::DEPTH)
		m_imageUsageFlags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	m_memoryPropertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

	m_ownsImage = true;
	m_size = static_cast<VkDeviceSize>(m_width) * m_height * m_channels * m_step;
	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.format = m_format; // VK_FORMAT_R8G8B8A8_UNORM;
	imageInfo.mipLevels = 1;	 // 纹理分辨率层级，依次减半
	imageInfo.arrayLayers = 1;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	// imageInfo.tiling = VK_IMAGE_TILING_LINEAR; //cpu传输, no use, use buffer to trans
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL; // 渲染，深度，颜色附件
	imageInfo.usage = m_imageUsageFlags;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	imageInfo.extent.width = m_width;
	imageInfo.extent.height = m_height;
	imageInfo.extent.depth = 1;
	VK_CHECK_RESULT(vkCreateImage(m_device, &imageInfo, nullptr, &m_image));
	VkMemoryRequirements memRequirements{};
	vkGetImageMemoryRequirements(m_device, m_image, &memRequirements);
	VkMemoryAllocateInfo allocInfo{};
	allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	allocInfo.allocationSize = memRequirements.size;
	allocInfo.memoryTypeIndex = GetLYJVKInstance()->getMemoryTypeIndex(memRequirements.memoryTypeBits, m_memoryPropertyFlags);
	if (allocInfo.memoryTypeIndex == UINT32_MAX) {
		destroy();
		throw std::runtime_error("No compatible Vulkan image memory type");
	}
	VK_CHECK_RESULT(vkAllocateMemory(m_device, &allocInfo, nullptr, &m_memory));
	VK_CHECK_RESULT(vkBindImageMemory(m_device, m_image, m_memory, 0));

	if (m_type == BUFFERTYPE::COLOR || m_type == BUFFERTYPE::COLOR_SAMPLER || m_type == BUFFERTYPE::SAMPLER)
		m_subResourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	else if (m_type == BUFFERTYPE::DEPTH)
		m_subResourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	m_subResourceRange.baseMipLevel = 0;
	m_subResourceRange.baseArrayLayer = 0;
	m_subResourceRange.levelCount = 1;
	m_subResourceRange.layerCount = 1;

	m_imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL; // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	if (m_type == BUFFERTYPE::COLOR || m_type == BUFFERTYPE::COLOR_SAMPLER || m_type == BUFFERTYPE::SAMPLER || m_type == BUFFERTYPE::DEPTH)
	{
		const bool integerFormat = _imageValueType == IMAGEVALUETYPE::UINT32 ||
			_imageValueType == IMAGEVALUETYPE::INT32;
		const bool nearest = m_type == BUFFERTYPE::DEPTH || integerFormat;
		VkSamplerCreateInfo samplerCreateInfo{};
		samplerCreateInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerCreateInfo.maxAnisotropy = 1.f;
		samplerCreateInfo.magFilter = nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
		samplerCreateInfo.minFilter = samplerCreateInfo.magFilter;
		samplerCreateInfo.mipmapMode = nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
		samplerCreateInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerCreateInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerCreateInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerCreateInfo.mipLodBias = 0.f;
		samplerCreateInfo.compareEnable = VK_FALSE;
		samplerCreateInfo.compareOp = VK_COMPARE_OP_NEVER;
		samplerCreateInfo.minLod = 0.f;
		samplerCreateInfo.maxLod = 0.f;
		samplerCreateInfo.maxAnisotropy = 1.0;
		samplerCreateInfo.anisotropyEnable = VK_FALSE;
		samplerCreateInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
		VK_CHECK_RESULT(vkCreateSampler(m_device, &samplerCreateInfo, nullptr, &m_imageInfo.sampler));
	}

	VkImageViewCreateInfo viewCreateInfo{};
	viewCreateInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewCreateInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	viewCreateInfo.format = m_format;
	viewCreateInfo.subresourceRange = m_subResourceRange;
	viewCreateInfo.image = m_image;
	VK_CHECK_RESULT(vkCreateImageView(m_device, &viewCreateInfo, nullptr, &m_imageInfo.imageView));
}
void VKBufferImage::create(VkImage _image, VkImageView _imageView, uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type)
{
	// image / imageView 由调用方（例如 swapchain）持有，destroy 时不能释放
	m_ownsImage = false;
	m_width = _w;
	m_height = _h;
	m_channels = _c;
	m_step = _step;
	m_format = getFormat(_c, _imageValueType, _type);
	m_image = _image;
	m_imageUsageFlags = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	m_memoryPropertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	m_type = _type;
	m_size = static_cast<VkDeviceSize>(m_width) * m_height * m_channels * m_step;
	m_subResourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	m_subResourceRange.baseMipLevel = 0;
	m_subResourceRange.baseArrayLayer = 0;
	m_subResourceRange.levelCount = 1;
	m_subResourceRange.layerCount = 1;
	m_imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	m_imageInfo.imageView = _imageView;
}

VKBufferColorImage::VKBufferColorImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType)
	: VKBufferImage(_w, _h, _c, _step, _imageValueType, BUFFERTYPE::COLOR)
{
}
VKBufferColorImage::VKBufferColorImage(VkImage _image, VkImageView _imageView, uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType)
	: VKBufferImage(_image, _imageView, _w, _h, _c, _step, _imageValueType, BUFFERTYPE::SAMPLER)
{
}
VKBufferColorImage::~VKBufferColorImage()
{
}

VKBufferColorSamplerImage::VKBufferColorSamplerImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType)
	: VKBufferImage(_w, _h, _c, _step, _imageValueType, BUFFERTYPE::COLOR_SAMPLER)
{
}
VKBufferColorSamplerImage::~VKBufferColorSamplerImage()
{
}

VKBufferSamplerImage::VKBufferSamplerImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType)
	: VKBufferImage(_w, _h, _c, _step, _imageValueType, BUFFERTYPE::SAMPLER)
{
}
VKBufferSamplerImage::~VKBufferSamplerImage()
{
}

VKBufferDepthImage::VKBufferDepthImage(uint32_t _w, uint32_t _h)
	: VKBufferImage(_w, _h, 1, 4, IMAGEVALUETYPE::FLOAT32, BUFFERTYPE::DEPTH)
{
}
VKBufferDepthImage::~VKBufferDepthImage()
{
}

NSP_VULKAN_LYJ_END
