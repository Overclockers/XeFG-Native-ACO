#pragma once
#include "NativeAco.h"
#include "NativeAcoImageIds.h"

#include <cstring>
#include <mutex>

namespace NativeAco
{
	// Both passes write 8192 bytes to a private raw UAV and must preserve the guard.
	// The matrix pass also checks the root spill offsets and XYZ group arguments.
	inline bool TestDispatch(ID3D12Device* device, Pipeline& pipe, bool matrix = false)
	{
		constexpr UINT cleared = 512 * 16, size = cleared + 256;
		const D3D12_COMMAND_QUEUE_DESC queueDesc{ D3D12_COMMAND_LIST_TYPE_COMPUTE };
		const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
			D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
		ComPtr<ID3D12CommandQueue> queue;
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
		ComPtr<ID3D12Fence> fence;
		ComPtr<ID3D12DescriptorHeap> heap;
		ComPtr<ID3D12Resource> upload, scratch, readback;
		auto buffer = [device](D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& resource) {
			const D3D12_HEAP_PROPERTIES props{ type };
			const D3D12_RESOURCE_DESC desc{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN,
				{ 1, 0 }, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, type == D3D12_HEAP_TYPE_DEFAULT ?
					D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE };
			return device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
				IID_PPV_ARGS(&resource));
		};
		if (FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue))) ||
			FAILED(device->CreateCommandAllocator(queueDesc.Type, IID_PPV_ARGS(&allocator))) ||
			FAILED(device->CreateCommandList(0, queueDesc.Type, allocator.Get(), pipe.pso.Get(), IID_PPV_ARGS(&list))) ||
			FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) ||
			FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap))) ||
			FAILED(buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, upload)) ||
			FAILED(buffer(D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, scratch)) ||
			FAILED(buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, readback))) return false;

		void* mapped = nullptr;
		if (FAILED(upload->Map(0, nullptr, &mapped))) return false;
		std::memset(mapped, 0xa5, size);
		upload->Unmap(0, nullptr);
		D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
		view.Format = DXGI_FORMAT_R32_TYPELESS;
		view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
		view.Buffer.NumElements = size / 4;
		view.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
		device->CreateUnorderedAccessView(scratch.Get(), nullptr, &view, heap->GetCPUDescriptorHandleForHeapStart());
		list->CopyResource(scratch.Get(), upload.Get());
		D3D12_RESOURCE_BARRIER barrier{ D3D12_RESOURCE_BARRIER_TYPE_TRANSITION };
		barrier.Transition = { scratch.Get(), 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
		list->ResourceBarrier(1, &barrier);
		ID3D12DescriptorHeap* heaps[]{ heap.Get() };
		list->SetDescriptorHeaps(1, heaps);
		list->SetComputeRootSignature(pipe.root.Get());
		list->SetComputeRootDescriptorTable(4, heap->GetGPUDescriptorHandleForHeapStart());
		if (matrix)
		{
			UINT words[20]{ 4096 };
			const auto va = upload->GetGPUVirtualAddress();
			words[16] = UINT(va);
			words[17] = UINT(va >> 32) & 0xffffu;
			words[18] = size;
			words[19] = 0x22014facu;
			list->SetComputeRoot32BitConstants(0, 20, words, 0);
			list->Dispatch(2, 2, 2);
		}
		else list->Dispatch(1, 1, 1);
		barrier.Transition = { scratch.Get(), 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE };
		list->ResourceBarrier(1, &barrier);
		list->CopyResource(readback.Get(), scratch.Get());
		if (FAILED(list->Close())) return false;

		HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!event) return false;
		ID3D12CommandList* lists[]{ list.Get() };
		queue->ExecuteCommandLists(1, lists);
		if (FAILED(queue->Signal(fence.Get(), 1)) || FAILED(fence->SetEventOnCompletion(1, event)) ||
			WaitForSingleObject(event, 5000) != WAIT_OBJECT_0)
		{
			// An unconfirmed submission may still reference every object and the event.
			Log::Warn("Dedicated ACO: self-test submission did not complete");
			pipe.root.Detach(); pipe.pso.Detach(); queue.Detach(); allocator.Detach(); list.Detach();
			fence.Detach(); heap.Detach(); upload.Detach(); scratch.Detach(); readback.Detach();
			return false;
		}
		CloseHandle(event);
		if (FAILED(device->GetDeviceRemovedReason()) || FAILED(readback->Map(0, nullptr, &mapped))) return false;
		bool ok = true;
		for (UINT i = 0; i < size / 4; ++i)
		{
			int expected = i >= cleared / 4 ? int(0xa5a5a5a5u) : 0;
			if (matrix && i < cleared / 4)
			{
				const int row = (i / 16) % 16, col = i % 16;
				expected = int(i / 256) * 4096 + 0xa5;
				for (int k = 0; k < 16; ++k)
					expected += ((row * 7 + k * 3 + 2) % 31 - 15) * ((col * 3 + k * 5 + 1) % 23 - 11);
			}
			if (static_cast<const int*>(mapped)[i] != expected)
			{
				Log::Warn("Dedicated ACO: self-test mismatch at byte {} (resource {})", 4 * i, pipe.resource);
				ok = false;
				break;
			}
		}
		readback->Unmap(0, nullptr);
		return ok;
	}

	inline AcoSupport TestDriver(ID3D12Device* device)
	{
		static std::mutex mutex;
		std::scoped_lock guard(mutex);
		auto [result, expected] = Driver(device);
		if (result != AcoSupport::NeedsTest) return result;
		if (!WaveMatrix::TestedAcoLayout(device, expected))
			result = AcoSupport::MatrixFailed;
		else
		{
			// Only fixed test pipelines can be created before the device is approved.
			auto pipe = CreatePipeline(device, expected, 501, ID_ACO_CLEAR_SCATTER, 128, 1);
			result = !pipe.pso ? AcoSupport::ImportFailed :
				TestDispatch(device, pipe) ? AcoSupport::Passed : AcoSupport::DispatchFailed;
			if (result == AcoSupport::Passed && NetworkPort::ReducedAcoSet(expected))
			{
				auto matrix = CreatePipeline(device, expected, 501, 792, 32, 1);
				if (!matrix.pso) result = AcoSupport::ImportFailed;
				else if (!TestDispatch(device, matrix, true)) result = AcoSupport::MatrixReadbackFailed;
			}
		}
		if (FAILED(device->SetPrivateData(driverTest, sizeof(result), &result)))
			result = AcoSupport::CacheFailed;
		if (result == AcoSupport::Passed)
		{
			if (NetworkPort::ReducedAcoSet(expected))
				Log::Info("Dedicated ACO: {} PAL 740 clear and 792 WMMA 2x2x2 readback passed", TargetName(expected));
			else
				Log::Info("Dedicated ACO: RDNA4 WMMA and PAL ELF 740 dispatch/readback passed");
		}
		else
			Log::Warn("Dedicated ACO: {}", NetworkPort::AcoBlockReason(result));
		return result;
	}
}
