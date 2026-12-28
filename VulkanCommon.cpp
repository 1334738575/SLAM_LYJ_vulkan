#include "VulkanCommon.h"

#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
extern "C" IMAGE_DOS_HEADER __ImageBase;
#else
#include <dlfcn.h>
#endif

NSP_VULKAN_LYJ_BEGIN

std::string shaderDirectory()
{
#ifdef _WIN32
    // Installed builds carry the shaders next to Vulkan_LYJ.dll.
    wchar_t filename[32768];
    const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), filename, 32768);
    if (length && length < 32768) {
        const auto shaders = std::filesystem::path(filename).parent_path() / "shader";
        if (std::filesystem::is_directory(shaders))
            return shaders.string();
    }
#else
    static const int moduleAnchor = 0;
    Dl_info info{};
    if (dladdr(&moduleAnchor, &info) && info.dli_fname) {
        const auto dir = std::filesystem::absolute(info.dli_fname).parent_path();
        const auto shaders = dir.parent_path() / "bin" / "shader";
        if (std::filesystem::is_directory(shaders))
            return shaders.string();
    }
#endif
    return std::string(VULKAN_LYJ_HOME_PATH) + "/shader";
}


VKInstance::VKInstance()
{
}
VKInstance::~VKInstance()
{
	//clean();
}


bool VKInstance::isInited() {
	return m_init;
}
VkResult VKInstance::init(bool _bGlfw, GLFWwindow* _windows, bool _bValid)
{
	static std::mutex initMutex;
	std::lock_guard<std::mutex> lock(initMutex);
	if (m_init) {
		if (_bGlfw && (!m_bGlfw || (_windows && _windows != m_windows)))
			return VK_ERROR_INITIALIZATION_FAILED;
		return VK_SUCCESS;
	}
	VkResult ret = VK_SUCCESS;
	m_init = false;
	m_bGlfw = _bGlfw;
	m_bValid = _bValid;
	m_supportInstanceExtensions.clear();
	m_enableInstanceExtensions.clear();
	m_supportLayers.clear();
	m_enableLayers.clear();

	auto funcCreateWinows = [&](int _w, int _h) {
		glfwInit();
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
		m_windows = glfwCreateWindow(_w, _h, "Vulkan", nullptr, nullptr);
		};
	if (m_bGlfw) {
		if (_windows == nullptr) {
			funcCreateWinows(m_width, m_height);
			if (!m_windows) {
				glfwTerminate();
				return VK_ERROR_INITIALIZATION_FAILED;
			}
			m_ownsWindow = true;
		}
		else
			m_windows = _windows;
	}

	ret = createInstance();
	if (ret == VK_SUCCESS)
		ret = createPhysicalDevice();
	if (ret == VK_SUCCESS)
		ret = createDeviceAndQueue();
	if (ret == VK_SUCCESS)
		ret = createCommandPool();
	if (ret != VK_SUCCESS) {
		clean();
		return ret;
	}

	m_init = true;
	return ret;
}
void VKInstance::clean()
{
	if (m_device != VK_NULL_HANDLE) {
		// 销毁命令池/资源前先等设备空闲，否则可能销毁仍在执行的资源
		vkDeviceWaitIdle(m_device);
		for (auto pool : m_commandPools) {
			if (pool)
				vkDestroyCommandPool(m_device, pool, nullptr);
		}
		vkDestroyDevice(m_device, nullptr);
		m_device = VK_NULL_HANDLE;
	}
	m_commandPools.clear();
	m_commandPoolQueues.clear();
	m_graphicsCommandPool = VK_NULL_HANDLE;
	m_presentCommandPool = VK_NULL_HANDLE;
	m_computeCommandPool = VK_NULL_HANDLE;
	m_graphicQueues.clear();
	m_presentQueues.clear();
	m_computeQueues.clear();

	if (m_bGlfw && m_instance != VK_NULL_HANDLE && m_surface != VK_NULL_HANDLE) {
		vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
	}
	m_surface = VK_NULL_HANDLE;
	if (m_bValid && m_instance != VK_NULL_HANDLE && m_debugMessenger != VK_NULL_HANDLE)
		DestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
	m_debugMessenger = VK_NULL_HANDLE;
	if (m_instance != VK_NULL_HANDLE) {
		vkDestroyInstance(m_instance, nullptr);
		m_instance = VK_NULL_HANDLE;
	}
	if (m_ownsWindow && m_windows) {
		glfwDestroyWindow(m_windows);
		glfwTerminate();
	}
	m_ownsWindow = false;
	m_windows = nullptr;
	m_physicalDevice = VK_NULL_HANDLE;
	m_init = false;
}
VkQueue VKInstance::getGraphicQueue(int _i)
{
	if (_i < 0 || static_cast<size_t>(_i) >= m_graphicQueues.size())
		return VK_NULL_HANDLE;
	return m_graphicQueues[_i];
}
VkQueue VKInstance::getPresentQueue(int _i)
{
	if (_i < 0 || static_cast<size_t>(_i) >= m_presentQueues.size())
		return VK_NULL_HANDLE;
	return m_presentQueues[_i];
}
VkQueue VKInstance::getComputeQueue(int _i)
{
	if (_i < 0 || static_cast<size_t>(_i) >= m_computeQueues.size())
		return VK_NULL_HANDLE;
	return m_computeQueues[_i];
}
VkCommandPool VKInstance::getCommandPool(VkQueue queue)
{
	const size_t count = std::min(m_commandPoolQueues.size(), m_commandPools.size());
	for (size_t i = 0; i < count; ++i) {
		if (m_commandPoolQueues[i] == queue)
			return m_commandPools[i];
	}
	return m_graphicsCommandPool;
}
uint32_t VKInstance::getMemoryTypeIndex(uint32_t _typeBits, VkMemoryPropertyFlags _properties)
{
	for (uint32_t i = 0; i < m_memProperties.memoryTypeCount; ++i) {
		if ((_typeBits & 1) == 1)
			if ((m_memProperties.memoryTypes[i].propertyFlags & _properties) == _properties)
				return i;
		_typeBits >>= 1;
	}
	return UINT32_MAX;
}
VkResult VKInstance::createInstance()
{
	VkApplicationInfo appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "Vlukan LYJ";
	appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
	appInfo.pEngineName = "No Engine";
	appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
	appInfo.apiVersion = VK_API_VERSION_1_0;
	VkInstanceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	createInfo.pApplicationInfo = &appInfo;

	std::vector<const char*> neededInstanceExtensions;
	if (m_bGlfw)
	{
		uint32_t glfwExtensionCount = 0;
		const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwExtensionCount);
		if (glfwExtensions != nullptr && glfwExtensionCount > 0) {
			neededInstanceExtensions.assign(glfwExtensions, glfwExtensions + glfwExtensionCount);
		}
		else {
			neededInstanceExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(_WIN32)
			neededInstanceExtensions.push_back("VK_KHR_win32_surface");
#elif defined(__APPLE__)
			neededInstanceExtensions.push_back("VK_EXT_metal_surface");
#elif defined(__linux__)
			neededInstanceExtensions.push_back("VK_KHR_xcb_surface");
#endif
		}
	}
	uint32_t extCount = 0;
	vkEnumerateInstanceExtensionProperties(nullptr, &extCount, nullptr);
	if (extCount > 0)
	{
		m_instanceExtensions.resize(extCount);
		if (vkEnumerateInstanceExtensionProperties(nullptr, &extCount, m_instanceExtensions.data()) == VK_SUCCESS)
			for (const auto& extension : m_instanceExtensions)
				m_supportInstanceExtensions.push_back(extension.extensionName);
	}
	auto isSupported = [&](const char* _ext) {
		return std::find_if(m_supportInstanceExtensions.begin(), m_supportInstanceExtensions.end(), [&](const char* _v1) {
			return strcmp(_v1, _ext) == 0;
			}) != m_supportInstanceExtensions.end();
		};
	auto enableSupportedInstanceExtension = [&](const char* _ext) {
		if (!isSupported(_ext))
			return false;
		if (std::find_if(m_enableInstanceExtensions.begin(), m_enableInstanceExtensions.end(),
			[&](const char* _v1) { return strcmp(_v1, _ext) == 0; }) == m_enableInstanceExtensions.end())
			m_enableInstanceExtensions.push_back(_ext);
		return true;
		};
	for (const char* enabledExtension : neededInstanceExtensions)
	{
		// Output message if requested extension is not available
		if (!isSupported(enabledExtension)) {
			std::cerr << "Enabled instance extension \"" << enabledExtension << "\" is not present at instance level\n";
			continue;
		}
		m_enableInstanceExtensions.push_back(enabledExtension);
	}
#if defined(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)
	if (enableSupportedInstanceExtension(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME))
		createInfo.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
#if defined(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)
	enableSupportedInstanceExtension(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
#endif
	//if (m_bValid || std::find(m_supportInstanceExtensions.begin(), m_supportInstanceExtensions.end(), VK_EXT_DEBUG_UTILS_EXTENSION_NAME) != m_supportInstanceExtensions.end()) {
	const bool debugUtilsAvailable = isSupported(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
	if (m_bValid && !debugUtilsAvailable)
		std::cerr << "VK_EXT_debug_utils is not present, validation layer output is disabled\n";
	if (m_bValid && debugUtilsAvailable) {
		m_enableInstanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
	}
	if (m_enableInstanceExtensions.size() > 0) {
		createInfo.enabledExtensionCount = (uint32_t)m_enableInstanceExtensions.size();
		createInfo.ppEnabledExtensionNames = m_enableInstanceExtensions.data();
	}

	VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
	const char* validationLayer = "VK_LAYER_KHRONOS_validation";
	if (m_bValid) {
		uint32_t instanceLayerCount;
		vkEnumerateInstanceLayerProperties(&instanceLayerCount, nullptr);
		m_layers.resize(instanceLayerCount);
		vkEnumerateInstanceLayerProperties(&instanceLayerCount, m_layers.data());
		for (const auto& layer : m_layers) {
			m_supportLayers.push_back(layer.layerName);
			if (strcmp(layer.layerName, validationLayer) == 0)
				m_enableLayers.push_back(validationLayer);
		}
		if (!m_enableLayers.empty()) {
			createInfo.ppEnabledLayerNames = m_enableLayers.data();
			createInfo.enabledLayerCount = static_cast<uint32_t>(m_enableLayers.size());
			if (debugUtilsAvailable) {
				populateDebugMessengerCreateInfo(debugCreateInfo);
				createInfo.pNext = &debugCreateInfo;
			}
		}
		else {
			std::cerr << "Validation layer VK_LAYER_KHRONOS_validation not present, validation is disabled";
		}
	}
	else {
		createInfo.enabledLayerCount = 0;
		createInfo.pNext = nullptr;
	}
	VkResult ret = vkCreateInstance(&createInfo, nullptr, &m_instance);
	if (ret != VK_SUCCESS)
		return ret;
	if (m_bValid && debugUtilsAvailable) {
		VkDebugUtilsMessengerCreateInfoEXT createMessageInfo{};
		populateDebugMessengerCreateInfo(createMessageInfo);
		VkResult messengerRet = CreateDebugUtilsMessengerEXT(m_instance, &createMessageInfo, nullptr, &m_debugMessenger);
		if (messengerRet != VK_SUCCESS) {
			std::cerr << "failed to create debug utils messenger: " << static_cast<int>(messengerRet) << "\n";
			m_debugMessenger = VK_NULL_HANDLE;
		}
	}
	return ret;
}
VkResult VKInstance::createPhysicalDevice()
{
	m_supportDeviceExtensions.clear();
	m_enableDeviceExtensions.clear();
	auto createSurface = [&](VkInstance _instance, GLFWwindow* _windows)->VkResult {
		return glfwCreateWindowSurface(_instance, _windows, nullptr, &m_surface);
		};
	auto funcFindQueueFamilies = [](VkPhysicalDevice device, std::vector<VkQueueFamilyProperties>& queueFamilies, VkSurfaceKHR surface = VK_NULL_HANDLE) -> QueueFamilyIndices {
		QueueFamilyIndices queueIndices;
		uint32_t queueFamilyCnt = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCnt, nullptr);
		queueFamilies.resize(queueFamilyCnt);
		if (queueFamilyCnt == 0)
			return queueIndices;
		vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCnt, queueFamilies.data());
		for (uint32_t i = 0; i < queueFamilyCnt; ++i) {
			const VkQueueFamilyProperties& queueFamily = queueFamilies[i];
			if ((queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT) && !queueIndices.isCompleteGraphic())
				queueIndices.graphicsFamily = i;
			if ((queueFamily.queueFlags & VK_QUEUE_COMPUTE_BIT) && !queueIndices.isCompleteCompute())
				queueIndices.computeFamily = i;
			if (surface && !queueIndices.isCompletePresent()) {
				VkBool32 presentSupport = VK_FALSE;
				vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);
				// present 与 graphics 允许是同一个队列族（单队列族 GPU 很常见），这里不能把它排除掉
				if (presentSupport)
					queueIndices.presentFamily = i;
			}
			const VkQueueFlags combined = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
			if ((queueFamily.queueFlags & combined) == combined && queueIndices.graphicsFamily != queueIndices.computeFamily) {
				queueIndices.graphicsFamily = i;
				queueIndices.computeFamily = i;
			}
			if (queueIndices.isCompleteGraphic() && queueIndices.graphicsFamily == queueIndices.computeFamily &&
				(!surface || queueIndices.isCompletePresent()))
				break;
		}
		return queueIndices;
		};
	auto funcQuerySwapChainSupport = [](VkPhysicalDevice device, VkSurfaceKHR surface) -> SwapChainSupportDetails {
		SwapChainSupportDetails details;
		vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, surface, &details.capabilities);
		uint32_t formatCnt;
		vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCnt, nullptr);
		if (formatCnt != 0) {
			details.formats.resize(formatCnt);
			vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCnt, details.formats.data());
		}
		uint32_t presentModeCnt;
		vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCnt, nullptr);
		if (presentModeCnt != 0) {
			details.presentModes.resize(presentModeCnt);
			vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCnt, details.presentModes.data());
		}
		return details;
		};
	struct DeviceCandidate
	{
		QueueFamilyIndices indices;
		std::vector<VkQueueFamilyProperties> queueFamilies;
		std::vector<VkExtensionProperties> supportExtensions;
		SwapChainSupportDetails details;
		VkPhysicalDeviceMemoryProperties memProperties{};
		VkPhysicalDeviceFeatures devFeature{};
		VkPhysicalDeviceProperties devProperties{};
		int score = 0;
	};
	// 只做探测，不写入 VKInstance 的成员：避免“探测过但没被选中”的设备覆盖最终设备的状态
	auto funcQueryDevice = [&](VkPhysicalDevice device, DeviceCandidate& candidate) {
		candidate = DeviceCandidate{};
		candidate.indices = funcFindQueueFamilies(device, candidate.queueFamilies, m_surface);
		const QueueFamilyIndices& indices = candidate.indices;
		uint32_t extensionCnt = 0;
		vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCnt, nullptr);
		std::vector<VkExtensionProperties> availableExtensions(extensionCnt);
		vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCnt, availableExtensions.data());
		std::set<std::string> requiredExtensions(m_enableDeviceExtensions.begin(), m_enableDeviceExtensions.end());
		for (const auto& extension : availableExtensions)
			requiredExtensions.erase(extension.extensionName);
		bool extensionsSupported = requiredExtensions.empty();
		bool swapChainAdequate = false;
		SwapChainSupportDetails details;
		if (m_bGlfw && extensionsSupported && m_surface) {
			details = funcQuerySwapChainSupport(device, m_surface);
			swapChainAdequate = !details.formats.empty() && !details.presentModes.empty();
		}
		VkPhysicalDeviceMemoryProperties memProperties{};
		VkPhysicalDeviceFeatures devFeature{};
		VkPhysicalDeviceProperties devProperties{};
		vkGetPhysicalDeviceProperties(device, &devProperties);
		vkGetPhysicalDeviceFeatures(device, &devFeature);
		vkGetPhysicalDeviceMemoryProperties(device, &memProperties);

		bool ret = indices.isCompleteGraphic() && indices.isCompleteCompute() &&
			(!m_bGlfw || (extensionsSupported && swapChainAdequate && indices.isCompletePresent()));
		if (!ret)
			return false;

		candidate.details = std::move(details);
		candidate.memProperties = memProperties;
		candidate.devFeature = devFeature;
		candidate.devProperties = devProperties;
		candidate.supportExtensions = std::move(availableExtensions);
		int score = 0;
		if (devProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
			score += 1000;
		else if (devProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
			score += 500;
		score += static_cast<int>(devProperties.limits.maxImageDimension2D);
		candidate.score = score;
		return true;
		};
	//m_enableDeviceExtensions.push_back("VK_KHR_separate_depth_stencil_layouts");
	//m_enableDeviceExtensions.push_back("VK_KHR_get_physical_device_properties2");
	//m_enableDeviceExtensions.push_back("VK_KHR_create_renderpass2");
	if (m_bGlfw) {
		m_enableDeviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
		VkResult ret = createSurface(m_instance, m_windows);
		if (ret != VK_SUCCESS) {
			std::cout << "create surface failed!" << std::endl;
			return VK_ERROR_INITIALIZATION_FAILED;
		}
	}
	uint32_t deviceCnt = 0;
	vkEnumeratePhysicalDevices(m_instance, &deviceCnt, nullptr);
	if (deviceCnt == 0) {
		std::cout << "failed to find GPUs" << std::endl;
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	std::vector<VkPhysicalDevice> devices(deviceCnt);
	vkEnumeratePhysicalDevices(m_instance, &deviceCnt, devices.data());
	int bestScore = -1;
	DeviceCandidate bestCandidate;
	for (const auto& device : devices) {
		DeviceCandidate candidate;
		if (funcQueryDevice(device, candidate) && candidate.score > bestScore) {
			bestScore = candidate.score;
			bestCandidate = std::move(candidate);
			m_physicalDevice = device;
		}
	}
	if (m_physicalDevice == VK_NULL_HANDLE)
		return VK_ERROR_INITIALIZATION_FAILED;
	m_queueFamilies = std::move(bestCandidate.queueFamilies);
	m_queueIndices = bestCandidate.indices;
	m_deviceExtensions = std::move(bestCandidate.supportExtensions);
	for (const auto& extension : m_deviceExtensions)
		m_supportDeviceExtensions.push_back(extension.extensionName);
	m_details = std::move(bestCandidate.details);
	m_memProperties = bestCandidate.memProperties;
	m_devFeature = bestCandidate.devFeature;
	m_devProperties = bestCandidate.devProperties;
	constexpr const char* portabilitySubset = "VK_KHR_portability_subset";
	const bool supportsPortabilitySubset = std::any_of(m_supportDeviceExtensions.begin(),
		m_supportDeviceExtensions.end(), [&](const char* _ext) {
			return strcmp(_ext, portabilitySubset) == 0;
		});
	const bool enablesPortabilitySubset = std::any_of(m_enableDeviceExtensions.begin(),
		m_enableDeviceExtensions.end(), [&](const char* _ext) {
			return strcmp(_ext, portabilitySubset) == 0;
		});
	if (supportsPortabilitySubset && !enablesPortabilitySubset)
		m_enableDeviceExtensions.push_back(portabilitySubset);
	return VK_SUCCESS;
}
VkResult VKInstance::createDeviceAndQueue()
{
	std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
	//std::set<uint32_t> uniqueQueueFailies = { m_queueIndices.graphicsFamily.value(), m_queueIndices.presentFamily.value(), m_queueIndices.computeFamily.value() };
	std::set<uint32_t> uniqueQueueFailies;
	if (m_queueIndices.graphicsFamily.has_value())
		uniqueQueueFailies.insert(m_queueIndices.graphicsFamily.value());
	if (m_queueIndices.presentFamily.has_value())
		uniqueQueueFailies.insert(m_queueIndices.presentFamily.value());
	if (m_queueIndices.computeFamily.has_value())
		uniqueQueueFailies.insert(m_queueIndices.computeFamily.value());
	const float queuePriority = 1.0f;
	std::vector<std::vector<float>> queuePros(uniqueQueueFailies.size());
	size_t cnt = 0;
	for (uint32_t queueFamily : uniqueQueueFailies) {
		if (cnt >= queuePros.size())
			break;
		VkDeviceQueueCreateInfo queueCreateInfo{};
		queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		queueCreateInfo.queueFamilyIndex = queueFamily;
		queueCreateInfo.queueCount = m_queueFamilies[queueFamily].queueCount;
		queuePros[cnt].assign(m_queueFamilies[queueFamily].queueCount, queuePriority);
		queueCreateInfo.pQueuePriorities = queuePros[cnt].data();
		queueCreateInfos.push_back(queueCreateInfo);
		++cnt;
	}
	VkDeviceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
	createInfo.pQueueCreateInfos = queueCreateInfos.data();
	createInfo.pEnabledFeatures = &m_devFeature;
	createInfo.enabledExtensionCount = static_cast<uint32_t>(m_enableDeviceExtensions.size());
	createInfo.ppEnabledExtensionNames = m_enableDeviceExtensions.data();
	createInfo.enabledLayerCount = 0;
	VkResult ret = vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device);
	if (ret != VK_SUCCESS) {
		m_device = VK_NULL_HANDLE;
		return ret;
	}

	if (m_queueIndices.isCompleteGraphic()) {
		uint32_t fi = m_queueIndices.graphicsFamily.value();
		uint32_t qCnt = m_queueFamilies[fi].queueCount;
		m_graphicQueues.resize(qCnt);
		for (uint32_t i = 0; i < qCnt; ++i)
			vkGetDeviceQueue(m_device, fi, i, &m_graphicQueues[i]);
	}
	if (m_queueIndices.isCompletePresent()) {
		uint32_t fi = m_queueIndices.presentFamily.value();
		if (m_queueIndices.isCompleteGraphic() && fi == m_queueIndices.graphicsFamily.value()) {
			m_presentQueues = m_graphicQueues;
		}
		else {
			uint32_t qCnt = m_queueFamilies[fi].queueCount;
			m_presentQueues.resize(qCnt);
			for (uint32_t i = 0; i < qCnt; ++i)
				vkGetDeviceQueue(m_device, fi, i, &m_presentQueues[i]);
		}
	}
	if (m_queueIndices.isCompleteCompute()) {
		uint32_t fi = m_queueIndices.computeFamily.value();
		if (m_queueIndices.isCompleteGraphic() && fi == m_queueIndices.graphicsFamily.value()) {
			m_computeQueues = m_graphicQueues;
		}
		else if (m_queueIndices.isCompletePresent() && m_queueIndices.presentFamily.value() == fi) {
			m_computeQueues = m_presentQueues;
		}
		else {
			uint32_t qCnt = m_queueFamilies[fi].queueCount;
			m_computeQueues.resize(qCnt);
			for (uint32_t i = 0; i < qCnt; ++i)
				vkGetDeviceQueue(m_device, fi, i, &m_computeQueues[i]);
		}
	}
	return ret;
}
VkResult VKInstance::createCommandPool()
{
	VkCommandPoolCreateInfo cmdPoolCreateInfo{};
	cmdPoolCreateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cmdPoolCreateInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

	auto createPoolsForQueues = [&](uint32_t queueFamilyIndex, const std::vector<VkQueue>& queues, VkCommandPool& firstPool)->VkResult {
		firstPool = VK_NULL_HANDLE;
		for (size_t i = 0; i < queues.size(); ++i) {
			cmdPoolCreateInfo.queueFamilyIndex = queueFamilyIndex;
			VkCommandPool pool = VK_NULL_HANDLE;
			VkResult ret = vkCreateCommandPool(m_device, &cmdPoolCreateInfo, nullptr, &pool);
			if (ret != VK_SUCCESS)
				return ret;
			m_commandPoolQueues.push_back(queues[i]);
			m_commandPools.push_back(pool);
			if (i == 0)
				firstPool = pool;
		}
		return VK_SUCCESS;
		};

	VkResult ret = VK_SUCCESS;
	if (m_queueIndices.isCompleteGraphic()) {
		ret = createPoolsForQueues(m_queueIndices.graphicsFamily.value(), m_graphicQueues, m_graphicsCommandPool);
		if (ret != VK_SUCCESS)
			return ret;
	}
	if (m_queueIndices.isCompletePresent()) {
		uint32_t fi = m_queueIndices.presentFamily.value();
		if (m_queueIndices.isCompleteGraphic() && fi == m_queueIndices.graphicsFamily.value()) {
			m_presentCommandPool = m_graphicsCommandPool;
		}
		else {
			ret = createPoolsForQueues(fi, m_presentQueues, m_presentCommandPool);
			if (ret != VK_SUCCESS)
				return ret;
		}
	}
	if (m_queueIndices.isCompleteCompute()) {
		uint32_t fi = m_queueIndices.computeFamily.value();
		if (m_queueIndices.isCompleteGraphic() && fi == m_queueIndices.graphicsFamily.value()) {
			m_computeCommandPool = m_graphicsCommandPool;
		}
		else if (m_queueIndices.isCompletePresent() && fi == m_queueIndices.presentFamily.value()) {
			m_computeCommandPool = m_presentCommandPool;
		}
		else {
			ret = createPoolsForQueues(fi, m_computeQueues, m_computeCommandPool);
			if (ret != VK_SUCCESS)
				return ret;
		}
	}
	return ret;
}


Abr::Abr()
{
}
Abr::~Abr()
{
}



VKFence::VKFence()
{
	m_device = GetLYJVKInstance()->m_device;
	VkFenceCreateInfo fenceCreateInfo{};
	fenceCreateInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	VK_CHECK_RESULT(vkCreateFence(m_device, &fenceCreateInfo, nullptr, &m_fence));
}
VKFence::~VKFence()
{
	if (m_fence)
		vkDestroyFence(m_device, m_fence, nullptr);
}
// 注意：这些函数在头文件里没有 inline，这里也不能加 inline，
// 否则可能不生成外部符号，导致其它 TU 链接失败（或出现多份副本）。
VkFence VKFence::ptr() { return m_fence; };
void VKFence::wait() { VK_CHECK_RESULT(vkWaitForFences(m_device, 1, &m_fence, VK_TRUE, UINT64_MAX)); };
void VKFence::reset() { VK_CHECK_RESULT(vkResetFences(m_device, 1, &m_fence)); };




VKSemaphore::VKSemaphore()
{
	m_device = GetLYJVKInstance()->m_device;
	VkSemaphoreCreateInfo semaphoreCreateInfo{};
	semaphoreCreateInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	VK_CHECK_RESULT(vkCreateSemaphore(m_device, &semaphoreCreateInfo, nullptr, &m_semaphore));
}
VKSemaphore::~VKSemaphore()
{
	if (m_semaphore)
		vkDestroySemaphore(m_device, m_semaphore, nullptr);
}
VkSemaphore VKSemaphore::ptr() { return m_semaphore; }



VULKAN_LYJ_API VKInstance* GetLYJVKInstance()
{
	return VKInstance::GetVKInstance();
}

NSP_VULKAN_LYJ_END


