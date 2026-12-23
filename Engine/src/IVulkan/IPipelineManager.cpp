#include "IVulkan/IPipelineManager.h"

#include "IVulkan/IVulkanRenderer.h"
#include "Memory/Memory.h"
#include "IMemPool/IMemPool.h"
#include "IEngineTools.h"
#include "ILog.h"

namespace INVENT
{
	VulkanPipelineObject::~VulkanPipelineObject()
	{
		IVulkanRenderer::DestroyPipeline(Pipeline);
	}

	IPipelineManager& IPipelineManager::Instance()
	{
		static IPipelineManager m;
		return m;
	}

	bool IPipelineManager::Init()
	{
		if (!EngineAllocator::IsReady())
		{
			INVENT_LOG_ERROR("[IPipelineManager] EngineAllocator init must before this class!");
			return false;
		}

		return true;
	}

	void IPipelineManager::Clear()
	{
		_flows.clear();
		_flow_free_handles.clear();
		_pipelines.clear();
		_pipeline_free_handles.clear();
		_pipeline_or_flow_update_buffer.clear();
	}

	PipelineHandle IPipelineManager::AddPipeline(VkPipeline pipeline)
	{
		std::lock_guard<std::mutex> lock(_buffer_mutex);

		PipelineHandle h{};
		if (!_pipeline_free_handles.empty())
		{
			h = _pipeline_free_handles.back();
			_pipeline_free_handles.pop_back();
			
		}
		else
		{
			h.Handle = static_cast<std::uint32_t>(_pipelines.size());
			_pipelines.resize((size_t)h.Handle + 1);
		}

		funcPipelinePackage* ptr = ::new(EngineAllocator::Allocate(sizeof(funcPipelinePackage))) funcPipelinePackage{};
		ptr->h = h;
		ptr->manager = this;
		ptr->Pipeline = pipeline;

		_pipeline_or_flow_update_buffer.emplace_back([ptr]() {
			auto& pair = ptr->manager->_pipelines[ptr->h.Handle];
			pair.first = ptr->h.Version;
			pair.second = std::make_unique<VulkanPipelineObject>(ptr->Pipeline);

			ptr->~funcPipelinePackage();
			EngineAllocator::Deallocate(ptr);
			});

		return h;
	}


	void IPipelineManager::UpdatePipeline(PipelineHandle handle, VkPipeline pipeline)
	{
		if (!handle.IsValid()) return;

		funcPipelinePackage* ptr = ::new(EngineAllocator::Allocate(sizeof(funcPipelinePackage))) funcPipelinePackage{};
		ptr->h = handle;
		ptr->manager = this;
		ptr->Pipeline = pipeline;

		std::lock_guard<std::mutex> lock(_buffer_mutex);

		_pipeline_or_flow_update_buffer.emplace_back([ptr]() {
			auto& pair = ptr->manager->_pipelines[ptr->h.Handle];
			pair.first = ptr->h.Version;
			pair.second = std::make_unique<VulkanPipelineObject>(ptr->Pipeline);

			ptr->~funcPipelinePackage();
			EngineAllocator::Deallocate(ptr);
			});
	}

	void IPipelineManager::DestroyPipline(PipelineHandle handle)
	{
		if (!handle.IsValid()) return;

		funcPipelinePackage* ptr = ::new(EngineAllocator::Allocate(sizeof(funcPipelinePackage))) funcPipelinePackage{};
		ptr->h = handle;
		ptr->manager = this;

		std::lock_guard<std::mutex> lock(_buffer_mutex);

		_pipeline_or_flow_update_buffer.emplace_back([ptr]() {
			auto& pair = ptr->manager->_pipelines[ptr->h.Handle];
			pair.first = ptr->h.Version++;
			pair.second.reset();

			ptr->manager->_pipeline_free_handles.push_back(ptr->h);

			ptr->~funcPipelinePackage();
			EngineAllocator::Deallocate(ptr);
			});
	}

	bool IPipelineManager::IsPipelineHandleValid(PipelineHandle handle)
	{
		if (!handle.IsValid())
			return false;

		auto& pair = _pipelines[handle.Handle];
		if (pair.first != handle.Version) return false;

		if (!pair.second->IsValid()) return false;

		return true;
	}

	PipelineFlowHandle IPipelineManager::CreateFlow(const std::string& name)
	{
		PipelineFlowHandle h = PIPELINE_MANAGER_HANDLE_INVALID;
		std::lock_guard<std::mutex> lock(_buffer_mutex);

		if (!_flow_free_handles.empty())
		{
			h = _flow_free_handles.back();
			_pipeline_free_handles.pop_back();

		}
		else
		{
			h = static_cast<PipelineFlowHandle>(_flows.size());
			_flows.resize((size_t)h+ 1);
		}

		_flows[h].name = name;

		return h;
	}

	void IPipelineManager::UpdateFlowBasePipeline(PipelineFlowHandle f_handle, PipelineType type, PipelineHandle p_handle)
	{
		if (f_handle == PIPELINE_MANAGER_HANDLE_INVALID) return;
		if (static_cast<std::uint32_t>(type) > static_cast<std::uint32_t>(PipelineType::PipelineTypeCount)) return;
		std::lock_guard<std::mutex> lock(_buffer_mutex);

		funcFlowPackage1* ptr = ::new(EngineAllocator::Allocate(sizeof(funcFlowPackage1))) funcFlowPackage1{};
		ptr->h = f_handle;
		ptr->manager = this;
		ptr->p_handle = p_handle;
		ptr->type = type;

		_pipeline_or_flow_update_buffer.emplace_back([ptr]() {
			auto& flow = ptr->manager->_flows[ptr->h];
			flow.BasePipelines[static_cast<size_t>(ptr->type)] = ptr->p_handle;

			ptr->~funcFlowPackage1();
			EngineAllocator::Deallocate(ptr);
			});
	}

	void IPipelineManager::UpdateFlowPostProcesses(PipelineFlowHandle f_handle, const std::vector<PipelineHandle>& p_handles)
	{
		if (f_handle == PIPELINE_MANAGER_HANDLE_INVALID) return;
		std::lock_guard<std::mutex> lock(_buffer_mutex);

		funcFlowPackage2* ptr = ::new(EngineAllocator::Allocate(sizeof(funcFlowPackage2))) funcFlowPackage2{};
		ptr->h = f_handle;
		ptr->manager = this;
		ptr->p_handles = p_handles;

		_pipeline_or_flow_update_buffer.emplace_back([ptr]() {
			auto& flow = ptr->manager->_flows[ptr->h];
			flow.PostProcesses = std::move(ptr->p_handles);

			ptr->~funcFlowPackage2();
			EngineAllocator::Deallocate(ptr);
			});
	}

	void IPipelineManager::DestroyFlow(PipelineFlowHandle handle)
	{
		if (handle == PIPELINE_MANAGER_HANDLE_INVALID) return;

		std::lock_guard<std::mutex> lock(_buffer_mutex);

		_pipeline_or_flow_update_buffer.emplace_back([this, handle]() {
			_flows[handle] = {};
			_flow_free_handles.push_back(handle);
			});
	}

	void IPipelineManager::Flush()
	{
		std::vector<std::function<void()>> updates;
		{
			std::lock_guard<std::mutex> lock(_buffer_mutex);
			if (_pipeline_or_flow_update_buffer.empty())
				return;

			updates.swap(_pipeline_or_flow_update_buffer);
		}

		for (auto& func : updates)
		{
			if (func)
			{
				func();
			}
		}
	}

	bool RenderPipelineFlow::IsPipelineOk(PipelineType pipeline, const PipelineType* pre, std::uint32_t pre_count) const
	{
		if (static_cast<std::uint32_t>(pipeline) >= static_cast<std::uint32_t>(PipelineType::PipelineTypeCount))
			return false;

		auto& Manager = IPipelineManager::Instance();

		if (!Manager.IsPipelineHandleValid(BasePipelines[static_cast<std::uint32_t>(pipeline)]))
			return false;

		if (pre == nullptr || pre_count == 0) return true;

		for (std::uint32_t i = 0; i < pre_count; ++i)
		{
			if (static_cast<std::uint32_t>(pre[i]) >= static_cast<std::uint32_t>(PipelineType::PipelineTypeCount))
				return false;

			if (!Manager.IsPipelineHandleValid(BasePipelines[static_cast<std::uint32_t>(pre[i])])) return false;
		}
		return true;
	}

}
