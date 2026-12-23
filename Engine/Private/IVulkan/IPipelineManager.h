#pragma once

#include <vulkan/vulkan.h>

#include <string>
#include <memory>
#include <cstdint>
#include <cstddef>
#include <array>
#include <vector>
#include <mutex>
#include <functional>

namespace INVENT
{
	class VulkanPipelineObject 
	{
	public:
		VkPipeline       Pipeline{ VK_NULL_HANDLE };

		VulkanPipelineObject(VkPipeline pipe)
			: Pipeline(pipe)
		{}

		VulkanPipelineObject(const VulkanPipelineObject&) = delete;
		VulkanPipelineObject& operator=(const VulkanPipelineObject&) = delete;

		~VulkanPipelineObject();

		bool IsValid() const { return Pipeline != VK_NULL_HANDLE; }
	};
	using PipelinePtr = std::unique_ptr<VulkanPipelineObject>;


	inline constexpr std::uint32_t PIPELINE_MANAGER_HANDLE_INVALID = UINT32_MAX;
	using PipelineFlowHandle = std::uint32_t;
	struct PipelineHandle
	{
		std::uint32_t Handle{ PIPELINE_MANAGER_HANDLE_INVALID };
		std::uint32_t Version{ 0 };

		bool IsValid() const
		{
			return Handle != PIPELINE_MANAGER_HANDLE_INVALID;
		}
	};
	
	// 流程队列中的单个元素：一组按分工排列的管线,可共享同一个 PipelinePtr
	enum class PipelineType : std::uint32_t
	{
		CullCompute = 0,		// 视锥剔除 CS
		ReturnObjectIDComoute,	// 鼠标反馈 CS
		OpaqueGeometry,			// 通用不透明
		TerrainGeometry,		// 地形（高度图
		MaskedGeometry,			// 镂空植被
		WaterGeometry,			// 水面
		TransparentGeometry,	// 半透明

		PipelineTypeCount,

		PostProcess				// 后处理（流程队列中用 PostProcesses 向量存放多个）
	};
	struct RenderPipelineFlow
	{
		std::string name;

		std::array<PipelineHandle, static_cast<size_t>(PipelineType::PipelineTypeCount)> BasePipelines{};
		std::vector<PipelineHandle> PostProcesses;  // 后处理链

		RenderPipelineFlow()
		{
			BasePipelines.fill({ PIPELINE_MANAGER_HANDLE_INVALID,0 });
			PostProcesses.reserve(2);
		}

		bool IsPipelineOk(PipelineType pipeline, const PipelineType* pre, std::uint32_t pre_count) const;
	};

	class IPipelineManager
	{
		friend class IVulkanRenderer;

		struct funcPipelinePackage
		{
			PipelineHandle h{};
			IPipelineManager* manager = nullptr;
			VkPipeline Pipeline = VK_NULL_HANDLE;

			~funcPipelinePackage() = default;
		};
		struct funcFlowPackage1
		{
			PipelineFlowHandle h{ PIPELINE_MANAGER_HANDLE_INVALID };
			IPipelineManager* manager = nullptr;
			PipelineType type;
			PipelineHandle p_handle;

			~funcFlowPackage1() = default;
		};
		struct funcFlowPackage2
		{
			PipelineFlowHandle h{ PIPELINE_MANAGER_HANDLE_INVALID };
			IPipelineManager* manager = nullptr;
			std::vector<PipelineHandle> p_handles;

			~funcFlowPackage2() = default;
		};

		IPipelineManager() = default;
	public:

		static IPipelineManager& Instance();

		bool Init();
		void Clear();

		PipelineHandle AddPipeline(VkPipeline pipeline);
		void UpdatePipeline(PipelineHandle handle, VkPipeline pipeline);
		void DestroyPipline(PipelineHandle handle);

		bool IsPipelineHandleValid(PipelineHandle handle);

		PipelineFlowHandle CreateFlow(const std::string& name);
		void UpdateFlowBasePipeline(PipelineFlowHandle f_handle, PipelineType type, PipelineHandle p_handle);
		void UpdateFlowPostProcesses(PipelineFlowHandle f_handle, const std::vector<PipelineHandle>& p_handles);

		void DestroyFlow(PipelineFlowHandle handle);

		void Flush();
	private:
		std::vector<std::pair<std::uint32_t, PipelinePtr>>& _get_pipelines() { return _pipelines; }
		const std::vector<RenderPipelineFlow>& _get_flows() { return _flows; }
	private:
		std::vector<RenderPipelineFlow> _flows;
		std::vector<PipelineFlowHandle> _flow_free_handles;

		std::vector<std::pair<std::uint32_t, PipelinePtr>> _pipelines;
		std::vector<PipelineHandle> _pipeline_free_handles;

		std::vector<std::function<void()>> _pipeline_or_flow_update_buffer;
		std::mutex _buffer_mutex;
	};

}
