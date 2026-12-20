#ifndef VULKAN_COMMON_H
#define VULKAN_COMMON_H

#include <VulkanConfig.h>
#include <vulkan/vulkan.hpp>
#include <GLFW/glfw3.h>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <optional>
#include <memory>
#include <mutex>
#include <iostream>
#include <set>
#include <algorithm>
#include <vector>


//export
// 构建本 DLL 时定义 VULKAN_LYJ_EXPORTS(dllexport)，被其它工程包含时自动使用 dllimport；
// 静态链接时定义 VULKAN_LYJ_STATIC 即可关闭该修饰。
#if defined(_WIN32) || defined(WIN32)
#  if defined(VULKAN_LYJ_STATIC)
#    define VULKAN_LYJ_API
#  elif defined(VULKAN_LYJ_EXPORTS)
#    define VULKAN_LYJ_API __declspec(dllexport)
#  else
#    define VULKAN_LYJ_API __declspec(dllimport)
#  endif
#else
#  define VULKAN_LYJ_API
#endif

#define NSP_VULKAN_LYJ_BEGIN namespace LYJ_VK {
#define NSP_VULKAN_LYJ_END }

#define VK_CHECK_RESULT(f)																				\
{																										\
	VkResult res = (f);																					\
	if (res != VK_SUCCESS)																				\
	{																									\
		std::cerr << "Fatal : VkResult is \"" << static_cast<int>(res) << "\" in " << __FILE__ << " at line " << __LINE__ << "\n"; \
		assert(res == VK_SUCCESS);																		\
	}																									\
}

NSP_VULKAN_LYJ_BEGIN


std::string shaderDirectory();

inline VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
	VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
	VkDebugUtilsMessageTypeFlagsEXT messageType,
	const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
	void* pUserData)
{
	if (messageSeverity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
		// Message is important enough to show
		std::cerr << "validation layer: " << pCallbackData->pMessage << std::endl;
	}
	// 返回 VK_FALSE 表示“不要因为这条消息中止调用”，返回 VK_TRUE 会直接打断该 Vulkan 调用
	return VK_FALSE;
}


struct QueueFamilyIndices {
	std::optional<uint32_t> graphicsFamily;
	bool isCompleteGraphic() const {
		return graphicsFamily.has_value();
	}
	std::optional<uint32_t> presentFamily;
	bool isCompletePresent() const {
		return presentFamily.has_value();
	}
	std::optional<uint32_t> computeFamily;
	bool isCompleteCompute() const {
		return computeFamily.has_value();
	}
};
struct SwapChainSupportDetails
{
	VkSurfaceCapabilitiesKHR capabilities;
	std::vector<VkSurfaceFormatKHR> formats;
	std::vector<VkPresentModeKHR> presentModes;
};
class VULKAN_LYJ_API VKInstance
{
public:
	VKInstance();
	~VKInstance();

	VKInstance(const VKInstance&) = delete;
	VKInstance& operator=(const VKInstance&) = delete;

	//????
	static VKInstance* GetVKInstance()
	{
		static VKInstance instance;
		return &instance;
	}
	//inline void pollEvents() { glfwPollEvents(); };

	bool isInited();
	VkResult init(bool _bGlfw = false, GLFWwindow* _windows = nullptr, bool _bValid = false);
	void clean();

	VkQueue getGraphicQueue(int _i);
	VkQueue getPresentQueue(int _i);
	VkQueue getComputeQueue(int _i);
	VkCommandPool getCommandPool(VkQueue queue);

	uint32_t getMemoryTypeIndex(uint32_t _typeBits, VkMemoryPropertyFlags _properties);

private:
	VkResult createInstance();
	VkResult createPhysicalDevice();
	VkResult createDeviceAndQueue();
	VkResult createCommandPool();


	VkResult CreateDebugUtilsMessengerEXT(VkInstance instance, const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDebugUtilsMessengerEXT* pDebugMessenger)
	{
		auto func = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
		if (func != nullptr)
			return func(instance, pCreateInfo, pAllocator, pDebugMessenger);
		else
			return VK_ERROR_EXTENSION_NOT_PRESENT;
	}

	void DestroyDebugUtilsMessengerEXT(VkInstance instance, VkDebugUtilsMessengerEXT debugMessenger, const VkAllocationCallbacks* pAllocator)
	{
		auto func = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
		if (func != nullptr)
			func(instance, debugMessenger, pAllocator);
	}

	void populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo)
	{
		createInfo = {};
		createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		createInfo.pfnUserCallback = debugCallback;
	}
	//
public:
	bool m_init = false;
	VkInstance m_instance = VK_NULL_HANDLE;

	bool m_bGlfw = false;
	std::vector<const char*> m_supportInstanceExtensions;
	std::vector<const char*> m_enableInstanceExtensions;
	bool m_bValid = false;
	std::vector<const char*> m_supportLayers;
	std::vector<const char*> m_enableLayers;
	VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;

	GLFWwindow* m_windows = nullptr;
	const uint32_t m_width = 1600;
	const uint32_t m_height = 1200;
	VkSurfaceKHR m_surface = VK_NULL_HANDLE;
	std::vector<VkQueueFamilyProperties> m_queueFamilies;
	QueueFamilyIndices m_queueIndices;
	std::vector<const char*> m_supportDeviceExtensions;
	std::vector<const char*> m_enableDeviceExtensions;
	SwapChainSupportDetails m_details;
	VkPhysicalDeviceMemoryProperties m_memProperties{};
	VkPhysicalDeviceFeatures m_devFeature{};
	VkPhysicalDeviceProperties m_devProperties{};
	VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;

	VkDevice m_device = VK_NULL_HANDLE;
	std::vector<VkQueue> m_graphicQueues;
	std::vector<VkQueue> m_presentQueues;
	std::vector<VkQueue> m_computeQueues;

	VkCommandPool m_graphicsCommandPool;
	VkCommandPool m_presentCommandPool;
	VkCommandPool m_computeCommandPool;
	std::vector<VkQueue> m_commandPoolQueues;
	std::vector<VkCommandPool> m_commandPools;

private:
	bool m_ownsWindow = false;
	// Keep the storage behind the public name pointers alive until reinitialization.
	std::vector<VkExtensionProperties> m_instanceExtensions;
	std::vector<VkLayerProperties> m_layers;
	std::vector<VkExtensionProperties> m_deviceExtensions;
};



class Abr
{
public:
	Abr();
	~Abr();
	virtual void destroy() = 0;
private:

};

enum class BASETYPE
{
	UINT8 = 0,
	INT8,
	UINT16,
	INT16,
	UINT32,
	INT32,
	FLOAT32,
	UINT64, //no use
	INT64,
	FLOAT64
};




/// <summary>
/// synchronous cpu and current queue
/// </summary>
class VULKAN_LYJ_API VKFence
{
public:
	VKFence();
	~VKFence();
	VkFence ptr();
	void wait();
	void reset();
private:
	VkFence m_fence = VK_NULL_HANDLE;
	VkDevice m_device = VK_NULL_HANDLE;
};




/// <summary>
/// synchronous deference queue
/// </summary>
class VULKAN_LYJ_API VKSemaphore
{
public:
	VKSemaphore();
	~VKSemaphore();
	VkSemaphore ptr();
private:
	VkSemaphore m_semaphore = VK_NULL_HANDLE;
	VkDevice m_device = VK_NULL_HANDLE;
};


VULKAN_LYJ_API VKInstance* GetLYJVKInstance();


NSP_VULKAN_LYJ_END





#endif // !VULKAN_COMMON_H