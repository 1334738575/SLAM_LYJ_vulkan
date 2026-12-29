#ifndef VULKAN_BUFFER_H
#define VULKAN_BUFFER_H

#include "VulkanCommon.h"
#include <glm/glm.hpp>


NSP_VULKAN_LYJ_BEGIN
class VKCommandList;

class VULKAN_LYJ_API VKBufferAbr
{
public:
	enum class BUFFERTYPE
	{
		DEFAULT,
		TRANSFER,
		UNIFORM,
		COMPUTE,
		VERTEX,
		INDEX,
		COLOR,
		COLOR_SAMPLER,
		SAMPLER,
		DEPTH
	};
	VKBufferAbr();
	~VKBufferAbr();

	void resize(VkDeviceSize _size);
	virtual void upload(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) = 0;
	virtual void download(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) = 0;
	virtual void* download(VkDeviceSize _size, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) = 0;
	virtual void resetData(VkDeviceSize _size = 0, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) = 0;
	virtual void releaseBufferCopy() = 0;
	virtual void destroy(bool _bf = true, bool _mem = true) = 0;
	VkBuffer& getBuffer() { return m_buffer; };
	VkDescriptorBufferInfo* getBufferInfo() { return &m_bufferInfo; };
	VkImage& getImage() { return m_image; };
	VkDescriptorImageInfo* getImageInfo() { return &m_imageInfo; };
	VkBufferUsageFlags& getBufferUsageFlags() { return m_bufferUsageFlags; };
	BUFFERTYPE getType() { return m_type; };
	VkDeviceSize getSize() { return m_size; };

protected:
	VkResult createVkBuffer();
	VkResult createVkMemory();
	VkResult syncMappedRange(VkDeviceSize size, VkDeviceSize offset, bool hostWrite);
	VkResult flush(VkDeviceSize size = VK_WHOLE_SIZE, VkDeviceSize offset = 0);//对device可见
	VkResult invalidate(VkDeviceSize size = VK_WHOLE_SIZE, VkDeviceSize offset = 0);//对host可见
	void setupDescriptor(VkDeviceSize size = VK_WHOLE_SIZE, VkDeviceSize offset = 0);

protected:
	BUFFERTYPE m_type = BUFFERTYPE::DEFAULT;
	VkDevice m_device = VK_NULL_HANDLE;

	VkMemoryPropertyFlags m_memoryPropertyFlags{};
	VkMemoryPropertyFlags m_allocatedFlags{};
	uint32_t m_memoryType = UINT32_MAX;
	VkDeviceSize m_size = 0;
	VkDeviceSize m_capacity = 0;
	VkDeviceMemory m_memory = VK_NULL_HANDLE;

	//buffer
	VkBuffer m_buffer = VK_NULL_HANDLE;
	VkDescriptorBufferInfo m_bufferInfo{};
	VkBufferUsageFlags m_bufferUsageFlags = 0;

	//image
	VkImage m_image = VK_NULL_HANDLE;
	VkDescriptorImageInfo m_imageInfo{};
	VkImageUsageFlags m_imageUsageFlags = 0;
};




class VULKAN_LYJ_API VKBufferTrans : public VKBufferAbr
{
public:
	VKBufferTrans();
	~VKBufferTrans();

	// 通过 VKBufferAbr 继承
	void upload(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void download(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void* download(VkDeviceSize _size, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void resetData(VkDeviceSize _size = 0, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void releaseBufferCopy() override {};
	void destroy(bool _bf = true, bool _mem = true) override;
	VkResult invalidateHost(VkDeviceSize size = VK_WHOLE_SIZE, VkDeviceSize offset = 0);
private:
	void* mapGPU2CPU(VkDeviceSize size);
	void unmapGPU2CPU();

private:
	void* m_mapped = nullptr;
};




class VULKAN_LYJ_API VKBufferDownload : public VKBufferTrans
{
public:
	VKBufferDownload();
	~VKBufferDownload();
};



class VULKAN_LYJ_API VKBufferDevice : public VKBufferAbr
{
public:
	VKBufferDevice();
	~VKBufferDevice();

	// 通过 VKBufferAbr 继承
	void upload(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void download(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void* download(VkDeviceSize _size, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void resetData(VkDeviceSize _size = 0, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void releaseBufferCopy() override;
	void invalidateBufferCopy(VkDeviceSize size = VK_WHOLE_SIZE);
	// The staging buffer belongs to this object. Read it after submission completes.
	VKBufferTrans* appendDownload(VKCommandList& commands, VkDeviceSize size);
	void destroy(bool _bf = true, bool _mem = true) override;
private:


protected:
	std::shared_ptr<VKBufferTrans> m_bufferCopy = nullptr;
};

class VULKAN_LYJ_API VKBufferCompute : public VKBufferDevice
{
public:
	VKBufferCompute();
	~VKBufferCompute();

private:

};

/// <summary>
/// 主机可见（HOST_VISIBLE|HOST_COHERENT）缓冲：CPU 直接读写，不需要 staging 拷贝。
/// 适合 UBO、每帧参数这类“写完马上就要用”的小数据：upload 只是 memcpy，
/// 不会像 VKBufferDevice 那样每次都 vkAllocateCommandBuffers + submit + wait。
/// 同一队列后续的 submit 会自动建立与主机写入的依赖（HOST_COHERENT 内存无需 flush）。
/// </summary>
class VULKAN_LYJ_API VKBufferHost : public VKBufferDevice
{
public:
	VKBufferHost();
	~VKBufferHost();

	// 通过 VKBufferDevice 继承
	void upload(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void download(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void* download(VkDeviceSize _size, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void resetData(VkDeviceSize _size = 0, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void releaseBufferCopy() override;
	void destroy(bool _bf = true, bool _mem = true) override;

protected:
	// 首次调用时 map 并保持映射；读取时会按需要 invalidate
	void* hostPtr(bool _bWrite);

protected:
	void* m_hostMapped = nullptr;
};

class VULKAN_LYJ_API VKBufferHostStorage : public VKBufferHost
{
public:
	explicit VKBufferHostStorage(bool preferCached = false);
};

class VULKAN_LYJ_API VKBufferUniform : public VKBufferHost
{
public:
	VKBufferUniform();
	~VKBufferUniform();

private:

};

class VULKAN_LYJ_API VKBufferVertex : public VKBufferDevice
{
public:
	VKBufferVertex();
	~VKBufferVertex();

private:

};

class VULKAN_LYJ_API VKBufferIndex : public VKBufferDevice
{
public:
	VKBufferIndex();
	~VKBufferIndex();

private:

};

class VULKAN_LYJ_API VKBufferImage : public VKBufferAbr
{
public:
	enum class IMAGEVALUETYPE
	{
		UINT8,
		INT8,
		UINT32,
		INT32,
		FLOAT32
	};

	VKBufferImage() = delete;
	VKBufferImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step,
		IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type);
	VKBufferImage(VkImage _image, VkImageView _imageView,
		uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step,
		IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type); //for tmp
	~VKBufferImage();

	inline const uint32_t getWidth() const { return m_width; };
	inline const uint32_t getHeight() const { return m_height; };
	inline const uint32_t getChannels() const { return m_channels; };
	inline const uint32_t getStep() const { return m_step; };
	inline VkFormat getFormat() const { return m_format; };
	inline const VkImageSubresourceRange& getSubresource() const { return m_subResourceRange; };

	// 通过 VKBufferAbr 继承
	void upload(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void download(VkDeviceSize _size, void* _data, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void* download(VkDeviceSize _size, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void resetData(VkDeviceSize _size = 0, VkQueue _queue = VK_NULL_HANDLE, VkFence _fence = nullptr) override;
	void releaseBufferCopy() override;
	void invalidateBufferCopy(VkDeviceSize size = VK_WHOLE_SIZE);
	// The staging buffer belongs to this object. Read it after submission completes.
	VKBufferTrans* appendDownload(VKCommandList& commands, VkDeviceSize size);
	void destroy(bool _bf = true, bool _mem = true) override;
protected:
	static VkFormat getFormat(uint32_t _c, IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type)
	{
		if (_type == BUFFERTYPE::DEPTH)
			//return VK_FORMAT_D32_SFLOAT_S8_UINT; //深度+模板
			return VK_FORMAT_D32_SFLOAT; //深度
		switch (_imageValueType) {
		case IMAGEVALUETYPE::UINT8:
			switch (_c) {
			case 1: return VK_FORMAT_R8_UNORM;
			case 2: return VK_FORMAT_R8G8_UNORM;
			case 3: return VK_FORMAT_R8G8B8_UNORM;
			case 4: return VK_FORMAT_R8G8B8A8_UNORM;
			default: break;
			}
			break;
		case IMAGEVALUETYPE::INT8:
			switch (_c) {
			case 1: return VK_FORMAT_R8_SNORM;
			case 2: return VK_FORMAT_R8G8_SNORM;
			case 3: return VK_FORMAT_R8G8B8_SNORM;
			case 4: return VK_FORMAT_R8G8B8A8_SNORM;
			default: break;
			}
			break;
		case IMAGEVALUETYPE::UINT32:
			switch (_c) {
			case 1: return VK_FORMAT_R32_UINT;
			case 2: return VK_FORMAT_R32G32_UINT;
			case 3: return VK_FORMAT_R32G32B32_UINT;
			case 4: return VK_FORMAT_R32G32B32A32_UINT;
			default: break;
			}
			break;
		case IMAGEVALUETYPE::INT32:
			switch (_c) {
			case 1: return VK_FORMAT_R32_SINT;
			case 2: return VK_FORMAT_R32G32_SINT;
			case 3: return VK_FORMAT_R32G32B32_SINT;
			case 4: return VK_FORMAT_R32G32B32A32_SINT;
			default: break;
			}
			break;
		case IMAGEVALUETYPE::FLOAT32:
			switch (_c) {
			case 1: return VK_FORMAT_R32_SFLOAT;
			case 2: return VK_FORMAT_R32G32_SFLOAT;
			case 3: return VK_FORMAT_R32G32B32_SFLOAT;
			case 4: return VK_FORMAT_R32G32B32A32_SFLOAT;
			default: break;
			}
			break;
		default:
			return VK_FORMAT_UNDEFINED;
		}
		return VK_FORMAT_UNDEFINED;
	}
	void create(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step,
		IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type);
	void create(VkImage _image, VkImageView _imageView,
		uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step,
		IMAGEVALUETYPE _imageValueType, BUFFERTYPE _type); //for tmp

protected:
	std::shared_ptr<VKBufferTrans> m_bufferCopy = nullptr;
	uint32_t m_width = 0;
	uint32_t m_height = 0;
	uint32_t m_channels = 0;
	uint32_t m_step = 1;
	VkFormat m_format = VK_FORMAT_UNDEFINED;
	VkImageSubresourceRange m_subResourceRange{};
	// 外部（swapchain 等）传入的 image / imageView 不归本类所有，destroy 时不能释放
	bool m_ownsImage = true;
};

class VULKAN_LYJ_API VKBufferColorImage : public VKBufferImage
{
public:
	VKBufferColorImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType);
	VKBufferColorImage(VkImage _image, VkImageView _imageView,
		uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step,
		IMAGEVALUETYPE _imageValueType);
	~VKBufferColorImage();
};

class VULKAN_LYJ_API VKBufferColorSamplerImage : public VKBufferImage
{
public:
	VKBufferColorSamplerImage(uint32_t _w, uint32_t _h, uint32_t _c, uint32_t _step, IMAGEVALUETYPE _imageValueType);
	~VKBufferColorSamplerImage();
};

class VULKAN_LYJ_API VKBufferSamplerImage : public VKBufferImage
{
public:
	VKBufferSamplerImage(uint32_t _w, uint32_t _h, uint32_t _c = 4, uint32_t _step = 1, IMAGEVALUETYPE _imageValueType = IMAGEVALUETYPE::UINT8);
	~VKBufferSamplerImage();
};

class VULKAN_LYJ_API VKBufferDepthImage : public VKBufferImage
{
public:
	VKBufferDepthImage(uint32_t _w, uint32_t _h);
	~VKBufferDepthImage();
};



NSP_VULKAN_LYJ_END


#endif // !VULKAN_BUFFER_H

