#include "IVulkan/VulkanBase.h"

#include "ILog.h"
#include "IEngine.h"
#include "IEngineTools.h"
#include "IVulkan/VulkanConfig.h"
#include "IMemPool/IMemPool.h"

#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <shared_mutex>

#include <vma/vk_mem_alloc.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "Windows.h"
#endif // _WIN32

namespace INVENT
{
	using VmaAllocationCache = std::unordered_map<
		std::uint64_t,
		VmaAllocation,
		std::hash<std::uint64_t>,
		std::equal_to<std::uint64_t>,
		IMemPoolAllocatorOnlyFixedBlock<std::pair<const std::uint64_t, VmaAllocation>>>;

	static VmaAllocator vmaAllocator = nullptr;
	static VmaAllocationCache* MapBufferAllocation = nullptr;
	static std::shared_mutex BufferCacheMutex;
	static VmaAllocationCache* MapImageAllocation = nullptr;
	static std::shared_mutex ImageCacheMutex;

	static std::vector<const char*> validationLayers;
	static std::vector<const char*> instanceExtensions;
	static std::vector<const char*> deviceExtensions;

#ifdef VULKAN_VALITADION_LAYER
	static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
		VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
		VkDebugUtilsMessageTypeFlagsEXT messageType,
		const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
		void* pUserData)
	{

		switch (messageSeverity)
		{
		case VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT:
			INVENT_LOG_TRACE(std::format("[VulkanBase]: {} ", pCallbackData->pMessage));
			break;
		case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT:
			INVENT_LOG_INFO(std::format("[VulkanBase]: {} ", pCallbackData->pMessage));
			break;
		case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT:
			INVENT_LOG_WARNING(std::format("[VulkanBase]: {} ", pCallbackData->pMessage));
			break;
		case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT:
			INVENT_LOG_ERROR(std::format("[VulkanBase]: {} ", pCallbackData->pMessage));
			break;
		default:
			break;
		}

		return VK_FALSE;
	}
#endif // VULKAN_VALITADION_LAYER


	IVulkanBase::~IVulkanBase()
	{}

	void IVulkanBase::AddValidationLayer(const char* layerName)
	{
		validationLayers.push_back(layerName);
	}

	void IVulkanBase::AddInstanceExtension(const char* extensionName)
	{
		instanceExtensions.push_back(extensionName);
	}

	void IVulkanBase::AddDeviceExtension(const char* extensionName)
	{
		deviceExtensions.push_back(extensionName);
	}

	bool IVulkanBase::InitVmaAllocationCache()
	{
		auto pool = IEngineTools::Instance().GetMemPoolPool();
		if (pool == nullptr)
		{
			INVENT_LOG_ERROR("[VulkanBase] the memory pool is not init.");
			return false;
		}

		MapBufferAllocation = new VmaAllocationCache(64,
			std::hash<std::uint64_t>(),
			std::equal_to<std::uint64_t>(),
			IMemPoolAllocatorOnlyFixedBlock<std::pair<const std::uint64_t, VmaAllocation>>(pool));
		MapImageAllocation = new VmaAllocationCache(64,
			std::hash<std::uint64_t>(),
			std::equal_to<std::uint64_t>(),
			IMemPoolAllocatorOnlyFixedBlock<std::pair<const std::uint64_t, VmaAllocation>>(pool));
		return true;
	}

	IVulkanBase& IVulkanBase::Base()
	{
		static IVulkanBase base;
		return base;
	}

	bool IVulkanBase::CreateVulkanInstance()
	{
		if (_use_lastest_api_version() == UINT32_MAX)
		{
			return false;
		}
		INVENT_LOG_INFO(
			std::format("[VulkanBase] 此电脑支持的最高 vulkan 版本：{}.{}.{}",
				VK_VERSION_MAJOR(_api_version),
				VK_VERSION_MINOR(_api_version),
				VK_VERSION_PATCH(_api_version))
		);
		if (!Version_1_3_OrHigher())
		{
			INVENT_LOG_FATAL("[VulkanBase] 需要的最低 vulkan 版本为 1.3");
			return false;
		}

#ifdef VULKAN_VALITADION_LAYER
		IVulkanBase::AddValidationLayer("VK_LAYER_KHRONOS_validation");
		IVulkanBase::AddInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
#endif // VULKAN_VALITADION_LAYER

		VkApplicationInfo appInfo{};
		appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		appInfo.pApplicationName = "Vulkan App";
		appInfo.apiVersion = _api_version;

		VkInstanceCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		createInfo.pApplicationInfo = &appInfo;

#ifdef VULKAN_VALITADION_LAYER
		if (auto check = !_check_validation_layers())
		{
			return false;
		}
		createInfo.enabledLayerCount = uint32_t(validationLayers.size());
		createInfo.ppEnabledLayerNames = validationLayers.data();

		VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
		debugCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		debugCreateInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		debugCreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		debugCreateInfo.pfnUserCallback = debugCallback;

		createInfo.pNext = (void*)&debugCreateInfo;
#else
		createInfo.enabledLayerCount = 0;
		createInfo.pNext = nullptr;
#endif // VULKAN_VALITADION_LAYER
		createInfo.enabledExtensionCount = uint32_t(instanceExtensions.size());
		createInfo.ppEnabledExtensionNames = instanceExtensions.data();

		if (VkResult result = vkCreateInstance(&createInfo, nullptr, &_instance))
		{
			INVENT_LOG_ERROR("[VulkanBase] failed to create instance!");
			return false;
		}

		INVENT_LOG_INFO(std::format("[VulkanBase] Create Instance done, instance Extensions Num : {}.  :", instanceExtensions.size()));
		for (auto& name : instanceExtensions)
		{
			INVENT_LOG_INFO(std::format("\t {} ;", name));
		}

#ifdef VULKAN_VALITADION_LAYER
		return _setup_debug_messenger();
#endif // VULKAN_VALITADION_LAYER

		return true;
	}

	bool IVulkanBase::PickPhysicalDevice()
	{
		uint32_t deviceCount = 0;
		if (VkResult result = vkEnumeratePhysicalDevices(_instance, &deviceCount, nullptr))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get the count of physical devices! VkResult: {}.", static_cast<std::int32_t>(result)));
			return false;
		}
		if (deviceCount == 0)
		{
			INVENT_LOG_ERROR("[VulkanBase] Failed to find GPUs with Vulkan support!");
			return false;
		}
		std::vector<VkPhysicalDevice> devices(deviceCount);
		vkEnumeratePhysicalDevices(_instance, &deviceCount, devices.data());

		// 选择显卡
		auto isDeviceSuitable = [this](VkPhysicalDevice device)->bool {
			VkPhysicalDeviceProperties deviceProperties;
			VkPhysicalDeviceFeatures deviceFeatures;
			vkGetPhysicalDeviceProperties(device, &deviceProperties);
			vkGetPhysicalDeviceFeatures(device, &deviceFeatures);

			_queue_family_indices = _find_queue_families(device);
			_physical_device_properties = deviceProperties;

			auto swapChainAdequate = [this, device]()->bool {
				_swap_chain_support = _query_swap_chain_support(device);
				return !_swap_chain_support.Formats.empty() && !_swap_chain_support.PresentModes.empty();
				};

			return deviceProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
			&& deviceFeatures.geometryShader
			&& deviceFeatures.samplerAnisotropy
			&& deviceFeatures.independentBlend
			&& deviceFeatures.dualSrcBlend
			&& _queue_family_indices.IsComplete() 
			&& _queue_family_indices.HasTransferFamily // 必须有专业传输队列,若要实现同步传输,请更改
			&& _check_device_extension_support(device)
			&& swapChainAdequate();
			};

		for (const auto& device : devices)
		{
			if (isDeviceSuitable(device))
			{
				_physical_device = device;
				break;
			}
		}

		INVENT_LOG_INFO("[VulkanBase] pick physical devic done.");
		INVENT_LOG_INFO(std::format("[VulkanBase] device name : {}.", _physical_device_properties.deviceName));
		INVENT_LOG_INFO(std::format("[VulkanBase] 是否有专用传输队列 : {}.", _queue_family_indices.HasTransferFamily ? "是" : "否"));

		if (_physical_device == VK_NULL_HANDLE)
		{
			INVENT_LOG_ERROR("[VulkanBase] failed to find a suitable GPU!");
			INVENT_LOG_ERROR("[VulkanBase] 可能没有专业传输队列,请务必保证存在专业的传输队列.");
			return false;
		}
		
		_get_all_properties();
		INVENT_LOG_INFO(std::format("[VulkanBase] device maximum number of sampled image descriptors : {}.", _descriptor_indexing_properties.maxPerStageDescriptorUpdateAfterBindSampledImages));

		return true;
	}

	bool IVulkanBase::CreateLogicalDevice()
	{
		std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
		std::set<uint32_t> uniqueQueueFamilies = { _queue_family_indices.GraphicsFamily,_queue_family_indices.PresentFamily };
		if (_queue_family_indices.HasTransferFamily)
		{
			uniqueQueueFamilies.insert(_queue_family_indices.TransferFamily);
		}
		float queuePriority = 1.0f;
		for (auto queueFamily : uniqueQueueFamilies)
		{
			auto& queueCreateInfo = queueCreateInfos.emplace_back();
			queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
			queueCreateInfo.queueFamilyIndex = queueFamily;
			queueCreateInfo.queueCount = 1;
			queueCreateInfo.pQueuePriorities = &queuePriority;
		}

		VkPhysicalDeviceFeatures deviceFeatures{};
		deviceFeatures.samplerAnisotropy = VK_TRUE; // 允許紋理採樣器開啟各向異性過濾
		deviceFeatures.independentBlend = VK_TRUE; // 允許每個顏色附件使用獨立的混合狀態
		deviceFeatures.dualSrcBlend = VK_TRUE;      // 允許雙源混合因子

		VkPhysicalDevice16BitStorageFeatures bit16Features{};
		bit16Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;

		VkPhysicalDeviceFeatures2 deviceFeatures2{};
		deviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		deviceFeatures2.pNext = &bit16Features;
		vkGetPhysicalDeviceFeatures2(_physical_device, &deviceFeatures2);

		VkPhysicalDeviceVulkan13Features features13{};
		features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
		features13.dynamicRendering = VK_TRUE;      // 开启动态渲染
		features13.synchronization2 = VK_TRUE;      // 开启同步2
		if (bit16Features.storageBuffer16BitAccess == VK_TRUE &&
			bit16Features.storageInputOutput16 == VK_TRUE)
		{
			INVENT_LOG_INFO("硬件支持 16 位 shader.");
			features13.pNext = &bit16Features;			// 开启 16 位 shader
			_is_physical_device_16bit = true;
		}
		else
		{
			INVENT_LOG_WARNING("硬件不支持 16 位 shader.");
		}
		
		VkPhysicalDeviceVulkan12Features feat12{};
		feat12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		feat12.descriptorBindingPartiallyBound = VK_TRUE; // 部分綁定描述符
		feat12.runtimeDescriptorArray = VK_TRUE; // 運行時描述符陣列
		feat12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE; // 非均勻索引
		feat12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE; // 綁定後更新
		feat12.descriptorBindingVariableDescriptorCount = VK_TRUE;
		feat12.bufferDeviceAddress = VK_TRUE; // 开启Buffer设备地址
		feat12.drawIndirectCount = VK_TRUE;
		feat12.pNext = &features13;

		VkPhysicalDeviceVulkan11Features feat11 = {};
		feat11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
		feat11.shaderDrawParameters = VK_TRUE; // GPU 驱动渲染
		feat11.pNext = &feat12;

		VkDeviceCreateInfo deviceCreateInfo{};
		deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		deviceCreateInfo.pQueueCreateInfos = queueCreateInfos.data();
		deviceCreateInfo.queueCreateInfoCount = (uint32_t)queueCreateInfos.size();
		deviceCreateInfo.pEnabledFeatures = &deviceFeatures;
		deviceCreateInfo.enabledExtensionCount = (uint32_t)deviceExtensions.size();
		deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions.data();
		deviceCreateInfo.enabledLayerCount = 0;
		deviceCreateInfo.pNext = &feat11;

		if (VkResult result = vkCreateDevice(_physical_device, &deviceCreateInfo, nullptr, &_device))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] failed to create logical device! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		vkGetDeviceQueue(_device, _queue_family_indices.GraphicsFamily, 0, &_graphics_queue);
		vkGetDeviceQueue(_device, _queue_family_indices.PresentFamily, 0, &_present_queue);
		if (_queue_family_indices.HasTransferFamily)
			vkGetDeviceQueue(_device, _queue_family_indices.TransferFamily, 0, &_transfer_queue);

		return true;
	}

	bool IVulkanBase::CreateSwapChain()
	{
		auto surfaceFormat = _choose_swap_surface_format(_swap_chain_support.Formats);
		auto presentMode = _choose_swap_presenta_mode(_swap_chain_support.PresentModes);

		// 获取最新的 Surface Capabilities
		if (VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physical_device, _surface, &_swap_chain_support.Capabilities))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to Get Physical Device Surface Capabilities! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}
		auto extent = _choose_swap_extent(_swap_chain_support.Capabilities);
		if (extent.width == 0 || extent.height == 0)
		{
			INVENT_LOG_WARNING("[VulkanBase] [CreateSwapChain] extent.width == 0 || extent.height == 0.");
			return false;
		}

		uint32_t imageCount = _swap_chain_support.Capabilities.minImageCount + 1;
		if (_swap_chain_support.Capabilities.maxImageCount > 0 && imageCount > _swap_chain_support.Capabilities.maxImageCount)
		{
			imageCount = _swap_chain_support.Capabilities.maxImageCount;
		}
		// 判断支持功能
		VkSurfaceCapabilitiesKHR surfaceCapabilities;
		vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physical_device, _surface, &surfaceCapabilities);
		// For screenshot
		if (surfaceCapabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
		{
			_swap_chain_image_usages |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		}
		// For previous frame sampling
		if (surfaceCapabilities.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT)
		{
			_swap_chain_image_usages |= VK_IMAGE_USAGE_SAMPLED_BIT;
		}

		// VkSwapchainCreateInfoKHR
		VkSwapchainCreateInfoKHR createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		createInfo.surface = _surface;
		createInfo.minImageCount = imageCount;
		createInfo.imageFormat = surfaceFormat.format;
		createInfo.imageColorSpace = surfaceFormat.colorSpace;
		createInfo.imageExtent = extent;
		createInfo.imageArrayLayers = 1;
		createInfo.imageUsage = _swap_chain_image_usages;

		uint32_t queueFamilyIndices[] = { _queue_family_indices.GraphicsFamily, _queue_family_indices.PresentFamily };
		if (_queue_family_indices.GraphicsFamily != _queue_family_indices.PresentFamily)
		{
			createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
			createInfo.queueFamilyIndexCount = 2;
			createInfo.pQueueFamilyIndices = queueFamilyIndices;
		}
		else
		{
			createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
			createInfo.queueFamilyIndexCount = 0;
			createInfo.pQueueFamilyIndices = nullptr;
		}
		createInfo.preTransform = _swap_chain_support.Capabilities.currentTransform;
		createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		createInfo.presentMode = presentMode;
		createInfo.clipped = VK_TRUE;
		//
		createInfo.oldSwapchain = _old_swap_chain;

		// 
		if (VkResult result = vkCreateSwapchainKHR(_device, &createInfo, nullptr, &_swap_chain))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create a swapchain! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}
		if (_old_swap_chain != VK_NULL_HANDLE)
		{
			vkDestroySwapchainKHR(_device, _old_swap_chain, nullptr);
			_old_swap_chain = VK_NULL_HANDLE;
		}

		uint32_t swapchainImageCount;
		if (VkResult result = vkGetSwapchainImagesKHR(_device, _swap_chain, &swapchainImageCount, nullptr))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get the count of swapchain images! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}
		_swap_chain_images.resize(swapchainImageCount);
		if (VkResult result = vkGetSwapchainImagesKHR(_device, _swap_chain, &swapchainImageCount, _swap_chain_images.data()))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get swapchain images! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}
		_swap_chain_image_format = surfaceFormat.format;
		_swap_chain_extent = extent;
		_swap_chain_image_count = swapchainImageCount;

		return true;
	}

	bool IVulkanBase::CreateSwapChainImageView()
	{
		_swap_chain_image_views.resize(_swap_chain_images.size());
		for (size_t i = 0; i < _swap_chain_images.size(); ++i)
		{
			_swap_chain_image_views[i] = CreateImageView(_swap_chain_images[i], _swap_chain_image_format, VK_IMAGE_ASPECT_COLOR_BIT);
			if (_swap_chain_image_views[i] == nullptr)
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to Create SwapChainImageView! the number: {}.", i));
				return false;
			}
		}

		return true;
	}

	bool IVulkanBase::RecreateSwapChain()
	{
		auto& engine = IEngine::Instatnce();
		while (engine.GetWindowWidth() == 0 || engine.GetWindowHeight() == 0)
		{
			if (engine.GetEngineShouldExit().load(std::memory_order_acquire))
			{
				engine.GetEngineShouldExit().store(false, std::memory_order_release);
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}

		{
			std::lock_guard<std::mutex> lock(_queue_mutex);
			vkDeviceWaitIdle(_device);
		}

		if (!_cleanup_swap_chain() ||
			!CreateSwapChain() ||
			!CreateSwapChainImageView() ||
			!CreateDepthImageView())
		{
			return false;
		}

		INVENT_LOG_INFO(" [IVulkanBase] recreate swap chain.");
		return true;
	}

	bool IVulkanBase::CreateDepthImageView()
	{
		if (_depth_format == VK_FORMAT_UNDEFINED)
		{
			return false;
		}

		if (VkResult res = UseVmaCreateImage(_swap_chain_extent.width,
			_swap_chain_extent.height,
			1,
			_depth_format,
			VK_IMAGE_TILING_OPTIMAL,
			VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
			0,
			_depth_image))
		{
			INVENT_LOG_ERROR(std::format(" [IVulkanBase] create depth image error! result: {}.", static_cast<int>(res)));
			return false;
		}

		_depth_image_view = CreateImageView(_depth_image, _depth_format, VK_IMAGE_ASPECT_DEPTH_BIT);
		if (_depth_image_view == nullptr)
		{
			INVENT_LOG_ERROR(" [IVulkanBase] create depth image view error!");
			return false;
		}

		return true;
	}

	bool IVulkanBase::CreateVmaAllocator()
	{
		VmaVulkanFunctions vulkanFunctions = {};
		vulkanFunctions.vkGetInstanceProcAddr = &vkGetInstanceProcAddr;
		vulkanFunctions.vkGetDeviceProcAddr = &vkGetDeviceProcAddr;

		VmaAllocatorCreateInfo allocatorCreateInfo = {};
		allocatorCreateInfo.flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT | VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
		allocatorCreateInfo.vulkanApiVersion = _api_version;
		allocatorCreateInfo.physicalDevice = _physical_device;
		allocatorCreateInfo.device = _device;
		allocatorCreateInfo.instance = _instance;
		allocatorCreateInfo.pVulkanFunctions = &vulkanFunctions;

		if (VkResult result = vmaCreateAllocator(&allocatorCreateInfo, &vmaAllocator))
		{
			INVENT_LOG_ERROR("[VulkanBase] Create Vma Allocator error!");
			return false;
		}
		INVENT_LOG_INFO("[VulkanBase] Create Vma Allocator done.");
		return true;
	}

	bool IVulkanBase::FindDepthFormat()
	{
		_depth_format = _find_supported_format(
			{ VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT },
			VK_IMAGE_TILING_OPTIMAL,
			VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
		);
		if (VK_FORMAT_UNDEFINED == _depth_format)
		{
			INVENT_LOG_ERROR("[VulkanBase] Failed to find supported depth format!");
			return false;
		}
		return true;
	}

	bool IVulkanBase::InitializeAllOffscreenPasses()
	{
		INVENT_LOG_WARNING("[VulkanBase] InitializeAllOffscreenPasses 还未实现.");
		return true;
	}

	bool IVulkanBase::InitDescriptorCounts()
	{
		_absolute_descriptor_limit = std::min({ IVulkan::MAX_BINDLESS_TEXTURES,
			_descriptor_indexing_properties.maxDescriptorSetUpdateAfterBindSampledImages,
			_descriptor_indexing_properties.maxPerStageDescriptorUpdateAfterBindSampledImages });
		INVENT_LOG_INFO(std::format("[VulkanBase] Absolute descriptor count : {}.", _absolute_descriptor_limit));
		_current_descriptor_count = std::min(IVulkan::DEF_BINDLESS_TEXTURES, _absolute_descriptor_limit);
		return true;
	}

	bool IVulkanBase::CreateBindlessDescriptorPool()
	{
		VkDescriptorPoolSize poolSizes[2];
		// binding 0 為全域採樣器提供空間
		poolSizes[0].type = VK_DESCRIPTOR_TYPE_SAMPLER;
		poolSizes[0].descriptorCount = 10;
		// 為 binding 1 的 Bindless 貼圖大陣列提供空間
		poolSizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		poolSizes[1].descriptorCount = _current_descriptor_count;

		VkDescriptorPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.pNext = nullptr;
		poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
		poolInfo.maxSets = 1;
		poolInfo.poolSizeCount = 2;
		poolInfo.pPoolSizes = poolSizes;

		if (VkResult result = vkCreateDescriptorPool(_device, &poolInfo, nullptr, &_bindless_descriptor_pool))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create descriptor pool! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		return true;
	}

	bool IVulkanBase::CreateOtherDsecriptorPools()
	{
		std::vector<VkDescriptorPoolSize> poolSizes{};
		// 1. 為 Set 0 binding 0 的全域鏡頭 Uniform Buffer (ubo) 規劃空間
		VkDescriptorPoolSize uboPoolSize{};
		uboPoolSize.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		uboPoolSize.descriptorCount = IVulkan::MAX_ALLOCATED_SETS; // 每幀需要 1 個，總共需要 maxAllocatedSets 個
		poolSizes.push_back(uboPoolSize);

		// 2. 為 Set 0 除 binding 0 的 buffer 規劃空間
		VkDescriptorPoolSize ssboPoolSize{};
		ssboPoolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		ssboPoolSize.descriptorCount = IVulkan::MAX_ALLOCATED_SETS * _set0_binding_count; // 每幀需要
		poolSizes.push_back(ssboPoolSize);

		VkDescriptorPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.pNext = nullptr;
		poolInfo.flags = 0; // 全域 UBO/SSBO 在錄製前即確定，不需要 UPDATE_AFTER_BIND_BIT
		poolInfo.maxSets = IVulkan::MAX_ALLOCATED_SETS; // 這個 Pool 剛好只夠分配每幀所需的 Set 0 數量
		poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
		poolInfo.pPoolSizes = poolSizes.data();

		// 建立 _other_descriptor_pool
		if (VkResult result = vkCreateDescriptorPool(_device, &poolInfo, nullptr, &_other_descriptor_pool))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create other descriptor pool! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		return true;
	}

	bool IVulkanBase::CreateImguiDescriptorPool()
	{
		VkDescriptorPoolSize pool_sizes[] = { { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
				{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
				{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
				{ VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
				{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
				{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
				{ VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 } };
		VkDescriptorPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
		poolInfo.maxSets = 1000;
		poolInfo.poolSizeCount = (uint32_t)std::size(pool_sizes);
		poolInfo.pPoolSizes = pool_sizes;
		if (VkResult result = vkCreateDescriptorPool(_device, &poolInfo, nullptr, &_imgui_descriptor_pool))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create imgui descriptor pool! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		return true;
	}

	bool IVulkanBase::CreateGlobalPipelineLayout()
	{
		// Set0 
		// binding 0 : ubo
		VkDescriptorSetLayoutBinding uboLayoutBinding{};
		uboLayoutBinding.binding = 0;
		uboLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		uboLayoutBinding.descriptorCount = 1;
		uboLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
		uboLayoutBinding.pImmutableSamplers = nullptr;
		// binding 1 : point light ssbo
		VkDescriptorSetLayoutBinding pointLightSSBOLayoutBinding{};
		pointLightSSBOLayoutBinding.binding = 1;
		pointLightSSBOLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		pointLightSSBOLayoutBinding.descriptorCount = 1;
		pointLightSSBOLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		pointLightSSBOLayoutBinding.pImmutableSamplers = nullptr;
		++_set0_binding_count;
		// binding 2 : 全場景物體實例總表 SSBO (存放所有 IVulkan::InstanceData)
		VkDescriptorSetLayoutBinding instanceDataSSBOLayoutBinding{};
		instanceDataSSBOLayoutBinding.binding = 2;
		instanceDataSSBOLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		instanceDataSSBOLayoutBinding.descriptorCount = 1;
		instanceDataSSBOLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT; // 頂點和計算著色器都需要
		++_set0_binding_count;
		// binding 3 : 間接繪製命令緩衝區 SSBO (Compute 寫入，Render 讀取)
		VkDescriptorSetLayoutBinding indirectCommandSSBOLayoutBinding{};
		indirectCommandSSBOLayoutBinding.binding = 3;
		indirectCommandSSBOLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		indirectCommandSSBOLayoutBinding.descriptorCount = 1;
		indirectCommandSSBOLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT; // 主要由 Compute Shader 寫入
		++_set0_binding_count;
		// binding 4 : 纹理流式 mip 反馈 SSBO
		// 视锥裁剪 CS InterlockedMin 写 -> 帧末拷 readback -> CPU 下下帧读
		VkDescriptorSetLayoutBinding mipFeedbackLayoutBinding{};
		mipFeedbackLayoutBinding.binding = 4;
		mipFeedbackLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		mipFeedbackLayoutBinding.descriptorCount = 1;
		mipFeedbackLayoutBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		mipFeedbackLayoutBinding.pImmutableSamplers = nullptr;
		++_set0_binding_count;
		// binding 5 : 鼠标悬停反馈
		VkDescriptorSetLayoutBinding mouseBackLayoutBinding{};
		mouseBackLayoutBinding.binding = 5;
		mouseBackLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		mouseBackLayoutBinding.descriptorCount = 1;
		mouseBackLayoutBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		++_set0_binding_count;

		std::vector<VkDescriptorSetLayoutBinding> set0Bindings = {
			uboLayoutBinding,
			pointLightSSBOLayoutBinding,
			instanceDataSSBOLayoutBinding,
			indirectCommandSSBOLayoutBinding,
			mipFeedbackLayoutBinding,
			mouseBackLayoutBinding
		};
		auto set0Layout = _create_descriptor_set_layout(set0Bindings);

		// Set1 Bindless Layout
		// binding 0 : 全局采样器
		VkDescriptorSetLayoutBinding globalSamplerLayoutBinding{};
		globalSamplerLayoutBinding.binding = 0;
		globalSamplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
		globalSamplerLayoutBinding.descriptorCount = 1;
		globalSamplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
		globalSamplerLayoutBinding.pImmutableSamplers = nullptr;
		// binding 1 : 贴图阵列
		VkDescriptorSetLayoutBinding textureListLayoutBinding{};
		textureListLayoutBinding.binding = 1;
		textureListLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		textureListLayoutBinding.descriptorCount = _absolute_descriptor_limit;
		textureListLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
		textureListLayoutBinding.pImmutableSamplers = nullptr;
		std::vector<VkDescriptorSetLayoutBinding> set1Bindings = {
			globalSamplerLayoutBinding,
			textureListLayoutBinding
		};
		auto set1Layout = _create_descriptor_set_layout(set1Bindings, true);

		// set2
		// binding 0 : cube texture sampler

		// binding 1 : cube texture bindless

		_descriptor_set_layouts = {
			set0Layout,
			set1Layout
		};

		VkPushConstantRange pushConstantRange{};
		// 计算着色器 (视锥裁剪/拾取) 与 后处理全屏 pass (片元着色器读取源纹理 bindless 槽位) 共用同一套 push constants,
		// 因此 push constant range 必须同时覆盖 compute / vertex / fragment 阶段
		_push_constant_stage_flags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		pushConstantRange.stageFlags = _push_constant_stage_flags;
		pushConstantRange.offset = 0;
		pushConstantRange.size = sizeof(IVulkan::PushConstants);

		VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
		pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipelineLayoutInfo.setLayoutCount = static_cast<uint32_t>(_descriptor_set_layouts.size());
		pipelineLayoutInfo.pSetLayouts = _descriptor_set_layouts.data();
		pipelineLayoutInfo.pushConstantRangeCount = 1;
		pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

		if (VkResult result = vkCreatePipelineLayout(_device, &pipelineLayoutInfo, nullptr, &_global_pipeline_layout))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create global pipeline layout! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		return true;
	}

	bool IVulkanBase::AllocaGlobalBindlessDescriptorSet()
	{
		// 1. 設置變長度陣列的實際分配數量
		VkDescriptorSetVariableDescriptorCountAllocateInfo variableCountInfo{};
		variableCountInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
		variableCountInfo.descriptorSetCount = 1;
		variableCountInfo.pDescriptorCounts = &_current_descriptor_count;

		// 2. 填充常規的 Allocate 資訊
		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = _bindless_descriptor_pool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &_descriptor_set_layouts[1]; // set1Layout (Bindless)
		allocInfo.pNext = &variableCountInfo;

		if (VkResult result = vkAllocateDescriptorSets(_device, &allocInfo, &_global_bindless_descriptor_set))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create global descriptor set! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		return true;
	}

	bool IVulkanBase::CreateCommandPool()
	{
		VkCommandPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolInfo.queueFamilyIndex = _queue_family_indices.GraphicsFamily;
		if (VkResult result = vkCreateCommandPool(_device, &poolInfo, nullptr, &_command_pool))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create command pool! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		if (_queue_family_indices.HasTransferFamily)
		{
			VkCommandPoolCreateInfo TransPoolInfo{};
			TransPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
			TransPoolInfo.queueFamilyIndex = _queue_family_indices.TransferFamily;
			TransPoolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
			if (VkResult result = vkCreateCommandPool(_device, &TransPoolInfo, nullptr, &_transfer_command_pool))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create transfer command pool! VkResult: {}.", static_cast<int32_t>(result)));
				return false;
			}
		}

		return true;
	}

	void IVulkanBase::Terminate()
	{
		// 1. 確保設備目前沒有正在執行的異步任務
		if (_device != VK_NULL_HANDLE)
		{
			std::lock_guard<std::mutex> lock(_queue_mutex);
			vkDeviceWaitIdle(_device);
		}

		// 2. 銷毀指令池（會連同從該池分配的 Command Buffers 一併釋放）
		if (_command_pool != VK_NULL_HANDLE)
		{
			vkDestroyCommandPool(_device, _command_pool, nullptr);
			_command_pool = VK_NULL_HANDLE;
		}
		if (_transfer_command_pool != VK_NULL_HANDLE)
		{
			vkDestroyCommandPool(_device, _transfer_command_pool, nullptr);
			_transfer_command_pool = VK_NULL_HANDLE;
		}

		// 3. 銷毀 Swapchain 相關資源（Image Views）
		// 註：Swapchain 的 VkImage 是由 Swapchain 管理的，不需要手動 vkDestroyImage
		// depth image & depth image view
		if (_depth_image_view != VK_NULL_HANDLE)
		{
			vkDestroyImageView(_device, _depth_image_view, nullptr);
			_depth_image_view = VK_NULL_HANDLE;
		}
		if (_depth_image != VK_NULL_HANDLE)
		{
			UseVmaDestroyImage(_depth_image);
			_depth_image = VK_NULL_HANDLE;
		}
		for (auto imageView : _swap_chain_image_views)
		{
			if (imageView != VK_NULL_HANDLE)
			{
				vkDestroyImageView(_device, imageView, nullptr);
			}
		}
		_swap_chain_image_views.clear();
		_swap_chain_images.clear();

		// 4. 銷毀 Swapchain 本身
		if (_swap_chain != VK_NULL_HANDLE)
		{
			vkDestroySwapchainKHR(_device, _swap_chain, nullptr);
			_swap_chain = VK_NULL_HANDLE;
		}
		if (_old_swap_chain != VK_NULL_HANDLE)
		{
			vkDestroySwapchainKHR(_device, _old_swap_chain, nullptr);
			_old_swap_chain = VK_NULL_HANDLE;
		}

		// 5. 銷毀描述符池（會連同分配的 Descriptor Sets 一併釋放，包含您的 Bindless Set）
		if (_bindless_descriptor_pool != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorPool(_device, _bindless_descriptor_pool, nullptr);
			_bindless_descriptor_pool = VK_NULL_HANDLE;
			_global_bindless_descriptor_set = VK_NULL_HANDLE;
		}
		if (_other_descriptor_pool != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorPool(_device, _other_descriptor_pool, nullptr);
			_other_descriptor_pool = VK_NULL_HANDLE;
		}
		if (_imgui_descriptor_pool != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorPool(_device, _imgui_descriptor_pool, nullptr);
			_imgui_descriptor_pool = VK_NULL_HANDLE;
		}

		// 6. 銷毀 Pipeline Layout 與 Descriptor Set Layouts
		if (_global_pipeline_layout != VK_NULL_HANDLE)
		{
			vkDestroyPipelineLayout(_device, _global_pipeline_layout, nullptr);
			_global_pipeline_layout = VK_NULL_HANDLE;
		}
		for (auto layout : _descriptor_set_layouts)
		{
			if (layout != VK_NULL_HANDLE)
			{
				vkDestroyDescriptorSetLayout(_device, layout, nullptr);
			}
		}
		_descriptor_set_layouts.clear();

		if (vmaAllocator != nullptr)
		{ // 註：VMA 句柄通常是指針類型，與 nullptr 比較
			vmaDestroyAllocator(vmaAllocator);
			vmaAllocator = nullptr;
		}

		// 7. 銷毀邏輯設備（VkQueue 不需要手動銷毀，它們會隨著 Device 銷毀而自動釋放）
		if (_device != VK_NULL_HANDLE)
		{
			vkDestroyDevice(_device, nullptr);
			_device = VK_NULL_HANDLE;
			_graphics_queue = VK_NULL_HANDLE;
			_present_queue = VK_NULL_HANDLE;
			_transfer_queue = VK_NULL_HANDLE;
		}

		// 8. 銷毀 Surface 視窗表面（必須在 Instance 銷毀前完成）
		if (_surface != VK_NULL_HANDLE)
		{
			vkDestroySurfaceKHR(_instance, _surface, nullptr);
			_surface = VK_NULL_HANDLE;
		}

		// 9. 銷毀除錯回調
		if (_debug_messenger != VK_NULL_HANDLE)
		{
			auto func = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(_instance, "vkDestroyDebugUtilsMessengerEXT");
			if (func != nullptr)
			{
				func(_instance, _debug_messenger, nullptr);
			}
			_debug_messenger = VK_NULL_HANDLE;
		}

		// 10. 最後銷毀 Vulkan 實例
		if (_instance != VK_NULL_HANDLE)
		{
			vkDestroyInstance(_instance, nullptr);
			_instance = VK_NULL_HANDLE;
		}

		// 11. 重置其他基礎型別或結構體狀態
		_physical_device = VK_NULL_HANDLE;
		_current_descriptor_count = 0;
		_swap_chain_image_count = 0;
	}

	VkResult IVulkanBase::AllocateDescriptSetFromOtherDescriptorPools(VkDescriptorSet& descriptor_set, size_t layout_index)
	{
		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = _other_descriptor_pool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &_descriptor_set_layouts[layout_index];

		return vkAllocateDescriptorSets(_device, &allocInfo, &descriptor_set);
	}

	VkPipeline IVulkanBase::CreateGraphicsPipeline(const GraphicsPipelineConfig& config)
	{
		std::vector<VkPipelineShaderStageCreateInfo> shaderStages;

		bool hasSpec{ false };
		// shader 特化常数
		std::vector<VkSpecializationMapEntry> specMapEntries;
		std::vector<std::int32_t> specValues;
		VkSpecializationInfo specInfo{};

		if (!config.SpecDatas.empty())
		{
			size_t i{ 0 };
			for (auto& pair : config.SpecDatas)
			{
				auto& specMapEntry = specMapEntries.emplace_back();
				specMapEntry.constantID = pair.first;
				specMapEntry.offset = static_cast<std::uint32_t>(i * sizeof(std::int32_t));
				specMapEntry.size = sizeof(std::int32_t);

				specValues.push_back(pair.second);

				++i;
			}
			hasSpec = true;

			specInfo.mapEntryCount = static_cast<std::uint32_t>(specMapEntries.size());
			specInfo.pMapEntries = specMapEntries.data();
			specInfo.dataSize = specValues.size() * sizeof(std::int32_t);
			specInfo.pData = specValues.data();
		}

		// 頂點階段
		VkPipelineShaderStageCreateInfo vertStageInfo{};
		vertStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		vertStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
		vertStageInfo.module = config.VertexShader;
		vertStageInfo.pName = "main";
		vertStageInfo.pSpecializationInfo = hasSpec ? &specInfo : nullptr;
		shaderStages.push_back(vertStageInfo);

		if (config.FragmentShader != VK_NULL_HANDLE)
		{
			VkPipelineShaderStageCreateInfo fragStageInfo{};
			fragStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			fragStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
			fragStageInfo.module = config.FragmentShader;
			fragStageInfo.pName = "main";
			fragStageInfo.pSpecializationInfo = hasSpec ? &specInfo : nullptr;
			shaderStages.push_back(fragStageInfo);
		}

		// 頂點輸入狀態 (Manual Vertex Fetch 核心：保持留空)
		VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
		vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

		// 幾何拓撲
		VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
		inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

		// 光柵化
		VkPipelineRasterizationStateCreateInfo rasterizer{};
		rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
		rasterizer.lineWidth = 1.0f;
		rasterizer.cullMode = config.CullMode;
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.depthBiasEnable = (config.FragmentShader == VK_NULL_HANDLE) ? VK_TRUE : VK_FALSE;

		// 多重採樣
		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		// 深度測試狀態
		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = config.EnableDepthTest;
		depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
		if (config.BlendMode == ModelBlendMode::Translucent)
		{
			depthStencil.depthWriteEnable = VK_FALSE;
		}
		else
		{
			depthStencil.depthWriteEnable = config.EnableDepthTest;
		}

		// 顏色混合狀態
		VkPipelineColorBlendAttachmentState colorBlendAttachment{};
		colorBlendAttachment.colorWriteMask = 0xf;
		if (config.BlendMode == ModelBlendMode::Translucent)
		{
			colorBlendAttachment.blendEnable = VK_TRUE;
			colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
			colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
			colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
		}
		else
		{
			colorBlendAttachment.blendEnable = VK_FALSE;
		}

		// 第二颜色附件 (U32): 不混合, 直接写入
		VkPipelineColorBlendAttachmentState secondBlendAttachment{};
		secondBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;

		// 必须在外层作用域声明，避免悬空指针
		VkPipelineColorBlendAttachmentState blendAttachments[2] = { colorBlendAttachment, secondBlendAttachment };

		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		if (config.FragmentShader == VK_NULL_HANDLE)
		{
			colorBlending.attachmentCount = 0;
		}
		else if (config.SecondColorAttachmentFormat != VK_FORMAT_UNDEFINED)
		{
			colorBlending.attachmentCount = 2;
			colorBlending.pAttachments = blendAttachments;
		}
		else
		{
			colorBlending.attachmentCount = 1;
			colorBlending.pAttachments = &colorBlendAttachment;
		}

		// 動態狀態
		std::array<VkDynamicState, 2> dynamicStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
		dynamicState.pDynamicStates = dynamicStates.data();

		VkPipelineViewportStateCreateInfo viewportState{};
		viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewportState.viewportCount = 1;
		viewportState.scissorCount = 1;

		// 核心：Vulkan 1.3+ 動態渲染結構體設定
		VkPipelineRenderingCreateInfo pipelineRenderingCI{};
		pipelineRenderingCI.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
		// 必须在外层作用域声明，避免悬空指针
		VkFormat formats[2] = { config.ColorAttachmentFormat, config.SecondColorAttachmentFormat };

		if (config.FragmentShader != VK_NULL_HANDLE)
		{
			if (config.SecondColorAttachmentFormat != VK_FORMAT_UNDEFINED)
			{
				pipelineRenderingCI.colorAttachmentCount = 2;
				pipelineRenderingCI.pColorAttachmentFormats = formats;
			}
			else
			{
				pipelineRenderingCI.colorAttachmentCount = 1;
				pipelineRenderingCI.pColorAttachmentFormats = &config.ColorAttachmentFormat;
			}
		}
		else
		{
			pipelineRenderingCI.colorAttachmentCount = 0; // 陰影管線無顏色輸出
		}
		if (config.EnableDepthTest || config.FragmentShader == VK_NULL_HANDLE)
		{
			pipelineRenderingCI.depthAttachmentFormat = config.DepthAttachmentFormat;
		}
		else
		{
			pipelineRenderingCI.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
		}

		// 總裝管線
		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = static_cast<uint32_t>(shaderStages.size());
		pipelineInfo.pStages = shaderStages.data();
		pipelineInfo.pVertexInputState = &vertexInputInfo;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = _global_pipeline_layout;
		pipelineInfo.pNext = &pipelineRenderingCI; // 1.3 核心：串接動態渲染格式
		pipelineInfo.renderPass = VK_NULL_HANDLE;  // 不需要傳入實體 RenderPass

		VkPipeline graphicsPipeline;
		if (VkResult result = vkCreateGraphicsPipelines(_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &graphicsPipeline))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create graphics pipeline! VkResult: {}.", static_cast<int32_t>(result)));
			return VK_NULL_HANDLE;
		}

		return graphicsPipeline;
	}

	VkPipeline IVulkanBase::CreateComputePipeline(VkShaderModule compute_shader, const std::vector<std::pair<std::uint32_t, std::int32_t>>& SpecDatas)
	{
		if (compute_shader == VK_NULL_HANDLE) return VK_NULL_HANDLE;

		bool hasSpec{ false };
		// shader 特化常数
		std::vector<VkSpecializationMapEntry> specMapEntries;
		std::vector<std::int32_t> specValues;
		VkSpecializationInfo specInfo{};

		if (!SpecDatas.empty())
		{
			size_t i{ 0 };
			for (auto& pair : SpecDatas)
			{
				auto& specMapEntry = specMapEntries.emplace_back();
				specMapEntry.constantID = pair.first;
				specMapEntry.offset = static_cast<std::uint32_t>(i * sizeof(std::int32_t));
				specMapEntry.size = sizeof(std::int32_t);

				specValues.push_back(pair.second);

				++i;
			}
			hasSpec = true;

			specInfo.mapEntryCount = static_cast<std::uint32_t>(specMapEntries.size());
			specInfo.pMapEntries = specMapEntries.data();
			specInfo.dataSize = specValues.size() * sizeof(std::int32_t);
			specInfo.pData = specValues.data();
		}

		VkComputePipelineCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		info.stage.module = compute_shader;
		info.stage.pName = "main";
		info.stage.pSpecializationInfo = hasSpec ? &specInfo : nullptr;
		info.layout = _global_pipeline_layout;	// 与图形管线同一套 set0/set1
		VkPipeline pipeline = VK_NULL_HANDLE;
		if (VkResult r = vkCreateComputePipelines(_device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create compute pipeline! VkResult: {}.", static_cast<std::int32_t>(r)));
			return VK_NULL_HANDLE;
		}
		return pipeline;
	}

	VkShaderModule IVulkanBase::CreateShaderMoudleFromMemory(const void* code, size_t code_size)
	{
		if (code == nullptr || code_size == 0 || (code_size % 4) != 0)
		{
			INVENT_LOG_ERROR("[VulkanBase] Invalid shader code data!");
			return VK_NULL_HANDLE;
		}

		VkShaderModuleCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		createInfo.codeSize = code_size;
		createInfo.pCode = reinterpret_cast<const uint32_t*>(code);

		VkShaderModule shaderMoudle;
		if (VkResult result = vkCreateShaderModule(_device, &createInfo, nullptr, &shaderMoudle))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create a shader module! VkResult: {}.", static_cast<int32_t>(result)));
			return VK_NULL_HANDLE;
		}

		return shaderMoudle;
	}

	VkShaderModule IVulkanBase::CreateShaderMoudle(const std::string& path)
	{
		std::vector<char> shaderCode;
		if (!IEngineTools::ReadFile(path, shaderCode))
		{
			return VK_NULL_HANDLE;
		}

		return CreateShaderMoudleFromMemory(shaderCode.data(), shaderCode.size());
	}

	void IVulkanBase::DestroyShaderMoudle(VkShaderModule shader_moudle)
	{
		if (shader_moudle != VK_NULL_HANDLE)
			vkDestroyShaderModule(_device, shader_moudle, nullptr);
	}

	VkDeviceAddress IVulkanBase::GetBufferDeviceAddress(VkBuffer buffer)
	{
		VkBufferDeviceAddressInfo addressInfo{};
		addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
		addressInfo.buffer = buffer;

		return vkGetBufferDeviceAddress(_device, &addressInfo);
	}

	void IVulkanBase::UpdateBindlessTextureSlot(uint32_t slot_id, VkImageView texture_image_view)
	{
		if (slot_id >= _current_descriptor_count ||
			texture_image_view == VK_NULL_HANDLE)
			return;

		VkDescriptorImageInfo imageInfo{};
		imageInfo.imageView = texture_image_view;
		imageInfo.sampler = VK_NULL_HANDLE;
		imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkWriteDescriptorSet textureWrite{};
		textureWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		textureWrite.dstSet = _global_bindless_descriptor_set;
		textureWrite.dstBinding = 1;
		textureWrite.dstArrayElement = slot_id;
		textureWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		textureWrite.descriptorCount = 1;
		textureWrite.pImageInfo = &imageInfo;

		vkUpdateDescriptorSets(_device, 1, &textureWrite, 0, nullptr);
	}

	bool IVulkanBase::CreateSyncObjects(std::vector<VkFence>& frameFence, std::vector<VkSemaphore>& acquireSemaphores, std::vector<VkSemaphore>& submitSemaphores)
	{
		VkSemaphoreCreateInfo semaphoreInfo{};
		semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

		VkFenceCreateInfo fenceInfo{};
		fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; // 初始状态为已信号，避免第一次等待时死锁

		frameFence.resize(IVulkan::MAX_FRAMES_IN_FLIGHT);
		for (std::uint32_t i = 0; i < IVulkan::MAX_FRAMES_IN_FLIGHT; ++i)
		{
			if (VkResult result = vkCreateFence(_device, &fenceInfo, nullptr, &frameFence[i]))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create fences! VkResult: {}.", static_cast<int32_t>(result)));
				return false;
			}
		}
		acquireSemaphores.resize(IVulkan::MAX_FRAMES_IN_FLIGHT);
		for (std::uint32_t i = 0; i < IVulkan::MAX_FRAMES_IN_FLIGHT; ++i)
		{
			if (VkResult result = vkCreateSemaphore(_device, &semaphoreInfo, nullptr, &acquireSemaphores[i]))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create _acquire_semaphores! VkResult: {}.", static_cast<int32_t>(result)));
				return false;
			}
		}
		submitSemaphores.resize(_swap_chain_image_count);
		for (std::uint32_t i = 0; i < _swap_chain_image_count; ++i)
		{
			if (VkResult result = vkCreateSemaphore(_device, &semaphoreInfo, nullptr, &submitSemaphores[i]))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create _submit_semaphores! VkResult: {}.", static_cast<int32_t>(result)));
				return false;
			}
		}

		return true;
	}

	bool IVulkanBase::CreateCommandBuffers(std::vector<VkCommandBuffer>& buffers)
	{
		VkCommandBufferAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.commandPool = _command_pool;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = IVulkan::MAX_FRAMES_IN_FLIGHT;

		buffers.resize(IVulkan::MAX_FRAMES_IN_FLIGHT);
		if (VkResult result = vkAllocateCommandBuffers(_device, &allocInfo, buffers.data()))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to allocate command buffers!	VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		return true;
	}

	bool IVulkanBase::ResizeBindlessDescriptorPoolAndGobalSet()
	{
		if (_current_descriptor_count == _absolute_descriptor_limit)
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] 当前 bindless descriptor pool 无法扩容，因为已经达到了上限: {}.", _absolute_descriptor_limit));
			return false;
		}
		uint32_t newDescriptorCount = std::min(_current_descriptor_count * 2, _absolute_descriptor_limit);
		INVENT_LOG_INFO(std::format("[ VulkanBase ] Resize current descriptor count : {}.", newDescriptorCount));

		VkDescriptorPoolSize poolSizes[1];
		poolSizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		poolSizes[0].descriptorCount = newDescriptorCount;

		VkDescriptorPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.pNext = nullptr;
		poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
		poolInfo.maxSets = 1;
		poolInfo.poolSizeCount = 1;
		poolInfo.pPoolSizes = poolSizes;

		VkDescriptorPool newPool;
		if (VkResult result = vkCreateDescriptorPool(_device, &poolInfo, nullptr, &newPool))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create new descriptor pool! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		VkDescriptorSetVariableDescriptorCountAllocateInfo variableCountInfo{};
		variableCountInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
		variableCountInfo.descriptorSetCount = 1;
		variableCountInfo.pDescriptorCounts = &newDescriptorCount;

		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = newPool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &_descriptor_set_layouts[1]; // set1Layout (Bindless)
		allocInfo.pNext = &variableCountInfo;

		VkDescriptorSet newDescriptorSet;
		if (VkResult result = vkAllocateDescriptorSets(_device, &allocInfo, &newDescriptorSet))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create new global descriptor set! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}

		VkCopyDescriptorSet copyInfo{};
		copyInfo.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
		copyInfo.pNext = nullptr;
		copyInfo.srcSet = _global_bindless_descriptor_set;
		copyInfo.srcBinding = 1;             // 你的 Bindless 綁定點
		copyInfo.srcArrayElement = 0;
		copyInfo.dstSet = newDescriptorSet;
		copyInfo.dstBinding = 1;             // 新集的綁定點
		copyInfo.dstArrayElement = 0;
		copyInfo.descriptorCount = _current_descriptor_count; // 複製舊有的數量

		vkUpdateDescriptorSets(_device, 0, nullptr, 1, &copyInfo);

		if (_bindless_descriptor_pool != VK_NULL_HANDLE)
		{
			// 注意：確保 GPU 此時沒有在使用舊的 descriptor set！
			vkDestroyDescriptorPool(_device, _bindless_descriptor_pool, nullptr);
		}

		_bindless_descriptor_pool = newPool;
		_global_bindless_descriptor_set = newDescriptorSet;
		_current_descriptor_count = newDescriptorCount;

		return true;
	}

	VkCommandBuffer IVulkanBase::BeginSingleTimeCommands()
	{
		VkCommandBufferAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandPool = _command_pool;
		allocInfo.commandBufferCount = 1;

		VkCommandBuffer commandBuffer;
		vkAllocateCommandBuffers(_device, &allocInfo, &commandBuffer);

		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

		vkBeginCommandBuffer(commandBuffer, &beginInfo);

		return commandBuffer;
	}

	void IVulkanBase::EndSingleTimeCommands(VkCommandBuffer command_buffer)
	{
		vkEndCommandBuffer(command_buffer);

		VkSubmitInfo submitInfo{};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &command_buffer;

		{
			std::lock_guard<std::mutex> lock(_queue_mutex);
			vkQueueSubmit(_graphics_queue, 1, &submitInfo, VK_NULL_HANDLE);
			vkQueueWaitIdle(_graphics_queue);
		}

		vkFreeCommandBuffers(_device, _command_pool, 1, &command_buffer);
	}

	void IVulkanBase::InsertVmaBufferCache(VkBuffer buffer, VmaAllocation allocation)
	{
		std::unique_lock<std::shared_mutex> lock(BufferCacheMutex);
		(*MapBufferAllocation)[reinterpret_cast<std::uint64_t>(buffer)] = allocation;
	}

	void IVulkanBase::InsertVmaImageCache(VkImage image, VmaAllocation allocation)
	{
		std::unique_lock<std::shared_mutex> lock(ImageCacheMutex);
		(*MapImageAllocation)[reinterpret_cast<std::uint64_t>(image)] = allocation;
	}

	VmaAllocation IVulkanBase::GetFormBufferCache(VkBuffer buffer)
	{
		std::shared_lock<std::shared_mutex> lock(BufferCacheMutex);
		auto iter = MapBufferAllocation->find(reinterpret_cast<std::uint64_t>(buffer));
		if (iter != MapBufferAllocation->end())
			return iter->second;
		return nullptr;
	}

	VmaAllocation IVulkanBase::GetFormImageCache(VkImage image)
	{
		std::shared_lock<std::shared_mutex> lock(ImageCacheMutex);
		auto iter = MapImageAllocation->find(reinterpret_cast<std::uint64_t>(image));
		if (iter != MapImageAllocation->end())
			return iter->second;
		return nullptr;
	}

	void IVulkanBase::EraseBufferCache(VkBuffer buffer)
	{
		std::unique_lock<std::shared_mutex> lock(BufferCacheMutex);
		MapBufferAllocation->erase(reinterpret_cast<std::uint64_t>(buffer));
	}

	void IVulkanBase::EraseImageCache(VkImage image)
	{
		std::unique_lock<std::shared_mutex> lock(ImageCacheMutex);
		MapImageAllocation->erase(reinterpret_cast<std::uint64_t>(image));
	}

	VkResult IVulkanBase::UseVmaCreateBuffer(VkDeviceSize size,
		VkBufferUsageFlags usage,
		VmaAllocationCreateFlags vma_flags,
		VkBuffer& buffer,
		void** out_mapped_data)
	{
		return UseVmaCreateBuffer(size,
			usage,
			vma_flags,
			0,
			buffer,
			out_mapped_data);
	}

	VkResult IVulkanBase::UseVmaCreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags vma_flags, VkMemoryPropertyFlags mem_flags, VkBuffer& buffer, void** out_mapped_data)
	{
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = size;
		bufferInfo.usage = usage;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo vmaAllocCreateInfo{};
		vmaAllocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
		vmaAllocCreateInfo.flags = vma_flags;
		vmaAllocCreateInfo.requiredFlags = mem_flags;

		VmaAllocation allocation;
		VmaAllocationInfo vmaAllocInfo{};
		if (VkResult result = vmaCreateBuffer(vmaAllocator, &bufferInfo, &vmaAllocCreateInfo, &buffer, &allocation, &vmaAllocInfo))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create buffer! VkBufferUsageFlags : {}, VkResult: {}.", static_cast<int32_t>(usage), static_cast<int32_t>(result)));
			return result;
		}

		{
			std::unique_lock<std::shared_mutex> lock(BufferCacheMutex);
			(*MapBufferAllocation)[reinterpret_cast<std::uint64_t>(buffer)] = allocation;
		}

		if (out_mapped_data && (vma_flags & VMA_ALLOCATION_CREATE_MAPPED_BIT))
		{
			*out_mapped_data = vmaAllocInfo.pMappedData;
		}

		return VK_SUCCESS;
	}

	void IVulkanBase::UseVmaDestroyBuffer(VkBuffer buffer)
	{
		std::unique_lock<std::shared_mutex> lock(BufferCacheMutex);

		auto iter = MapBufferAllocation->find(reinterpret_cast<std::uint64_t>(buffer));
		if (iter != MapBufferAllocation->end())
			vmaDestroyBuffer(vmaAllocator, buffer, iter->second);
		MapBufferAllocation->erase(reinterpret_cast<std::uint64_t>(buffer));
	}

	VkResult IVulkanBase::UseVmaCreateImage(uint32_t width,
		uint32_t height,
		uint32_t mip_levels,
		VkFormat format,
		VkImageTiling tiling,
		VkImageUsageFlags usage,
		VmaAllocationCreateFlags vma_flags,
		VkImage & image,
		void** out_mapped_data)
	{
		VkImageCreateInfo imageInfo{};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.extent.width = width;
		imageInfo.extent.height = height;
		imageInfo.extent.depth = 1;
		imageInfo.mipLevels = mip_levels;
		imageInfo.arrayLayers = 1;
		//
		imageInfo.format = format;
		imageInfo.tiling = tiling;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		imageInfo.usage = usage;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.flags = 0; // Optional

		VmaAllocationCreateInfo vmaAllocCreateInfo{};
		vmaAllocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
		vmaAllocCreateInfo.flags = vma_flags;

		VmaAllocation allocation;
		VmaAllocationInfo vmaAllocInfo{};
		if (VkResult result = vmaCreateImage(vmaAllocator, &imageInfo, &vmaAllocCreateInfo, &image, &allocation, &vmaAllocInfo))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create image! VkResult: {}.", static_cast<int32_t>(result)));
			return result;
		}

		{
			std::unique_lock<std::shared_mutex> lock(ImageCacheMutex);
			(*MapImageAllocation)[reinterpret_cast<std::uint64_t>(image)] = allocation;
		}

		if (out_mapped_data && (vma_flags & VMA_ALLOCATION_CREATE_MAPPED_BIT))
		{
			*out_mapped_data = vmaAllocInfo.pMappedData;
		}

		return VK_SUCCESS;
	}

	void IVulkanBase::UseVmaDestroyImage(VkImage image)
	{
		std::unique_lock<std::shared_mutex> lock(ImageCacheMutex);

		auto iter = MapImageAllocation->find(reinterpret_cast<std::uint64_t>(image));
		if (iter != MapImageAllocation->end())
			vmaDestroyImage(vmaAllocator, image, iter->second);
		MapImageAllocation->erase(reinterpret_cast<std::uint64_t>(image));
	}

	bool IVulkanBase::UseVmaInvalidateAllocationBuffer(VkBuffer buffer)
	{
		std::shared_lock<std::shared_mutex> lock(BufferCacheMutex);

		auto iter = MapBufferAllocation->find(reinterpret_cast<std::uint64_t>(buffer));
		if (iter != MapBufferAllocation->end())
		{
			if (VkResult result = vmaInvalidateAllocation(vmaAllocator, iter->second, 0, VK_WHOLE_SIZE))
			{
				INVENT_LOG_FATAL("[VulkanBase] Failed to invalidate buffer allocation! ");
				return false;
			}
		}
		return true;
	}

	bool IVulkanBase::UseVmaFlushAllocationBuffer(VkBuffer buffer)
	{
		std::shared_lock<std::shared_mutex> lock(BufferCacheMutex);

		auto iter = MapBufferAllocation->find(reinterpret_cast<std::uint64_t>(buffer));
		if (iter != MapBufferAllocation->end())
		{
			if (VkResult result = vmaFlushAllocation(vmaAllocator, iter->second, 0, VK_WHOLE_SIZE))
			{
				INVENT_LOG_FATAL("[VulkanBase] Failed to flush buffer allocation! ");
				return false;
			}
		}
		return true;
	}

	bool IVulkanBase::UseVmaFlushAllocationBuffer(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size)
	{
		std::shared_lock<std::shared_mutex> lock(BufferCacheMutex);

		auto iter = MapBufferAllocation->find(reinterpret_cast<std::uint64_t>(buffer));
		if (iter != MapBufferAllocation->end())
		{
			if (VkResult result = vmaFlushAllocation(vmaAllocator, iter->second, offset, size))
			{
				INVENT_LOG_FATAL("[VulkanBase] Failed to flush buffer allocation! ");
				return false;
			}
		}
		return true;
	}

	bool IVulkanBase::UseVmaFlushAllocationImage(VkImage buffer)
	{
		std::shared_lock<std::shared_mutex> lock(ImageCacheMutex);

		auto iter = MapImageAllocation->find(reinterpret_cast<std::uint64_t>(buffer));
		if (iter != MapImageAllocation->end())
		{
			if (VkResult result = vmaFlushAllocation(vmaAllocator, iter->second, 0, VK_WHOLE_SIZE))
			{
				INVENT_LOG_FATAL("[VulkanBase] Failed to flush image allocation! ");
				return false;
			}
		}
		return true;
	}

	VkImageView IVulkanBase::CreateImageView(VkImage image,
		VkFormat format,
		VkImageAspectFlags aspect_flags,
		VkImageViewType view_type,
		uint32_t mip_levels,
		uint32_t base_array_layer,
		uint32_t layer_count)
	{
		VkImageViewCreateInfo imageViewCreateInfo{};
		imageViewCreateInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		imageViewCreateInfo.image = image;
		imageViewCreateInfo.viewType = view_type;
		imageViewCreateInfo.format = format;
		switch (format)
		{
		case VK_FORMAT_R8_UNORM:
		case VK_FORMAT_R8_SNORM:
		case VK_FORMAT_R8_SRGB: 
		case VK_FORMAT_BC4_UNORM_BLOCK:
		case VK_FORMAT_BC4_SNORM_BLOCK: 
			imageViewCreateInfo.components.r = VK_COMPONENT_SWIZZLE_R;
			imageViewCreateInfo.components.g = VK_COMPONENT_SWIZZLE_R;
			imageViewCreateInfo.components.b = VK_COMPONENT_SWIZZLE_R;
			imageViewCreateInfo.components.a = VK_COMPONENT_SWIZZLE_ONE;
			break;
		case VK_FORMAT_R8G8_UNORM:
		case VK_FORMAT_R8G8_SNORM:
		case VK_FORMAT_R8G8_SRGB:
		case VK_FORMAT_BC5_UNORM_BLOCK:
		case VK_FORMAT_BC5_SNORM_BLOCK:
			imageViewCreateInfo.components.r = VK_COMPONENT_SWIZZLE_R;
			imageViewCreateInfo.components.g = VK_COMPONENT_SWIZZLE_G;
			imageViewCreateInfo.components.b = VK_COMPONENT_SWIZZLE_ONE;
			imageViewCreateInfo.components.a = VK_COMPONENT_SWIZZLE_ONE;
			break;
		default:
			imageViewCreateInfo.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
			imageViewCreateInfo.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
			imageViewCreateInfo.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
			imageViewCreateInfo.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
			break;
		}
		imageViewCreateInfo.subresourceRange.aspectMask = aspect_flags;
		imageViewCreateInfo.subresourceRange.baseMipLevel = 0;
		imageViewCreateInfo.subresourceRange.levelCount = mip_levels;
		imageViewCreateInfo.subresourceRange.baseArrayLayer = base_array_layer;
		imageViewCreateInfo.subresourceRange.layerCount = layer_count;

		VkImageView imageView = nullptr;
		if (VkResult result = vkCreateImageView(_device, &imageViewCreateInfo, nullptr, &imageView))
		{
			return nullptr;
		}

		return imageView;
	}

	void IVulkanBase::DestroyImageView(VkImageView image_view)
	{
		if (image_view != VK_NULL_HANDLE)
		{
			vkDestroyImageView(_device, image_view, nullptr);
		}
	}

	bool IVulkanBase::UseVmaMapMemory(VkBuffer buffer, void*& data)
	{
		std::shared_lock<std::shared_mutex> lock(BufferCacheMutex);

		if (VkResult result = vmaMapMemory(vmaAllocator, (*MapBufferAllocation)[reinterpret_cast<std::uint64_t>(buffer)], &data))
		{
			INVENT_LOG_ERROR("[VulkanBase] use vma map memory error!");
			return false;
		}
		return true;
	}

	void IVulkanBase::UseVmaUnmapMemory(VkBuffer buffer)
	{
		std::shared_lock<std::shared_mutex> lock(BufferCacheMutex);
		vmaUnmapMemory(vmaAllocator, (*MapBufferAllocation)[reinterpret_cast<std::uint64_t>(buffer)]);
	}

	VmaAllocator IVulkanBase::GetVmaAllocator() const
	{
		return vmaAllocator;
	}

	const std::uint32_t IVulkanBase::_use_lastest_api_version()
	{
		if (vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"))
		{
			if (VkResult result = vkEnumerateInstanceVersion(&_api_version))
			{
				INVENT_LOG_ERROR("[VulkanBase] vkEnumerateInstanceVersion error.");
				return UINT32_MAX;
			}
			return _api_version;
		}
		INVENT_LOG_ERROR("[VulkanBase] not found vkEnumerateInstanceVersion .");
		return UINT32_MAX;
	}

	IVulkanBase::QueueFamilyIndices IVulkanBase::_find_queue_families(VkPhysicalDevice device)
	{
		QueueFamilyIndices indices;

		uint32_t queueFamilyCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);
		std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
		vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

		uint32_t i = 0;
		for (const auto& queueFamily : queueFamilies)
		{
			if (queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT)
			{
				indices.GraphicsFamily = i;
				indices.HasGraphicsFamily = true;
			}

			VkBool32 presentSupport = false;
			if (VkResult result = vkGetPhysicalDeviceSurfaceSupportKHR(device, i, _surface, &presentSupport))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] failed to get device surface! VkResult: {}.", static_cast<int32_t>(result)));
			}

			if (presentSupport)
			{
				indices.PresentFamily = i;
				indices.HasPresentFamily = true;
			}

			if (indices.IsComplete()) break;

			i++;
		}

		i = 0;
		for (const auto& queueFamily : queueFamilies)
		{
			if ((queueFamily.queueFlags & VK_QUEUE_TRANSFER_BIT) &&
				!(queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT))
			{
				indices.TransferFamily = i;
				indices.HasTransferFamily = true;
			}

			if (indices.HasTransferFamily) break;

			i++;
		}

		return indices;
	}

	IVulkanBase::SwapChainSupportDetails IVulkanBase::_query_swap_chain_support(VkPhysicalDevice device)
	{
		SwapChainSupportDetails details;
		if (VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, _surface, &details.Capabilities))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get physical device surface capabilities! VkResult: {}.", static_cast<int32_t>(result)));
			return details;
		}

		uint32_t surfaceFormatCount;
		if (VkResult result = vkGetPhysicalDeviceSurfaceFormatsKHR(device, _surface, &surfaceFormatCount, nullptr))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get the count of surface formats! VkResult: {}.", static_cast<int32_t>(result)));
			return details;
		}
		if (surfaceFormatCount)
		{
			details.Formats.resize((size_t)surfaceFormatCount);
			if (VkResult result = vkGetPhysicalDeviceSurfaceFormatsKHR(device, _surface, &surfaceFormatCount, details.Formats.data()))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get surface formats! VkResult: {}.", static_cast<int32_t>(result)));
				details.Formats.clear();
				return details;
			}
		}
		else
		{
			INVENT_LOG_ERROR("[VulkanBase] Failed to find any supported surface format!");
		}

		uint32_t surfacePresentModeCount;
		if (VkResult result = vkGetPhysicalDeviceSurfacePresentModesKHR(device, _surface, &surfacePresentModeCount, nullptr))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get the count of surface present modes! VkResult: {}.", static_cast<int32_t>(result)));
			return details;
		}
		if (surfacePresentModeCount)
		{
			details.PresentModes.resize(surfacePresentModeCount);
			if (VkResult result = vkGetPhysicalDeviceSurfacePresentModesKHR(device, _surface, &surfacePresentModeCount, details.PresentModes.data()))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get surface present modes! VkResult: {}.", static_cast<int32_t>(result)));
				details.PresentModes.clear();
				return details;
			}
		}
		else
		{
			INVENT_LOG_ERROR("[VulkanBase] Failed to find any surface present mode!");
		}

		return details;
	}

	bool IVulkanBase::_check_device_extension_support(VkPhysicalDevice device)
	{
		uint32_t extensionCount;
		if (VkResult result = vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, nullptr))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to get the count of device extension! VkResult: {}.", static_cast<int32_t>(result)));
			return false;
		}
		std::vector<VkExtensionProperties> availableExtensions(extensionCount);
		if (extensionCount > 0)
		{

			if (VkResult result = vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, availableExtensions.data()))
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to enumerate device extension properties! VkResult: {}.", static_cast<int32_t>(result)));
				return false;
			}
		}
		// 1. 將所有可用的擴展名字放入集合（Set）中，方便 O(1) 快速查找
		std::unordered_set<std::string> availableNameSet;
		for (const auto& ext : availableExtensions)
		{
			availableNameSet.insert(ext.extensionName);
		}
		// 2. 建立一個臨時陣列，只保留確定支援的擴展
		std::vector<const char*> validExtensions;
		bool allRequiredSupported = true;

		for (const auto& requiredExt : deviceExtensions)
		{
			if (requiredExt == nullptr) continue;

			if (availableNameSet.count(requiredExt) > 0)
			{
				validExtensions.push_back(requiredExt);
			}
			else
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] Required extension NOT supported: {}.", requiredExt));
				allRequiredSupported = false;
			}
		}

		deviceExtensions = validExtensions;

		INVENT_LOG_INFO(std::format("Check deviceExtensions done, Num : {}  :", deviceExtensions.size()));
		for (auto& name : deviceExtensions)
		{
			INVENT_LOG_INFO(std::format("\t {}.", name));
		}
		return allRequiredSupported;
	}

	void IVulkanBase::_get_all_properties()
	{
		_descriptor_indexing_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES;
		VkPhysicalDeviceProperties2 deviceProps2{};
		deviceProps2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		deviceProps2.pNext = &_descriptor_indexing_properties;
		vkGetPhysicalDeviceProperties2(_physical_device, &deviceProps2);
		vkGetPhysicalDeviceMemoryProperties(_physical_device, &_physical_device_memory_properties);

		// 计算显存
		for (uint32_t i = 0; i < _physical_device_memory_properties.memoryHeapCount; ++i)
		{
			if (_physical_device_memory_properties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
				IVulkan::TotalVRAM += _physical_device_memory_properties.memoryHeaps[i].size;
		}
		INVENT_LOG_INFO(std::format("[VulkanBase] TotalVRAM: {} GB.", static_cast<double>(IVulkan::TotalVRAM) / (1024 * 1024 * 1024)));
		IVulkan::MaxBufferSize = static_cast<VkDeviceSize>(IVulkan::TotalVRAM * 0.7);
		INVENT_LOG_INFO(std::format("[VulkanBase] MaxBufferSize: {} MB.", static_cast<uint64_t>(IVulkan::MaxBufferSize / (1024 * 1024))));
		// 计算缓冲区限制
		IVulkan::MaxUBORange = _physical_device_properties.limits.maxUniformBufferRange;
		INVENT_LOG_INFO(std::format("[VulkanBase] MaxUBORange: {} B.", static_cast<uint64_t>(IVulkan::MaxUBORange)));
		IVulkan::MaxSSBORange = _physical_device_properties.limits.maxStorageBufferRange;
		INVENT_LOG_INFO(std::format("[VulkanBase] MaxSSBORange: {} MB.", static_cast<uint64_t>(IVulkan::MaxSSBORange / (1024 * 1024))));
	}

	VkSurfaceFormatKHR IVulkanBase::_choose_swap_surface_format(const std::vector<VkSurfaceFormatKHR>& available_formats)
	{
		for (const auto& availableFormat : available_formats)
		{
			if ((availableFormat.format == VK_FORMAT_B8G8R8A8_SRGB) && (availableFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR))
			{
				return availableFormat;
			}
		}
		return available_formats[0];
	}

	VkPresentModeKHR IVulkanBase::_choose_swap_presenta_mode(const std::vector<VkPresentModeKHR>& available_present_modes, VkPresentModeKHR mode)
	{
		for (const auto& availablePresentMode : available_present_modes)
		{
			if (availablePresentMode == mode)
			{
				return availablePresentMode;
			}
		}
		return VK_PRESENT_MODE_FIFO_KHR;
	}

	VkExtent2D IVulkanBase::_choose_swap_extent(const VkSurfaceCapabilitiesKHR& capabilities)
	{
		if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max() &&
			capabilities.currentExtent.width != 0 && capabilities.currentExtent.height != 0)
		{
			return capabilities.currentExtent;
		}

		auto& engine = IEngine::Instatnce();
		VkExtent2D actualExtent = { engine.GetWindowWidth() , engine.GetWindowHeight() };
		if (actualExtent.width == 0 || actualExtent.height == 0)
			actualExtent = { 1, 1 };
		actualExtent.width = std::clamp(actualExtent.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
		actualExtent.height = std::clamp(actualExtent.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
		return actualExtent;

	}

	VkFormat IVulkanBase::_find_supported_format(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features)
	{
		for (VkFormat format : candidates)
		{
			VkFormatProperties props;
			vkGetPhysicalDeviceFormatProperties(_physical_device, format, &props);

			if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features)
			{
				return format;
			}
			else if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features)
			{
				return format;
			}
		}

		return VK_FORMAT_UNDEFINED;
	}

	VkDescriptorSetLayout IVulkanBase::_create_descriptor_set_layout(std::vector<VkDescriptorSetLayoutBinding>& bindings, bool is_bindless_set)
	{
		if (bindings.empty()) return VK_NULL_HANDLE;

		std::vector<VkDescriptorBindingFlags> bindingFlags(bindings.size());
		for (uint32_t i = 0; i < (uint32_t)bindings.size(); ++i)
		{
			if (is_bindless_set)
			{
				bindingFlags[i] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
					VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
				if (i == bindings.size() - 1)
				{
					bindingFlags[i] |= VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT; // 在最后一个binding, shader-slang 中可不写死数量
				}
			}
			else
			{
				bindingFlags[i] = 0;
			}
		}

		VkDescriptorSetLayoutBindingFlagsCreateInfo layoutBindingFlagsInfo{};
		layoutBindingFlagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
		layoutBindingFlagsInfo.bindingCount = static_cast<uint32_t>(bindingFlags.size());
		layoutBindingFlagsInfo.pBindingFlags = bindingFlags.data();

		VkDescriptorSetLayoutCreateInfo layoutInfo{};
		layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
		layoutInfo.pBindings = bindings.data();
		layoutInfo.pNext = &layoutBindingFlagsInfo;
		if (is_bindless_set)
		{
			layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
		}

		VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
		if (VkResult result = vkCreateDescriptorSetLayout(_device, &layoutInfo, nullptr, &descriptorSetLayout))
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] Failed to create descriptor set layout! VkResult: {}.", static_cast<int32_t>(result)));
			return VK_NULL_HANDLE;
		}

		return descriptorSetLayout;
	}

	bool IVulkanBase::_cleanup_swap_chain()
	{
		if (_depth_image_view != VK_NULL_HANDLE)
		{
			vkDestroyImageView(_device, _depth_image_view, nullptr);
			_depth_image_view = VK_NULL_HANDLE;
		}
		if (_depth_image != VK_NULL_HANDLE)
		{
			UseVmaDestroyImage(_depth_image);
			_depth_image = VK_NULL_HANDLE;
		}

		for (auto& imageView : _swap_chain_image_views)
		{
			vkDestroyImageView(_device, imageView, nullptr);
			imageView = VK_NULL_HANDLE;
		}
		if (_swap_chain != VK_NULL_HANDLE)
		{
			_old_swap_chain = _swap_chain;
			_swap_chain = VK_NULL_HANDLE;
		}
		
		return true;
	}

#ifdef VULKAN_VALITADION_LAYER
	bool IVulkanBase::_check_validation_layers()
	{
		uint32_t layerCount;
		if (VkResult result = vkEnumerateInstanceLayerProperties(&layerCount, nullptr))
		{
			INVENT_LOG_ERROR("[ VulkanBase ] Failed to get the count of instance layers!");
			return false;
		}
		if (layerCount)
		{
			std::vector<VkLayerProperties> availableLayers(layerCount);
			if (VkResult result = vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data()))
			{
				INVENT_LOG_ERROR("[ VulkanBase ] Failed to enumerate instance layer properties!");
				return false;
			}
			bool found = false;
			for (auto& i : validationLayers)
			{
				for (auto& j : availableLayers)
					if (!strcmp(i, j.layerName))
					{
						found = true;
						break;
					}
				if (!found)
					i = nullptr;
			}
		}
		else
		{
			validationLayers.clear();
		}
		INVENT_LOG_INFO(std::format("[VulkanBase] Check instanceLayers done, Num : {}  :", validationLayers.size()));
		for (auto& name : validationLayers)
		{
			INVENT_LOG_INFO(std::format("\t {}.", name));
		}
		return true;
	}

	bool IVulkanBase::_setup_debug_messenger()
	{
		VkDebugUtilsMessengerCreateInfoEXT debugMsgInfo{};
		debugMsgInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		debugMsgInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		debugMsgInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		debugMsgInfo.pfnUserCallback = debugCallback;
		debugMsgInfo.pUserData = nullptr; // 自定义指针，直接传递到回调函数

		PFN_vkCreateDebugUtilsMessengerEXT vkCreateDebugUtilsMessenger =
			reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(_instance, "vkCreateDebugUtilsMessengerEXT"));
		if (vkCreateDebugUtilsMessenger)
		{
			if (vkCreateDebugUtilsMessenger(_instance, &debugMsgInfo, nullptr, &_debug_messenger) != VK_SUCCESS)
			{
				INVENT_LOG_ERROR(std::format("[VulkanBase] failed to set up debug messenger!"));
				return false;
			}
		}
		else
		{
			INVENT_LOG_ERROR(std::format("[VulkanBase] not found vkCreateDebugUtilsMessengerEXT"));
			return false;
		}
		return true;
	}
#endif // !VULKAN_VALITADION_LAYER

}