#pragma once

#include <d3d12.h>
#include <wrl/client.h>

namespace DirectOutput
{
	inline constexpr GUID LogicalHeapSize = {0x67953156, 0xb427, 0x47a6, {0xbf, 0x50, 0xc9, 0x95, 0xdf, 0x33, 0x0a, 0x6c}};
	inline constexpr UINT Slots = 16;

	// Each slot follows the lifetime and capture generation of one private frame.
	struct LumaCache
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> sums;
		bool ready = false;
	};

    // Only the SDK initialization thread can consume this context's fresh default heap.
    struct InitTextureHeap
    {
        ID3D12Device* device;
        Microsoft::WRL::ComPtr<ID3D12Heap> heap;
        PTP_WORK work = nullptr;
        static constexpr UINT64 Bytes = 368574464;

        explicit InitTextureHeap(ID3D12Device* target) : device(target)
        {
            if (device)
                work = CreateThreadpoolWork(Create, this, nullptr);
            if (work)
                SubmitThreadpoolWork(work);
        }

        InitTextureHeap(const InitTextureHeap&) = delete;
        InitTextureHeap& operator=(const InitTextureHeap&) = delete;
        ~InitTextureHeap() { Join(); }

        static void CALLBACK Create(PTP_CALLBACK_INSTANCE, void* data, PTP_WORK)
        {
            auto& job = *static_cast<InitTextureHeap*>(data);
            D3D12_HEAP_DESC desc{};
            desc.SizeInBytes = Bytes;
            desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
            desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
            job.device->CreateHeap(&desc, IID_PPV_ARGS(&job.heap));
        }

        void Join()
        {
            if (work)
            {
                WaitForThreadpoolWorkCallbacks(work, FALSE);
                CloseThreadpoolWork(work);
                work = nullptr;
            }
        }

        bool Take(ID3D12Device* target, const D3D12_HEAP_DESC& desc, void** out)
        {
            const auto& p = desc.Properties;
            if (!work || device != target || desc.SizeInBytes != Bytes || desc.Alignment != 0 ||
                desc.Flags != D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES ||
                p.Type != D3D12_HEAP_TYPE_DEFAULT || p.CPUPageProperty != D3D12_CPU_PAGE_PROPERTY_UNKNOWN ||
                p.MemoryPoolPreference != D3D12_MEMORY_POOL_UNKNOWN || p.CreationNodeMask || p.VisibleNodeMask)
                return false;
            Join();
            if (!heap)
                return false;
            *out = heap.Detach();
            return true;
        }
    };

	struct InitUploads
	{
		ID3D12Device* device;
		Microsoft::WRL::ComPtr<ID3D12Heap> heap;
		UINT64 offset = 0;
		UINT creationNode = 0, visibleNodes = 0;
	};

	// A null target during Init reserves room in SDK-created heaps. Execute can then address an
	// immutable view of the caller's texture while leaving XeFG's per-pair output array intact.
	struct Scope
	{
		static inline thread_local Scope* current;
		Scope* previous;
		ID3D12Resource* target;
		InitUploads* uploads = nullptr;
        InitTextureHeap* textureHeap = nullptr;
		bool written = false;
		bool fuseTail = false;
		bool pairProjection = false;
		bool motionMap = false;
		UINT cellTailWidth = 0;
		UINT outputIndex = 0; // XeFG composition constant 16, zero-based within the pair.
		LumaCache* previousLuma = nullptr;
		LumaCache* currentLuma = nullptr;

		// XeFG creates both views immediately before clearing its motion scatter buffer.
		ID3D12Resource* scatter = nullptr;
		D3D12_CPU_DESCRIPTOR_HANDLE scatterViews[2]{};

		explicit Scope(bool enabled, ID3D12Resource* output = nullptr) : previous(current), target(output)
		{
			current = enabled ? this : nullptr;
		}

		~Scope() { current = previous; }
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;
	};
}
