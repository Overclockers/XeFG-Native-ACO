#pragma once
#include "TensorAudit.h"

namespace LayerProbe
{
	struct Span { const char* stage; unsigned layer; UINT grid[3]{}; };
	inline bool Physical()
	{
		static const bool enabled = GetEnvironmentVariableW(L"XEFG_PHYSICAL_AUDIT", nullptr, 0) != 0;
		return enabled;
	}
	constexpr unsigned Capacity = 128;
	thread_local ComPtr<ID3D12QueryHeap> heap;
	thread_local ComPtr<ID3D12Resource> readback;
	thread_local std::vector<Span> spans;
	thread_local bool active = false;

	inline void Begin(ID3D12GraphicsCommandList* list, const char* stage, unsigned layer)
	{
		if (!active) return;
		if (spans.size() == Capacity) throw std::runtime_error("layer timestamp capacity");
		list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(spans.size()) * 2);
		spans.push_back({stage, layer});
	}
	inline void End(ID3D12GraphicsCommandList* list)
	{
		if (active) list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(spans.size()) * 2 - 1);
	}
}

extern "C" __declspec(dllexport) void PortProfileBegin(ID3D12Device* device)
{
	using namespace LayerProbe;
	if (!heap)
	{
		D3D12_QUERY_HEAP_DESC query{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 * Capacity};
		TensorAudit::Check(device->CreateQueryHeap(&query, IID_PPV_ARGS(&heap)));
		D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
		D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_BUFFER, 0, 16 * Capacity, 1, 1, 1,
			DXGI_FORMAT_UNKNOWN, {1,0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
		TensorAudit::Check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
	}
	spans.clear();
	active = true;
}
extern "C" __declspec(dllexport) void PortProfileResolve(ID3D12GraphicsCommandList* list)
{
	using namespace LayerProbe;
	active = false;
	if (!spans.empty()) list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0,
		UINT(spans.size()) * 2, readback.Get(), 0);
}
// The fixture waits for its queue fence before calling this.
extern "C" __declspec(dllexport) void PortProfilePrint(UINT64 hz, int batch, int phase)
{
	using namespace LayerProbe;
	UINT64* times;
	TensorAudit::Check(readback->Map(0, nullptr, reinterpret_cast<void**>(&times)));
	for (size_t i = 0; i < spans.size(); ++i)
		std::printf("layer,%d,%d,%s,%u,%.6f\n", batch, phase, spans[i].stage, spans[i].layer,
			(times[2*i+1] - times[2*i]) * 1e6 / hz);
	if (Physical())
		for (size_t i = 0; i < spans.size(); ++i)
		{
			const auto& s = spans[i];
			std::printf("physical,%d,%d,%zu,%u,%u,%u,%u,%.6f\n", batch, phase, i, s.layer,
				s.grid[0], s.grid[1], s.grid[2], (times[2*i+1] - times[2*i]) * 1e6 / hz);
		}
	readback->Unmap(0, nullptr);
	std::fflush(stdout);
}
#define PROBE_BEGIN(list, stage, i) do { if (!LayerProbe::Physical()) LayerProbe::Begin(list, stage, i); } while (false)
#define PROBE_END(list) do { if (!LayerProbe::Physical()) LayerProbe::End(list); } while (false)
#define PROBE_TENSOR(list, stage, t) TensorAudit::Copy(list, stage, (t).buffer.Get(), (t).width, (t).height, (t).padded, (t).rows, (t).channels, (t).order)

#define PROBE_COUNT_BEGIN(list, i) TensorAudit::BeginCount(list, i)
#define PROBE_COUNT_END(list) TensorAudit::EndCount(list)
#define PROBE_TENSOR_IF(condition, list, stage, t) do { if (condition) PROBE_TENSOR(list, stage, t); } while (false)
