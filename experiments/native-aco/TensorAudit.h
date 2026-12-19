// Compiled only into the offline layer-comparison fixture.
#pragma once
#include <bcrypt.h>
#include <cstdio>
#include <stdexcept>
#pragma comment(lib, "bcrypt.lib")

namespace TensorAudit
{
	struct Sample
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> readback;
		uint32_t width, height, pitch, rows, blocks;
		const char* stage;
		TensorOrder order;
		D3D12_GPU_VIRTUAL_ADDRESS address;
	};
	inline thread_local bool active = false;
	inline thread_local std::vector<Sample> samples;

	inline void Check(HRESULT hr)
	{
		if (FAILED(hr))
			throw std::runtime_error("tensor readback failed");
	}

	inline void Copy(ID3D12GraphicsCommandList* list, const char* stage, ID3D12Resource* src,
		uint32_t width, uint32_t height, uint32_t pitch, uint32_t rows, uint32_t channels, TensorOrder order)
	{
		if (!active)
			return;
		Microsoft::WRL::ComPtr<ID3D12Device> dev;
		Check(src->GetDevice(IID_PPV_ARGS(&dev)));
		D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
		auto desc = src->GetDesc();
		desc.Flags = D3D12_RESOURCE_FLAG_NONE;
		Sample item{ {}, width, height, pitch, rows, channels / 16, stage, order, src->GetGPUVirtualAddress() };
		Check(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
			nullptr, IID_PPV_ARGS(&item.readback)));
		D3D12_RESOURCE_BARRIER transition{};
		transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		transition.Transition = {src, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
		list->ResourceBarrier(1, &transition);
		list->CopyResource(item.readback.Get(), src);
		std::swap(transition.Transition.StateBefore, transition.Transition.StateAfter);
		list->ResourceBarrier(1, &transition);
		samples.push_back(std::move(item));
	}
	// The fixture fences each sampled phase before it reads the CS invocation counters.
	struct DispatchSample
	{
		Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap;
		Microsoft::WRL::ComPtr<ID3D12Resource> data;
		unsigned layer;
		bool initial;
		ComPtr<ID3D12QueryHeap> times;
		uint64_t expected = 0;
	};
	inline thread_local bool counting = false;
	inline thread_local std::vector<DispatchSample> dispatched;
	inline bool InitAudit()
	{
		static const bool enabled = GetEnvironmentVariableW(L"XEFG_INIT_AUDIT", nullptr, 0) > 0;
		return enabled;
	}
	struct InitSample
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> result;
		UINT bytes;
	};
	inline thread_local std::vector<InitSample> initialized;
	struct SdkSample
	{
		const char* stage;
		UINT rowWords, rows;
		ComPtr<ID3D12Resource> scratch, readback;
	};
	inline thread_local std::vector<SdkSample> sdk;
	inline bool EdgesEnabled()
	{
		static const bool enabled = GetEnvironmentVariableW(L"XEFG_EDGE_AUDIT",nullptr,0)>0;
		return active && enabled;
	}

	inline void CopyInit(ID3D12GraphicsCommandList* list, ID3D12Resource* src)
	{
		if (!InitAudit()) return;
		ComPtr<ID3D12Device> device;
		Check(src->GetDevice(IID_PPV_ARGS(&device)));
		auto desc = src->GetDesc();
		desc.Flags = D3D12_RESOURCE_FLAG_NONE;
		D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
		InitSample sample{{},UINT(desc.Width)};
		Check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
			nullptr,IID_PPV_ARGS(&sample.result)));
		D3D12_RESOURCE_BARRIER b{};
		b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		b.Transition = {src,0,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
		list->ResourceBarrier(1,&b);
		list->CopyResource(sample.result.Get(),src);
		std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
		list->ResourceBarrier(1,&b);
		initialized.push_back(std::move(sample));
	}

	inline void BeginCount(ID3D12GraphicsCommandList* list, unsigned layer, bool initial = false)
	{
		if (!(initial ? InitAudit() : active)) return;
		DispatchSample item{{},{},layer,initial};
		Microsoft::WRL::ComPtr<ID3D12Device> device;
		Check(list->GetDevice(IID_PPV_ARGS(&device)));
		D3D12_QUERY_HEAP_DESC q{D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS,1};
		Check(device->CreateQueryHeap(&q,IID_PPV_ARGS(&item.heap)));
		D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
		D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_BUFFER,0,sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS) + 16,
			1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
		Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
			nullptr,IID_PPV_ARGS(&item.data)));
		if (initial)
		{
			q = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP,2};
			Check(device->CreateQueryHeap(&q,IID_PPV_ARGS(&item.times)));
			list->EndQuery(item.times.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
		}
		counting = true;
		list->BeginQuery(item.heap.Get(),D3D12_QUERY_TYPE_PIPELINE_STATISTICS,0);
		dispatched.push_back(std::move(item));
	}
	inline void Groups(UINT x, UINT y, UINT z)
	{
		if (!counting) return;
		auto& item = dispatched.back();
		const UINT id = item.layer;
		const UINT size = item.initial || id == 100 || id == 208 || id == 400 || (id >= 300 && id < 400)
			? 64 : id == 108 ? 32 : 128;
		item.expected = uint64_t(x) * y * z * size;
	}
	inline void EndCount(ID3D12GraphicsCommandList* list, bool initial = false)
	{
		if (!(initial ? InitAudit() : active)) return;
		counting = false;
		const auto& item=dispatched.back();
		if (initial)
		{
			list->EndQuery(item.times.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
			list->ResolveQueryData(item.times.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,item.data.Get(),
				sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
		}
		list->EndQuery(item.heap.Get(),D3D12_QUERY_TYPE_PIPELINE_STATISTICS,0);
		list->ResolveQueryData(item.heap.Get(),D3D12_QUERY_TYPE_PIPELINE_STATISTICS,0,1,item.data.Get(),0);
	}

}

extern "C" __declspec(dllexport) void PortAuditBegin()
{
	TensorAudit::active = true;
}

extern "C" __declspec(dllexport) void PortAuditEnd()
{
	using namespace TensorAudit;
	active = false;
	unsigned index = 0;
	for (auto& sample : initialized)
	{
		uint8_t* ptr;
		Check(sample.result->Map(0,nullptr,reinterpret_cast<void**>(&ptr)));
		uint8_t hash[32]{};
		Check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,ptr,sample.bytes,hash,32));
		std::printf("init-buffer,%u,%u,",index++,sample.bytes);
		for (auto byte : hash) std::printf("%02x",byte);
		std::puts("");
		sample.result->Unmap(0,nullptr);
	}
	initialized.clear();
	index = 0;
	for (auto& s : sdk)
	{
		uint8_t* ptr;
		Check(s.readback->Map(0,nullptr,reinterpret_cast<void**>(&ptr)));
		uint8_t hash[32]{};
		Check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,ptr,s.rowWords*s.rows*4,hash,32));
		std::printf("edge-words,%s,%u,%u,",s.stage,s.rowWords,s.rows);
		for (auto b : hash) std::printf("%02x",b);
		std::puts("");
		s.readback->Unmap(0,nullptr);
	}
	sdk.clear();
	std::vector<D3D12_GPU_VIRTUAL_ADDRESS> buffers;
	for (auto& s : samples)
	{
		uint8_t* ptr;
		Check(s.readback->Map(0, nullptr, reinterpret_cast<void**>(&ptr)));
		std::vector<uint8_t> logical(size_t(s.width) * s.height * s.blocks * 16);
		const size_t stride = size_t(s.width) * 16;
		for (uint32_t block = 0; block < s.blocks; ++block)
			for (uint32_t y = 0; y < s.height; ++y)
			{
				auto dest = logical.data() + (size_t(block) * s.height + y) * stride;
				if (s.order == TensorOrder::ChannelTile)
				{
					for (UINT x=0; x<s.width; x+=16)
					{
						const size_t tile = (size_t(y+1)*s.pitch + x+16)*s.blocks + block*16;
						std::memcpy(dest+x*16,ptr+tile*16,(std::min)(16u,s.width-x)*16);
					}
				}
				else
				{
					const size_t start = s.order==TensorOrder::ChannelRow ?
						(size_t(y+1)*s.blocks+block)*s.pitch+16 : (size_t(block)*s.rows+y+1)*s.pitch+1;
					std::memcpy(dest,ptr+start*16,stride);
				}
			}
		uint8_t hash[32]{};
		Check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, logical.data(), ULONG(logical.size()), hash, 32));
		auto found=std::find(buffers.begin(),buffers.end(),s.address);
		const auto slot=UINT(found-buffers.begin());
		if (found==buffers.end()) buffers.push_back(s.address);
		if (std::string_view(s.stage)=="coarse")
			std::printf("tensor-pitch,%u,%u,%u,%llu\n",index,s.width,s.pitch,s.address);
		std::printf("tensor-storage,%u,%s,%u\n",index,s.stage,slot);
		std::printf("tensor,%u,%s,%ux%ux%u,", index++, s.stage, s.width, s.height, s.blocks * 16);
		for (auto byte : hash)
			std::printf("%02x", byte);
		std::puts("");
		s.readback->Unmap(0, nullptr);
	}
	samples.clear();
	for (auto& item : dispatched)
	{
		D3D12_QUERY_DATA_PIPELINE_STATISTICS* stats;
		Check(item.data->Map(0, nullptr, reinterpret_cast<void**>(&stats)));
		if (!item.expected || stats->CSInvocations != item.expected)
			std::printf("count-mismatch,%u,%llu,%llu\n",item.layer,item.expected,stats->CSInvocations);
		if (item.initial)
		{
			const auto ticks = reinterpret_cast<const uint64_t*>(stats+1);
			std::printf("init-ticks,%u,%llu\n",item.layer,ticks[1]-ticks[0]);
		}
		std::printf("%s,%u,%llu\n", item.initial ? (item.layer ? "init-invocations" : "init-stock-invocations") :
			"aco-invocations", item.layer, stats->CSInvocations);
		item.data->Unmap(0,nullptr);
	}
	dispatched.clear();
	std::fflush(stdout);
}
