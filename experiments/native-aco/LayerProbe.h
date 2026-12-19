#pragma once
#include "TensorAudit.h"
#include "ProjectionAudit.h"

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
	// Compare the exact four packed words per texel before the SDK transitions
	// the tail to SRV. The host fences each phase before PortProfilePrint.
	thread_local ComPtr<ID3D12Resource> tail;
	thread_local UINT tailBytes = 0, rowBytes = 0, rowPitch = 0;
	inline bool AuditTail()
	{
		return active && GetEnvironmentVariableW(L"XEFG_AUDIT_TAIL", nullptr, 0);
	}
	template<class Barrier>
	void CaptureTail(ID3D12GraphicsCommandList* list, ID3D12Resource* src, Barrier issue)
	{
		if (!AuditTail()) return;
		if (!src || tailBytes) throw std::runtime_error("missing or repeated tail");
		ComPtr<ID3D12Device> device;
		TensorAudit::Check(src->GetDevice(IID_PPV_ARGS(&device)));
		const auto desc = src->GetDesc();
		const UINT height = desc.Width == 960 ? 540 : 720;
		if ((desc.Width != 1280 && desc.Width != 960 && desc.Width != 1720) ||
			desc.Height < height || desc.Height > ((height + 15u) & ~15u))
			throw std::runtime_error("unexpected tail extent");
		D3D12_TEXTURE_COPY_LOCATION dst{nullptr, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
		device->GetCopyableFootprints(&desc, 0, 1, 0, &dst.PlacedFootprint, nullptr, nullptr, nullptr);
		rowPitch = dst.PlacedFootprint.Footprint.RowPitch;
		rowBytes = UINT(desc.Width) * 16;
		if (rowPitch != ((rowBytes + 255u) & ~255u)) throw std::runtime_error("unexpected tail pitch");
		tailBytes = rowBytes * height;
		const UINT capacity = rowPitch * desc.Height;
		if (!tail || tail->GetDesc().Width < capacity)
		{
			tail.Reset();
			D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
			D3D12_RESOURCE_DESC buffer{D3D12_RESOURCE_DIMENSION_BUFFER, 0, capacity, 1, 1, 1,
				DXGI_FORMAT_UNKNOWN, {1,0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
			TensorAudit::Check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &buffer,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tail)));
		}
		dst.pResource = tail.Get();
		D3D12_RESOURCE_BARRIER t{D3D12_RESOURCE_BARRIER_TYPE_TRANSITION};
		t.Transition = {src, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
		issue(list, 1, &t);
		D3D12_TEXTURE_COPY_LOCATION from{src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
		list->CopyTextureRegion(&dst, 0, 0, 0, &from, nullptr);
		std::swap(t.Transition.StateBefore, t.Transition.StateAfter);
		issue(list, 1, &t);
	}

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
	ProjectionAudit::Print(batch, phase);
	if (tailBytes)
	{
		uint8_t* src;
		uint8_t hash[32]{};
		TensorAudit::Check(tail->Map(0, nullptr, reinterpret_cast<void**>(&src)));
		// Hash the complete logical tensor. Copy row padding is undefined.
		std::vector<uint8_t> packed;
		if (rowPitch != rowBytes)
		{
			packed.resize(tailBytes);
			for (UINT i = 0; i < tailBytes / rowBytes; ++i)
				std::memcpy(packed.data() + i * rowBytes, src + i * rowPitch, rowBytes);
			src = packed.data();
		}
		TensorAudit::Check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, src, tailBytes, hash, 32));
		std::printf("tail,%d,%d,%u,", batch, phase, tailBytes);
		for (auto byte : hash) std::printf("%02x", byte);
		std::puts("");
		tail->Unmap(0, nullptr);
		tailBytes = 0;
	}
	std::fflush(stdout);
}
#define PROBE_BEGIN(list, stage, i) do { if (!LayerProbe::Physical()) LayerProbe::Begin(list, stage, i); } while (false)
#define PROBE_END(list) do { if (!LayerProbe::Physical()) LayerProbe::End(list); } while (false)
#define PROBE_TENSOR(list, stage, t) TensorAudit::Copy(list, stage, (t).buffer.Get(), (t).width, (t).height, (t).padded, (t).rows, (t).channels, (t).order)

#define PROBE_COUNT_BEGIN(list, i) TensorAudit::BeginCount(list, i)
#define PROBE_COUNT_END(list) TensorAudit::EndCount(list)
#define PROBE_TENSOR_IF(condition, list, stage, t) do { if (condition) PROBE_TENSOR(list, stage, t); } while (false)
