// Offline only. Read the four SDK UAVs at the producer -> SRV transition.
// The order of transitions is stable for this SDK. Establish C and D by
// comparing the *entire* reconstructed surfaces with a separate control.
#pragma once

namespace ProjectionAudit
{
	constexpr UINT Pixels = 3840 * 2160, Bytes = Pixels * 4;
	inline thread_local std::array<ComPtr<ID3D12Resource>, 4> buffers;
	inline thread_local UINT count = 0;
	inline thread_local bool pending = false;

	inline void Begin()
	{
		if (GetEnvironmentVariableW(L"XEFG_PROJECTION_AUDIT", nullptr, 0))
		{
			if (pending || count) throw std::runtime_error("unfinished projection audit");
			pending = true;
		}
	}

	template<class Barrier>
	void Observe(ID3D12GraphicsCommandList* list, UINT n, const D3D12_RESOURCE_BARRIER* barriers, Barrier issue)
	{
		for (UINT i = 0; pending && i < n; ++i)
		{
			const auto& b = barriers[i];
			if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || b.Flags) continue;
			const auto& t = b.Transition;
			if (t.StateBefore != D3D12_RESOURCE_STATE_UNORDERED_ACCESS ||
				t.StateAfter != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) continue;
			const auto desc = t.pResource->GetDesc();
			if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Width != 3840 || desc.Height != 2160)
				continue;
			if ((desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM && desc.Format != DXGI_FORMAT_R10G10B10A2_TYPELESS) ||
				desc.MipLevels != 1 || desc.DepthOrArraySize != 1 || desc.SampleDesc.Count != 1)
				throw std::runtime_error("unexpected projection layout");
			auto& buffer = buffers[count];
			ComPtr<ID3D12Device> device;
			TensorAudit::Check(t.pResource->GetDevice(IID_PPV_ARGS(&device)));
			if (!buffer)
			{
				D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
				D3D12_RESOURCE_DESC target{D3D12_RESOURCE_DIMENSION_BUFFER, 0, Bytes, 1, 1, 1,
					DXGI_FORMAT_UNKNOWN, {1,0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
				TensorAudit::Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &target,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer)));
			}
			D3D12_TEXTURE_COPY_LOCATION dst{buffer.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
			device->GetCopyableFootprints(&desc, 0, 1, 0, &dst.PlacedFootprint, nullptr, nullptr, nullptr);
			if (dst.PlacedFootprint.Footprint.RowPitch != 3840 * 4)
				throw std::runtime_error("unexpected projection pitch");
			D3D12_TEXTURE_COPY_LOCATION src{t.pResource, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
			auto copy = b;
			copy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
			issue(list, 1, &copy);
			list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
			std::swap(copy.Transition.StateBefore, copy.Transition.StateAfter);
			issue(list, 1, &copy);
			if (++count == 4) pending = false;
		}
	}

	inline void Print(int batch, int phase)
	{
		if (!pending && !count) return;
		if (pending || count != 4) throw std::runtime_error("missing SDK projection transitions");
		std::array<UINT*, 4> p{};
		for (UINT j = 0; j < 4; ++j)
			TensorAudit::Check(buffers[j]->Map(0, nullptr, reinterpret_cast<void**>(&p[j])));
		std::vector<UINT> tmp(Pixels);
		auto emit = [&](int c, int d, int slot, UINT hits, UINT* data) {
			UCHAR hash[32]{};
			TensorAudit::Check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
				reinterpret_cast<PUCHAR>(data), Bytes, hash, 32));
			std::printf("projection,%d,%d,%d,%d,%d,%u,", batch, phase, c, d, slot, hits);
			for (auto byte : hash) std::printf("%02x", byte);
			std::puts("");
		};
		for (int j = 0; j < 4; ++j) emit(-1, -1, j, 0, p[j]);
		for (int c = 0; c < 4; ++c)
		{
			UINT hits = 0;
			for (UINT i = 0; i < Pixels; ++i)
			{
				const UINT alpha = p[c][i] >> 30;
				if (alpha != 0 && alpha != 3) throw std::runtime_error("invalid certificate");
				hits += alpha == 3;
				tmp[i] = p[c][i] & 0x3fffffff;
			}
			if (!hits) continue;
			emit(c, -1, c, hits, tmp.data());
			for (int d = 0; d < 4; ++d)
			{
				if (d == c) continue;
				for (UINT i = 0; i < Pixels; ++i)
					tmp[i] = (p[c][i] >> 30) == 3 ? p[c][i] & 0x3fffffff : p[d][i];
				emit(c, d, d, hits, tmp.data());
			}
		}
		for (auto& buffer : buffers) buffer->Unmap(0, nullptr);
		count = 0;
	}
}
