#pragma once

#include "IBitArray.h"
#include "ILog.h"
#include "VulkanConfig.h"
#include "VulkanBase.h"

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstddef>
#include <vector>
#include <shared_mutex>
#include <concepts>
#include <atomic>

namespace IVulkan
{
	struct Batch
	{
		std::shared_mutex _rw_mutex;
		INVENT::IBitVectorSafe _valids{};
		std::uint32_t Offset{ 0 };
		std::uint32_t Count{ 0 };
		std::uint32_t UsedHighWaterMark{ 0 };
	};

	enum InstanceOptionFlag : std::uint16_t {
		NoUse = 0,
		UseUV = 1 << 0,
		ShowInstance = 1 << 1,
		AllMarerialTexIsDeffuse = 1 << 2,
		Use32BitIndex = 1 << 3
	};
	struct alignas(16) InstanceData
	{
		glm::mat4 Model{ 1.0f };				// 已乘入 Center 偏移
		VkDeviceAddress VertexAddress{ 0 };		// 顶点起始指针
		VkDeviceAddress MaterialAddress{ 0 };	// 材质起始指针
		VkDeviceAddress IndexAddress{ 0 };		// 顶点索引起始指针
		VkDeviceAddress BoneBufferAddress{ 0 };	// 骨骼起始指针
		glm::vec4 UV{ 0.0f,0.0f,1.0f,1.0f };
		glm::vec4 Color{ 1.0f };
		glm::vec4 AABBExtent{ 1.0f };			// [xyz] 為半邊長，[w] 可預留給包圍球半徑
		std::uint32_t IndexCount{ 0 };
		std::uint32_t BoneCount{ 0 };
		std::uint32_t ObjectID{ 0 };			// 为0时视为无效，计算着色器使用
		std::uint16_t InstanceOptionFlags = InstanceOptionFlag::NoUse;
		std::uint16_t LevelID{ 0xFFFF };
	};
	static_assert(alignof(InstanceData) == 16);
	static_assert(sizeof(InstanceData) == 160);
	static_assert(offsetof(InstanceData, Model) == 0);
	static_assert(offsetof(InstanceData, VertexAddress) == 64);
	static_assert(offsetof(InstanceData, UV) == 96);
	static_assert(offsetof(InstanceData, Color) == 112);
	static_assert(offsetof(InstanceData, AABBExtent) == 128);
	static_assert(offsetof(InstanceData, IndexCount) == 144);
	static_assert(offsetof(InstanceData, InstanceOptionFlags) == 156);
	static_assert(offsetof(InstanceData, LevelID) == 158);

}

namespace INVENT
{
	namespace InstanceBOTools
	{
		IVulkan::Batch* BAllocate(size_t n);
		void BDeallocate(IVulkan::Batch* ptr, size_t n);
	}

	template<typename Ty_Data, typename Derived>
	class InstanceBufferBase 
	{
		struct alignas(8) DirtyRange {
			uint32_t startIndex = UINT32_MAX;
			uint32_t endIndex = 0;

			bool isDirty() const { return startIndex < endIndex; }
		};
		static_assert(std::atomic<DirtyRange>::is_always_lock_free, "Must be lock-free!");

	public:
		using BatchHandle = std::uint32_t;
		constexpr static std::uint32_t IIBHANDLE_INVALID = UINT32_MAX;
		constexpr static std::uint32_t DefBatchHandle = 0u;
		struct Handle
		{
			BatchHandle batchIndex{ IIBHANDLE_INVALID };
			IHandle ihandle{};
			bool IsValid() const noexcept { return batchIndex != IIBHANDLE_INVALID && ihandle.IsValid(); }
			uint32_t GetInstanceIndex() const noexcept { return static_cast<uint32_t>(ihandle.GetRealIndex()); }
		};

		static Derived& Instance()
			requires std::derived_from<Derived, InstanceBufferBase<Ty_Data, Derived>>
		{
			static Derived d;
			return d;
		}

	public:
		/// <param name="other_batches_num">
		/// 默认批次的实体数量
		/// batch_index = 0 代表預設批次然后顺延
		/// </param>
		/// <returns></returns>
		bool Init(std::uint32_t default_batch_num = 1024u * 512u, std::uint32_t max_instance_num = IVulkan::EXPECTED_INSTANCE_SIZE)
		{
			if (_is_valid) return false;

			// calculate buffer size
			std::uint32_t maxInstanceNum = static_cast<uint32_t>(uint64_t{ IVulkan::MaxSSBORange } / sizeof(Ty_Data));
			_current_instance_num = std::min(max_instance_num, maxInstanceNum);
			INVENT_LOG_INFO(std::format("[InstanceBuffer] Max instance num: {}.", _current_instance_num));

			if (default_batch_num > _current_instance_num)
			{
				INVENT_LOG_ERROR("[InstanceBuffer] default batch too big.");
				return false;
			}

			// init vkbuffer
			if (VkResult res = IVulkanBase::Base().UseVmaCreateBuffer(static_cast<VkDeviceSize>(_current_instance_num) * sizeof(Ty_Data),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
				VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
				_ssbo,
				&_mapped_data))
			{
				throw std::runtime_error("failed to create instance buffer!");
			}

			VkBufferDeviceAddressInfo addressInfo{};
			addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
			addressInfo.buffer = _ssbo;

			_address = vkGetBufferDeviceAddress(IVulkanBase::Base().GetDevice(), &addressInfo);

			// default
			IVulkan::Batch* defPtr = InstanceBOTools::BAllocate(1);
			if (defPtr == nullptr)
			{
				INVENT_LOG_ERROR("[InstanceBuffer] Allocator allocate error!");
				return false;
			}
			auto defaultBatch = ::new (defPtr) IVulkan::Batch();
			defaultBatch->Offset = 0u;
			defaultBatch->Count = default_batch_num;
			defaultBatch->_valids.ResizeBitCount(default_batch_num);
			_batches.push_back(defaultBatch);

			_offset = default_batch_num;
			_no_team_instance_num = _current_instance_num - default_batch_num;

			_is_valid = true;
			return true;
		}
		void Destroy()
		{
			for (auto batch : _batches)
			{
				if (batch)
				{
					InstanceBOTools::BDeallocate(batch, 1);
				}
			}
			_batches.clear();
			if (_ssbo != VK_NULL_HANDLE)
			{
				IVulkanBase::Base().UseVmaDestroyBuffer(_ssbo);
				_ssbo = VK_NULL_HANDLE;
			}
			_mapped_data = nullptr;
			_current_instance_num = 0;
			_is_valid = false;
		}

		// 返回此批次 id: betch_index, 失败返回 IIBHANDLE_INVALID
		BatchHandle AddBatch(std::uint32_t instance_num)
		{
			if (_batches.size() + 1 >= static_cast<size_t>(IVulkan::MAX_INSTANCE_BATCH_COUNT))
			{
				INVENT_LOG_ERROR(std::format("[InstanceBuffer] batch count(includes default) greater than MAX_INSTANCE_BATCH_COUNT: {}.", IVulkan::MAX_INSTANCE_BATCH_COUNT));
				INVENT_LOG_WARNING("[InstanceBuffer] if you want to increase IVulkan::MAX_INSTANCE_BATCH_COUNT,"
					"you must to change shader file drawCount count and IVulkanRanderer::_draw_count_and_indirect_buffer size.");
				return IIBHANDLE_INVALID;
			}
			if (instance_num > _no_team_instance_num)
			{
				INVENT_LOG_ERROR(std::format("[InstanceBuffer] New batch needed instance num > no team instance num. need cout: {}. no team count: {}.",
					instance_num, _no_team_instance_num));
				return IIBHANDLE_INVALID;
			}

			auto ptr = InstanceBOTools::BAllocate(1);
			if (ptr == nullptr)
			{
				INVENT_LOG_ERROR("[InstanceBuffer] Allocator allocate error!");
				return false;
			}
			IVulkan::Batch* batch = ::new (ptr) IVulkan::Batch();
			batch->Count = instance_num;
			batch->_valids.ResizeBitCount(instance_num);
			batch->Offset = _offset;
			_batches.push_back(batch);

			_offset += instance_num;
			_no_team_instance_num -= instance_num;

			return static_cast<BatchHandle>(_batches.size());
		}
		// 返回还未分配的实例数量，即可分配的实例数量
		std::uint32_t GetNoTeamNum() { return _no_team_instance_num; }
		// 所有已注册批次数量（包括初始化时的初始批次）
		std::uint32_t GetBatchesCount() { return static_cast<std::uint32_t>(_batches.size()); }

		/// <returns> 失败会返回 UINT32_MAX </returns>
		uint32_t GetOffset(size_t batch_index)
		{
			if (batch_index >= _batches.size()) return UINT32_MAX;
			auto batch = _batches[batch_index];
			std::shared_lock<std::shared_mutex> lock(batch->_rw_mutex);

			return batch->Offset;
		}
		/// <returns> 失败会返回 UINT32_MAX </returns>
		uint32_t GetUsedHighWaterMark(size_t batch_index)
		{
			if (batch_index >= _batches.size()) return UINT32_MAX;
			auto batch = _batches[batch_index];
			std::shared_lock<std::shared_mutex> lock(batch->_rw_mutex);

			return batch->UsedHighWaterMark;
		}

		Handle AddInstanceData(const Ty_Data& data, BatchHandle batch_index = 0)
		{
			if (batch_index >= _batches.size()) return Handle{};
			auto batch = _batches[batch_index];

			std::unique_lock<std::shared_mutex> lock(batch->_rw_mutex);
			IHandle ihandle = batch->_valids.FindFirstZero();
			if (!ihandle.IsValid())
			{
				INVENT_LOG_ERROR(std::format("[InstanceBuffer] NO.{} batch allocate instance error, because batch memory is full!", batch_index));
				return Handle{};
			}
			batch->_valids.SetValue<true>(ihandle);
			auto localIndex = static_cast<uint32_t>(ihandle.GetRealIndex());
			if (localIndex >= batch->UsedHighWaterMark)
			{
				batch->UsedHighWaterMark = localIndex + 1;
			}
			// write
			auto gIndex = batch->Offset + localIndex;
			if (_mapped_data)
			{
				auto dstPtr = reinterpret_cast<Ty_Data*>(_mapped_data) + gIndex;
				memcpy(dstPtr, &data, sizeof(Ty_Data));
			}
			markDirty(gIndex);

			Handle handle = { batch_index, ihandle };
			return handle;
		}
		void UpdateInstanceData(const Ty_Data& data, Handle handle)
		{
			if (!handle.IsValid()) return;
			if (handle.batchIndex >= _batches.size())return;
			auto batch = _batches[handle.batchIndex];

			std::shared_lock<std::shared_mutex> lock(batch->_rw_mutex);
			if (!batch->_valids.Get(handle.ihandle)) return;
			uint32_t gIndex = batch->Offset + handle.GetInstanceIndex();
			if (_mapped_data)
			{
				auto dstPtr = reinterpret_cast<Ty_Data*>(_mapped_data) + gIndex;
				memcpy(dstPtr, &data, sizeof(Ty_Data));
			}
			markDirty(gIndex);
		}
		void FreeInstanceData(Handle handle)
		{
			if (!handle.IsValid()) return;
			if (handle.batchIndex >= _batches.size())return;
			auto batch = _batches[handle.batchIndex];

			std::unique_lock<std::shared_mutex> lock(batch->_rw_mutex);
			if (!batch->_valids.Get(handle.ihandle)) return;
			uint32_t gIndex = batch->Offset + handle.GetInstanceIndex();
			if (_mapped_data)
			{
				reinterpret_cast<Ty_Data*>(_mapped_data)[gIndex].ObjectID = 0;
			}
			batch->_valids.SetValue<false>(handle.ihandle);
			markDirty(gIndex);
		}

		void FlushBuffer()
		{
			DirtyRange range = _dirty_range.exchange(DirtyRange{}, std::memory_order_acquire);
			if (range.isDirty())
			{
				VkDeviceSize offset = static_cast<VkDeviceSize>(range.startIndex) * sizeof(Ty_Data);
				VkDeviceSize size = static_cast<VkDeviceSize>(range.endIndex - range.startIndex) * sizeof(Ty_Data);
				if (!IVulkanBase::Base().UseVmaFlushAllocationBuffer(_ssbo, offset, size))
				{
					throw std::runtime_error("failed to flush instance buffer!");
				}
			}
			
		}

		VkBuffer GetBuffer() { return _ssbo; }
		VkDeviceAddress GetDeviceAddress() { return _address; }

	protected:
		void markDirty(uint32_t gIndex)
		{
			DirtyRange expected = _dirty_range.load(std::memory_order_relaxed);
			DirtyRange desired{};
			do
			{
				desired.startIndex = std::min(expected.startIndex, gIndex);
				desired.endIndex = std::max(expected.endIndex, gIndex + 1);
			} while (!_dirty_range.compare_exchange_weak(
				expected, desired,
				std::memory_order_acq_rel, // 成功：確保資料寫入已完成
				std::memory_order_relaxed  // 失敗：重新讀取即可
			));
		}

	protected:
		VkBuffer _ssbo = VK_NULL_HANDLE;
		VkDeviceAddress _address{ 0 };
		std::vector<IVulkan::Batch*> _batches; // 保存所有批次的偏移
		void* _mapped_data = nullptr;
		uint32_t _current_instance_num{ 0 };
		uint32_t _offset{ 0 };
		uint32_t _no_team_instance_num{ 0 };

		// flush data
		std::atomic<DirtyRange> _dirty_range{};

		bool _is_valid{ false };

	};


	class InstanceBuffer : public InstanceBufferBase<IVulkan::InstanceData, InstanceBuffer>
	{
		friend class InstanceBufferBase<IVulkan::InstanceData, InstanceBuffer>;
		InstanceBuffer() = default;
	public:

	};
}
