#include "IVulkan/IVulkanInstanceBuffer.h"

#include "IMemPool/IMemPool.h"
#include "IEngineTools.h"
#include "IVulkan/VulkanBase.h"
#include "IVulkan/VulkanConfig.h"
#include "ILog.h"

#include <cmath>
#include <numeric>
#include <new>

namespace INVENT
{
	static IMemPoolAllocatorOnlyFixedBlock<IVulkan::Batch> Allocator;

	static auto& GetAllocator()
	{
		static auto allocator = IMemPoolAllocatorOnlyFixedBlock<IVulkan::Batch>{ IEngineTools::Instance().GetMemPoolPool() };
		return allocator;
	}

	IVulkan::Batch* InstanceBOTools::BAllocate(size_t n)
	{
		return GetAllocator().allocate(n);
	}

	void InstanceBOTools::BDeallocate(IVulkan::Batch* ptr, size_t n)
	{
		GetAllocator().deallocate(ptr, n);
	}


}
