#include "DirectOutput.h"
#include "FrameGenerator.h"
#include "RealVendor.h"
#include "WaveMatrix.h"
#include "D3D12OnVk.h"
#include "Log.h"
#include "NetworkPort.h"
#include "Plugin.h"
#include "Util.h"
#include "shaders/HalfInputs.h"

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>

using namespace DirectX;

// States of the DLSSG resources when EvaluateFeature is called (same as dlssg-to-fsr3 assumes)
constexpr auto BackbufferState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto InputState = D3D12_RESOURCE_STATE_COPY_DEST; // depth, mvecs, hudless
constexpr auto OutputState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

// What XeFG wants for its inputs, our copies always rest in this state
constexpr auto XeFGInputState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

// XeFG's default network. libxess_fg.dll doesn't ship its multi frame variant (16), which Init would switch to
constexpr int32_t XeFGModel = 18;

// XeFG's XMX network, which it only picks itself on Intel GPUs with XMX
constexpr int32_t XeFGXmxModel = 17;

FrameGenerator::Context::~Context()
{
	if (handle)
	{
		if (auto result = XeFG::Destroy(handle); result != XEFGD_RESULT_SUCCESS)
			Log::Warn("XeFG Destroy error: {}", result);
	}
}

static void XeFGLogCallback(const char* message, xefgd_logging_level_t level, void*)
{
	switch (level)
	{
	case XEFGD_LOGGING_LEVEL_ERROR:
		Log::Error("XeFG: {}", message);
		break;
	case XEFGD_LOGGING_LEVEL_WARNING:
		Log::Warn("XeFG: {}", message);
		break;
	default:
		Log::Info("XeFG: {}", message);
		break;
	}
}

static ComPtr<ID3D12Resource> CreateTexture(ID3D12Device* device, D3D12_RESOURCE_DESC desc,
	D3D12_RESOURCE_STATES state, const wchar_t* name)
{
	ComPtr<ID3D12Resource> texture;
	D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };

	// desc tends to come from a texture of the game's, whose alignment and layout describe how that one was placed:
	// a committed texture can be refused them
	desc.Alignment = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

	if (HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
		IID_PPV_ARGS(&texture));
		FAILED(hr))
	{
		Log::Error("CreateCommittedResource error: {:X} ({}x{}, format: {}, flags: {:X}, mips: {}, array: {}, samples: {})",
			(uint32_t)hr, desc.Width, desc.Height, (uint32_t)desc.Format, (uint32_t)desc.Flags, desc.MipLevels,
			desc.DepthOrArraySize, desc.SampleDesc.Count);
		return nullptr;
	}

	texture->SetName(name);
	return texture;
}

// OutputState and the full resource shape match the textures allocated at first interpolation.
static bool IsStandardPrivateOutput(const D3D12_RESOURCE_DESC& desc)
{
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width == 3840 && desc.Height == 2160 &&
        desc.DepthOrArraySize == 1 && desc.MipLevels == 1 && desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM &&
        desc.SampleDesc.Count == 1 && desc.SampleDesc.Quality == 0 && desc.Layout == D3D12_TEXTURE_LAYOUT_UNKNOWN &&
        (desc.Alignment == 0 || desc.Alignment == D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
}

// Depth copies become plain color textures where the format allows, anything can read those through SRVs
static void MakeReadableDepth(D3D12_RESOURCE_DESC& desc)
{
	switch (desc.Format)
	{
	case DXGI_FORMAT_R32_TYPELESS:
	case DXGI_FORMAT_D32_FLOAT:
	case DXGI_FORMAT_R16_TYPELESS:
	case DXGI_FORMAT_D16_UNORM:
		desc.Format = TypedFormat(desc.Format);
		desc.Flags &= ~D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
		break;
	default:
		break;
	}
}

// The flags a copy keeps from its source. The rest say how the game made and shares its texture (tight alignment,
// cross adapter, video...), and can make a committed texture invalid
constexpr D3D12_RESOURCE_FLAGS CopyFlags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
	D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

// A texture of desc in XeFGInputState: texture when it is one, else a fresh one
static bool Ensure(ID3D12Device* device, ComPtr<ID3D12Resource>& texture, const D3D12_RESOURCE_DESC& desc)
{
	if (texture)
	{
		auto current = texture->GetDesc();

		// The old one can still be in use by the GPU
		if (current.Width != desc.Width || current.Height != desc.Height || current.Format != desc.Format ||
			(current.Flags & CopyFlags) != desc.Flags)
		{
			DeferredDestroy::Add(std::make_shared<ComPtr<ID3D12Resource>>(std::move(texture)));
		}
	}

	if (!texture)
		texture = CreateTexture(device, desc, XeFGInputState, L"dlssg-to-xefg input copy");

	return texture != nullptr;
}

// The UNORM twin of an 8-bit sRGB format. XeFG reads its inputs through views of their own format: an sRGB copy would
// give it linear values, which it writes to its UNORM outputs as they are, darkening the generated frames
static DXGI_FORMAT StoredFormat(DXGI_FORMAT format)
{
	switch (format)
	{
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		return DXGI_FORMAT_R8G8B8A8_UNORM;
	case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
		return DXGI_FORMAT_B8G8R8A8_UNORM;
	case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
		return DXGI_FORMAT_B8G8R8X8_UNORM;
	default:
		return format;
	}
}

// Allocate or resize the private texture before recording this frame's copies.
static bool PrepareCapture(ID3D12Device* device, ID3D12Resource* source, ComPtr<ID3D12Resource>& copy,
	bool isDepth = false)
{
	if (!source)
	{
		copy.Reset();
		return false;
	}

	auto desc = source->GetDesc();
	desc.Flags &= CopyFlags;

	if (isDepth)
		MakeReadableDepth(desc);
	else
		desc.Format = StoredFormat(desc.Format);

	return Ensure(device, copy, desc);
}

struct InputCopy
{
	ID3D12Resource* source;
	ID3D12Resource* destination;
	D3D12_RESOURCE_STATES sourceState;
};

// Each private texture is distinct. Transition all independent inputs before
// copying and restore their original states before XeFG records its first pass.
static void CopyInputs(ID3D12GraphicsCommandList* list, const std::array<InputCopy,4>& inputs, bool batch,
	ID3D12Resource* outputReal)
{
	for (size_t i = 0; batch && i < inputs.size(); ++i)
		for (size_t j = 0; j < i; ++j)
			if (inputs[i].source && inputs[i].source == inputs[j].source)
				batch = false;

	if (!batch)
	{
		if (outputReal)
			Copy(list, outputReal, OutputState, inputs[0].source, BackbufferState);
		for (const auto& input : inputs)
			if (input.destination)
				Copy(list, input.destination, XeFGInputState, input.source, input.sourceState);
		return;
	}

	std::array<D3D12_RESOURCE_BARRIER,10> barriers{};
	UINT count = 0;
	auto transition = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
	{
		auto& barrier = barriers[count++];
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition = { resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after };
	};
	for (const auto& input : inputs)
	{
		if (!input.destination) continue;
		transition(input.destination, XeFGInputState, D3D12_RESOURCE_STATE_COPY_DEST);
		transition(input.source, input.sourceState, D3D12_RESOURCE_STATE_COPY_SOURCE);
	}
	// The caller's real output and the private backbuffer read the same live source.
	if (outputReal)
	{
		transition(outputReal, OutputState, D3D12_RESOURCE_STATE_COPY_DEST);
		if (!inputs[0].destination)
			transition(inputs[0].source, BackbufferState, D3D12_RESOURCE_STATE_COPY_SOURCE);
	}
	if (!count) return;
	list->ResourceBarrier(count, barriers.data());
	if (outputReal) list->CopyResource(outputReal, inputs[0].source);
	for (const auto& input : inputs)
		if (input.destination) list->CopyResource(input.destination, input.source);
	for (UINT i = 0; i < count; ++i)
		std::swap(barriers[i].Transition.StateBefore, barriers[i].Transition.StateAfter);
	list->ResourceBarrier(count, barriers.data());
}

// The format a shader reads a depth buffer's depth through, UNKNOWN for what isn't one
static DXGI_FORMAT DepthViewFormat(DXGI_FORMAT format)
{
	switch (format)
	{
	case DXGI_FORMAT_R32_TYPELESS:
	case DXGI_FORMAT_D32_FLOAT:
	case DXGI_FORMAT_R32_FLOAT:
		return DXGI_FORMAT_R32_FLOAT;
	case DXGI_FORMAT_R16_TYPELESS:
	case DXGI_FORMAT_D16_UNORM:
	case DXGI_FORMAT_R16_UNORM:
		return DXGI_FORMAT_R16_UNORM;
	case DXGI_FORMAT_R24G8_TYPELESS:
	case DXGI_FORMAT_D24_UNORM_S8_UINT:
		return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
	case DXGI_FORMAT_R32G8X24_TYPELESS:
	case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
		return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
	default:
		return DXGI_FORMAT_UNKNOWN;
	}
}

// The same for motion vectors: float formats with x and y in the first two channels
static DXGI_FORMAT VectorViewFormat(DXGI_FORMAT format)
{
	switch (TypedFormat(format))
	{
	case DXGI_FORMAT_R16G16_FLOAT:
	case DXGI_FORMAT_R32G32_FLOAT:
	case DXGI_FORMAT_R16G16B16A16_FLOAT:
	case DXGI_FORMAT_R32G32B32A32_FLOAT:
		return TypedFormat(format);
	default:
		return DXGI_FORMAT_UNKNOWN;
	}
}

// Whether CaptureHalf can halve this depth and these motion vectors, their regions in data: plain 2D textures of the
// back buffer's size that a shader can read as they are.
// ponytail: on Vulkan the game's images are taken to allow sampling, a Vulkan image can't be asked for its usage
bool FrameGenerator::HalfUsable(ID3D12Resource* depth, ID3D12Resource* mvecs, const xefgd_frame_t& data) const
{
	const auto size = data.backBuffer.size;
	const auto same = [](xefgd_2d_t a, xefgd_2d_t b) { return a.x == b.x && a.y == b.y; };

	if (halfPass.failed || !same(data.depth.size, size) || !same(data.motionVectors.size, size) || size.x < 2 ||
		size.y < 2)
	{
		return false;
	}

	const auto depthDesc = depth->GetDesc(), vectorDesc = mvecs->GetDesc();
	const auto readable = [](const D3D12_RESOURCE_DESC& desc)
		{
			return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.SampleDesc.Count == 1 &&
				!(desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
		};

	return readable(depthDesc) && readable(vectorDesc) && DepthViewFormat(depthDesc.Format) != DXGI_FORMAT_UNKNOWN &&
		VectorViewFormat(vectorDesc.Format) != DXGI_FORMAT_UNKNOWN;
}

// Gives frame depth and motion vectors of half the size per axis, written by a pass that reads the game's own
// (shaders/HalfInputs.hlsl), and their regions in frame.data. XeFG's motion vector splat is the costliest of its
// passes at the output's size, and it runs over the motion vectors' pixels.
//
// For inputs HalfUsable accepts. False when the pass or its textures can't be created: the caller copies them
bool FrameGenerator::CaptureHalf(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* depth, ID3D12Resource* mvecs,
	bool depthInverted, Frame& frame)
{
	frame.luma.ready = false;
	auto& data = frame.data;
	const auto size = data.backBuffer.size;
	const DXGI_FORMAT depthFormat = DepthViewFormat(depth->GetDesc().Format);
	const DXGI_FORMAT vectorFormat = VectorViewFormat(mvecs->GetDesc().Format);

	if (!halfPass.pipeline)
	{
		D3D12_COMPUTE_PIPELINE_STATE_DESC pipelineDesc{};
		pipelineDesc.CS = { HalfInputs, sizeof(HalfInputs) };
		const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, HalfPass::Sets * 4,
			D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };

		HRESULT hr = device->CreateRootSignature(0, HalfInputs, sizeof(HalfInputs), IID_PPV_ARGS(&halfPass.rootSignature));
		pipelineDesc.pRootSignature = halfPass.rootSignature.Get();

		if (SUCCEEDED(hr))
			hr = device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&halfPass.heap));

		if (SUCCEEDED(hr))
			hr = device->CreateComputePipelineState(&pipelineDesc, IID_PPV_ARGS(&halfPass.pipeline));

		if (FAILED(hr))
		{
			Log::Warn("Half-size depth and motion vectors: the pass couldn't be created ({:X}), copying them", (uint32_t)hr);
			halfPass.failed = true;
			return false;
		}
	}

	const xefgd_2d_t half{ (size.x + 1) / 2, (size.y + 1) / 2 };
	D3D12_RESOURCE_DESC halfDesc{ D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, half.x, half.y, 1, 1, DXGI_FORMAT_R32_FLOAT, { 1, 0 },
		D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS };

	if (!Ensure(device.Get(), frame.depth, halfDesc))
		return false;

	// XeFG stores the vectors it splats as halves itself
	halfDesc.Format = DXGI_FORMAT_R16G16_FLOAT;

	if (!Ensure(device.Get(), frame.mvecs, halfDesc))
		return false;

	const uint32_t increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	const uint32_t first = (halfPass.next++ % HalfPass::Sets) * 4;
	auto cpu = halfPass.heap->GetCPUDescriptorHandleForHeapStart();
	auto gpu = halfPass.heap->GetGPUDescriptorHandleForHeapStart();
	cpu.ptr += size_t(first) * increment;
	gpu.ptr += uint64_t(first) * increment;

	const auto view = [&](ID3D12Resource* resource, DXGI_FORMAT format, bool write)
		{
			if (write)
			{
				D3D12_UNORDERED_ACCESS_VIEW_DESC desc{ format, D3D12_UAV_DIMENSION_TEXTURE2D };
				device->CreateUnorderedAccessView(resource, nullptr, &desc, cpu);
			}
			else
			{
				D3D12_SHADER_RESOURCE_VIEW_DESC desc{ format, D3D12_SRV_DIMENSION_TEXTURE2D,
					D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING };
				desc.Texture2D.MipLevels = 1;
				device->CreateShaderResourceView(resource, &desc, cpu);
			}

			cpu.ptr += increment;
		};

	view(depth, depthFormat, false);
	view(mvecs, vectorFormat, false);
	view(frame.depth.Get(), DXGI_FORMAT_R32_FLOAT, true);
	view(frame.mvecs.Get(), DXGI_FORMAT_R16G16_FLOAT, true);

	const uint32_t constants[7] = { data.depth.base.x, data.depth.base.y, data.motionVectors.base.x,
		data.motionVectors.base.y, size.x, size.y, depthInverted };
	ID3D12DescriptorHeap* heaps[] = { halfPass.heap.Get() };

	Barrier(cmdList, depth, InputState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	Barrier(cmdList, mvecs, InputState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	Barrier(cmdList, frame.depth.Get(), XeFGInputState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	Barrier(cmdList, frame.mvecs.Get(), XeFGInputState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	cmdList->SetDescriptorHeaps(1, heaps);
	cmdList->SetComputeRootSignature(halfPass.rootSignature.Get());
	cmdList->SetPipelineState(halfPass.pipeline.Get());
	cmdList->SetComputeRoot32BitConstants(0, 7, constants, 0);
	cmdList->SetComputeRootDescriptorTable(1, gpu);
	cmdList->Dispatch((half.x + 7) / 8, (half.y + 7) / 8, 1);
	Barrier(cmdList, depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, InputState);
	Barrier(cmdList, mvecs, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, InputState);
	Barrier(cmdList, frame.depth.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, XeFGInputState);
	Barrier(cmdList, frame.mvecs.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, XeFGInputState);

	// The vectors are still in pixels of their source
	data.motionVectorScale[0] *= (float)half.x / (float)size.x;
	data.motionVectorScale[1] *= (float)half.y / (float)size.y;
	data.depth = { nullptr, {}, half };
	data.motionVectors = { nullptr, {}, half };
	return true;
}

// Pixels of the progress bar's filled and empty parts in a format, false for the ones it isn't drawn in. The grays
// are the same in any channel order
static bool BarPixels(DXGI_FORMAT format, uint32_t& size, uint64_t& filled, uint64_t& empty)
{
	switch (TypedFormat(format))
	{
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_B8G8R8A8_UNORM:
		size = 4, filled = 0xFFEBEBEB, empty = 0xFF282828;
		return true;
	case DXGI_FORMAT_R10G10B10A2_UNORM:
		size = 4, filled = 3u << 30 | 0x300u << 20 | 0x300u << 10 | 0x300u, empty = 3u << 30 | 0xC0u << 20 | 0xC0u << 10 | 0xC0u;
		return true;
	case DXGI_FORMAT_R16G16B16A16_FLOAT:
		// Halves: 0.9, 0.15, alpha 1
		size = 8, filled = 0x3C00ull << 48 | 0x3B33ull << 32 | 0x3B33ull << 16 | 0x3B33, empty = 0x3C00ull << 48 | 0x30CDull << 32 | 0x30CDull << 16 | 0x30CD;
		return true;
	default:
		return false;
	}
}

// A strip at the bottom left of target, a fifth of its width, done / total of it filled. It's copied from a small texture
// that has both parts: copies work on any output format and state the outputs are in
void FrameGenerator::DrawProgressBar(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* target, uint32_t done, uint32_t total)
{
	const auto desc = target->GetDesc();
	uint32_t pixelSize;
	uint64_t filled, empty;
	if (!total || !BarPixels(desc.Format, pixelSize, filled, empty))
		return;

	const uint32_t thickness = std::max(4u, desc.Height / 180), width = std::max(16u, uint32_t(desc.Width / 5));
	const uint32_t margin = thickness * 2;
	if (width + margin > desc.Width || 2 * thickness + margin > desc.Height)
		return;

	if (!bar.strip || bar.format != desc.Format || bar.width != width || bar.thickness != thickness)
	{
		if (bar.strip)
			DeferredDestroy::Add(std::make_shared<ComPtr<ID3D12Resource>>(std::move(bar.strip)));

		D3D12_RESOURCE_DESC stripDesc{ D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, width, 2 * thickness, 1, 1, desc.Format, { 1, 0 },
			D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_NONE };
		auto strip = CreateTexture(device.Get(), stripDesc, D3D12_RESOURCE_STATE_COPY_DEST, L"dlssg-to-xefg progress bar");
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
		UINT64 bytes = 0;
		device->GetCopyableFootprints(&stripDesc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);

		ComPtr<ID3D12Resource> upload;
		D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_UPLOAD };
		D3D12_RESOURCE_DESC bufferDesc{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, bytes, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 },
			D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE };
		uint8_t* data = nullptr;
		if (!strip || FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload))) || FAILED(upload->Map(0, nullptr, (void**)&data)))
			return;

		for (uint32_t y = 0; y < 2 * thickness; y++)
			for (uint32_t x = 0; x < width; x++)
				memcpy(data + footprint.Footprint.RowPitch * y + x * pixelSize, y < thickness ? &filled : &empty, pixelSize);
		upload->Unmap(0, nullptr);

		D3D12_TEXTURE_COPY_LOCATION destination{ strip.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
		D3D12_TEXTURE_COPY_LOCATION source{ upload.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
		source.PlacedFootprint = footprint;
		cmdList->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
		Barrier(cmdList, strip.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
		DeferredDestroy::Add(std::make_shared<ComPtr<ID3D12Resource>>(std::move(upload)));

		bar = { std::move(strip), desc.Format, width, thickness };
	}

	const uint32_t filledWidth = uint32_t(uint64_t(width) * std::min(done, total) / total);
	const uint32_t x = margin, y = uint32_t(desc.Height) - margin - thickness;
	D3D12_TEXTURE_COPY_LOCATION destination{ target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
	D3D12_TEXTURE_COPY_LOCATION source{ bar.strip.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
	Barrier(cmdList, target, OutputState, D3D12_RESOURCE_STATE_COPY_DEST);

	if (filledWidth)
	{
		D3D12_BOX box{ 0, 0, 0, filledWidth, thickness, 1 };
		cmdList->CopyTextureRegion(&destination, x, y, 0, &source, &box);
	}

	if (filledWidth < width)
	{
		D3D12_BOX box{ filledWidth, thickness, 0, width, 2 * thickness, 1 };
		cmdList->CopyTextureRegion(&destination, x + filledWidth, y, 0, &source, &box);
	}

	Barrier(cmdList, target, D3D12_RESOURCE_STATE_COPY_DEST, OutputState);
}

static bool SupportedAcoOutput(uint32_t w, uint32_t h)
{
	constexpr std::pair<uint32_t, uint32_t> outputs[] = {
		{1280, 720}, {1600, 900}, {1920, 1080}, {1920, 1200}, {2560, 1080},
		{2560, 1440}, {2560, 1600}, {2880, 1620}, {2880, 1800}, {3200, 1800},
		{3440, 1440}, {3840, 1080}, {3840, 1600}, {3840, 2160}, {5120, 1440},
	};
	return std::ranges::find(outputs, std::pair{w, h}) != std::end(outputs);
}

static xefgd_resource_t Subrect(const NGXParameter& params, const char* name, ID3D12Resource* resource)
{
	auto key = [name](const char* field) { return std::format("DLSSG.{}Subrect{}", name, field); };

	xefgd_resource_t subrect{};
	subrect.base = { params.GetOr<uint32_t>(key("BaseX").c_str(), 0), params.GetOr<uint32_t>(key("BaseY").c_str(), 0) };
	subrect.size = { params.GetOr<uint32_t>(key("Width").c_str(), 0), params.GetOr<uint32_t>(key("Height").c_str(), 0) };

	if (subrect.size.x == 0 || subrect.size.y == 0)
	{
		auto desc = resource->GetDesc();
		subrect.base = {};
		subrect.size = { (uint32_t)desc.Width, desc.Height };
	}

	return subrect;
}

static XMFLOAT3 GetVector(const NGXParameter& params, const char* name)
{
	auto key = [name](const char* axis) { return std::format("DLSSG.{}{}", name, axis); };
	return { params.GetOr(key("X").c_str(), 0.0f), params.GetOr(key("Y").c_str(), 0.0f),
			 params.GetOr(key("Z").c_str(), 0.0f) };
}

// XeFG's scene change detection uses the forward axis
static void GetViewMatrix(const NGXParameter& params, float* out)
{
	const XMFLOAT3 pos = GetVector(params, "CameraPos");
	const XMFLOAT3 right = GetVector(params, "CameraRight");
	const XMFLOAT3 up = GetVector(params, "CameraUp");
	const XMFLOAT3 forward = GetVector(params, "CameraFwd");

	// All zero disables XeFG's scene change detection
	if (forward.x == 0.0f && forward.y == 0.0f && forward.z == 0.0f)
		return;

	XMVECTOR p = XMLoadFloat3(&pos);
	XMMATRIX view = { XMVectorSet(right.x, up.x, forward.x, 0.0f), XMVectorSet(right.y, up.y, forward.y, 0.0f),
					  XMVectorSet(right.z, up.z, forward.z, 0.0f),
					  XMVectorSet(-XMVectorGetX(XMVector3Dot(p, XMLoadFloat3(&right))),
								  -XMVectorGetX(XMVector3Dot(p, XMLoadFloat3(&up))),
								  -XMVectorGetX(XMVector3Dot(p, XMLoadFloat3(&forward))), 1.0f) };

	memcpy(out, view.r, sizeof(view));
}

// Near/far/fov from a perspective view to clip matrix, dlssg-to-fsr3's approach. Near and far come out in depth
// buffer order
static bool CameraFromViewToClip(const NGXParameter& params, float& cameraNear, float& cameraFar, float& fov)
{
	float(*viewToClip)[4] = nullptr;
	params.Get("DLSSG.CameraViewToClip", reinterpret_cast<void**>(&viewToClip));

	if (params.GetOr<uint32_t>("DLSSG.OrthoProjection", 0) || !viewToClip)
		return false;

	// Some games (RTX Remix ones) pass zero or identity
	float m[4][4] = {};
	if (memcmp(viewToClip, m, sizeof(m)) == 0)
		return false;

	m[0][0] = m[1][1] = m[2][2] = m[3][3] = 1.0f;
	if (memcmp(viewToClip, m, sizeof(m)) == 0)
		return false;

	const double b = viewToClip[1][1];
	const double c = viewToClip[2][2];
	const double d = viewToClip[3][2];
	const double e = viewToClip[2][3];

	if (e < 0.0)
	{
		cameraNear = (float)(c == 0.0 ? 0.0 : d / c);
		cameraFar = (float)(d / (c + 1.0));
	}
	else
	{
		cameraNear = (float)(c == 0.0 ? 0.0 : -d / c);
		cameraFar = (float)(-d / (c - 1.0));
	}

	fov = (float)(2.0 * std::atan(1.0 / b));

	return cameraNear >= 0.0f && cameraFar >= 0.0f;
}

// Unreal's executables live in Binaries\<platform> and end with -Shipping
static bool IsUnrealEngine()
{
	static const bool isUnreal = []
		{
			wchar_t path[MAX_PATH]{};
			GetModuleFileNameW(nullptr, path, MAX_PATH);
			_wcslwr_s(path);

			std::wstring_view exe = path;
			return exe.find(L"\\binaries\\win64\\") != exe.npos || exe.find(L"\\binaries\\wingdk\\") != exe.npos ||
				exe.ends_with(L"-shipping.exe");
		}();

	return isUnreal;
}

// Left handed perspective matrix (row vectors) matching the depth buffer: inverted depth swaps near and far,
// cameraFar == 0 means an infinite far plane
static void GetProjectionMatrix(const NGXParameter& params, bool depthInverted, float aspectRatio, float* out)
{
	float cameraNear = 0.0f;
	float cameraFar = 0.0f;
	float fov = 0.0f;

	// Unreal doesn't pass a correct CameraViewToClip, its separate camera values are fine
	if (!IsUnrealEngine() && CameraFromViewToClip(params, cameraNear, cameraFar, fov))
	{
		if (depthInverted)
			std::swap(cameraNear, cameraFar);
	}
	else
	{
		cameraNear = params.GetOr("DLSSG.CameraNear", 0.0f);
		cameraFar = params.GetOr("DLSSG.CameraFar", 0.0f);
		fov = params.GetOr("DLSSG.CameraFOV", 0.0f);

		// Some games pass degrees, some radians
		if (fov > 10.0f)
			fov *= std::numbers::pi_v<float> / 180.0f;
	}

	if (float paramAspectRatio = params.GetOr("DLSSG.CameraAspectRatio", 0.0f); paramAspectRatio > 0.0f)
		aspectRatio = paramAspectRatio;

	if (cameraNear <= 0.0f || cameraFar < 0.0f || fov <= 0.0f || aspectRatio <= 0.0f)
		return;

	const bool infinite = cameraFar == 0.0f;
	const float h = 1.0f / std::tan(fov * 0.5f);
	const float w = h / aspectRatio;

	// z_ndc = (a * z + b) / z
	float a;
	float b;

	if (infinite)
	{
		a = depthInverted ? 0.0f : 1.0f;
		b = depthInverted ? cameraNear : -cameraNear;
	}
	else
	{
		if (XMScalarNearEqual(cameraNear, cameraFar, 0.00001f))
			cameraFar++;

		const float range = cameraFar - cameraNear;
		a = depthInverted ? -cameraNear / range : cameraFar / range;
		b = depthInverted ? cameraNear * cameraFar / range : -cameraNear * cameraFar / range;
	}

	const float projection[16] = { w, 0, 0, 0, 0, h, 0, 0, 0, 0, a, 1, 0, 0, b, 0 };
	memcpy(out, projection, sizeof(projection));
}

// XeFG's own XMX check decides whether the XMX network can be used, every other GPU gets the default network.
static int32_t PickModel(ID3D12Device* device)
{
	// The XMX network needs Intel's D3D12 driver extension, which Vulkan doesn't have
	if (D3D12OnVk::IsDevice(device))
	{
		Plugin::xmx = Plugin::Xmx::Unsupported;
		return XeFGModel;
	}

	static const bool xmx = [device]
		{
			const bool supported = XeFG::AutoModel(device) == XeFGXmxModel;
			Log::Info("XMX network supported: {}", supported);
			Plugin::xmx = supported ? Plugin::Xmx::Supported : Plugin::Xmx::Unsupported;
			return supported;
		}();

	return xmx && Plugin::options.xmxNetwork ? XeFGXmxModel : XeFGModel;
}

// int8 wave matrices only run the default network: on native D3D12 AMD's intrinsics or LinAlg, on Vulkan the network
// port's cooperative matrix kernels; or on both the port's int8 dot product kernels, ahead of those where the device
// prefers them
static WaveMatrix::Path PickWaveMatrix(ID3D12Device* device, int32_t model, bool verifiedRdna4)
{
	using Plugin::Xmx;
	using enum WaveMatrix::Path;

	const bool cooperative = model == XeFGModel && D3D12OnVk::CooperativeMatrices(device);
	const auto dot = model == XeFGModel ? D3D12OnVk::IntegerDotProducts(device) : D3D12OnVk::DotProducts::None;
	const auto picked = Plugin::ForApi(Plugin::options.waveMatrices, D3D12OnVk::IsDevice(device));
	Plugin::vulkan = D3D12OnVk::IsDevice(device);
	Plugin::cooperativeMatrices = cooperative ? Xmx::Supported : Xmx::Unsupported;
	Plugin::dotProducts = dot != D3D12OnVk::DotProducts::None ? Xmx::Supported : Xmx::Unsupported;

	if (model != XeFGModel || D3D12OnVk::IsDevice(device))
	{
		Plugin::amdIntrinsics = Xmx::Unsupported;
		Plugin::linAlg = Xmx::Unsupported;
		switch (picked)
		{
		case Plugin::WaveMatrices::Auto:
			return dot == D3D12OnVk::DotProducts::Preferred ? DotProduct : cooperative ? CooperativeMatrix : None;
		case Plugin::WaveMatrices::CooperativeMatrix:
			return cooperative ? CooperativeMatrix : None;
		case Plugin::WaveMatrices::DotProduct:
			return dot != D3D12OnVk::DotProducts::None ? DotProduct : None;
		default:
			return None;
		}
	}

	const auto support = WaveMatrix::Prepare(device, verifiedRdna4);
	const auto dots = support.dots.dots;
	Plugin::amdIntrinsics = support.amdIntrinsics ? Xmx::Supported : Xmx::Unsupported;
	Plugin::linAlg = support.linAlg ? Xmx::Supported : Xmx::Unsupported;
	Plugin::dotProducts = dots != D3D12OnVk::DotProducts::None ? Xmx::Supported : Xmx::Unsupported;

	switch (picked)
	{
	case Plugin::WaveMatrices::Auto:
		return dots == D3D12OnVk::DotProducts::Preferred ? DotProduct : support.amdIntrinsics ? AmdIntrinsics
			: support.linAlg ? LinAlg : None;
	case Plugin::WaveMatrices::AmdIntrinsics:
		return support.amdIntrinsics ? AmdIntrinsics : None;
	case Plugin::WaveMatrices::LinAlg:
		return support.linAlg ? LinAlg : None;
	case Plugin::WaveMatrices::DotProduct:
		return dots != D3D12OnVk::DotProducts::None ? DotProduct : None;
	default:
		return None;
	}
}

bool FrameGenerator::CreateContext(uint32_t count)
{
    const auto& sdk = XeFG::Library();
	const bool reserveOutput = settings.outputHooks && sdk.knownBuild && sdk.major == 1 && sdk.minor == 3 && sdk.patch == 1;
    // Navi 31 only needs descriptor space for the final compose. Keep SDK allocations intact.
    const bool poolUploads = reserveOutput && !NetworkPort::ReducedAcoSet(acoDevice.expected) &&
        settings.width == 3840 && settings.height == 2160 && settings.format == DXGI_FORMAT_R10G10B10A2_UNORM;
    const bool prepareTextureHeap = count > 1 && poolUploads && settings.model == XeFGModel &&
        settings.initFlags == XEFGD_INIT_FLAG_INVERTED_DEPTH && settings.uiMode == XEFGD_UI_MODE_AUTO;
    DirectOutput::InitTextureHeap textureHeap(prepareTextureHeap ? device.Get() : nullptr);
	auto newContext = std::make_shared<Context>();

	// XeFG reads the adapter's vendor while creating its context and pipelines
	RealVendor::Scope realVendor(device.Get());

	// Process wide, they also affect other XeFG contexts. Must happen before the context picks its model
	XeFG::SetMaxInterpolatedFrames(MaxFrames);
	XeFG::OverrideModel(settings.model);

	if (auto result = XeFG::CreateContext(device.Get(), &newContext->handle); result != XEFGD_RESULT_SUCCESS)
	{
		Log::Error("XeFG CreateContext error: {}", result);
		return false;
	}

	XeFG::SetLoggingCallback(newContext->handle, XEFGD_LOGGING_LEVEL_INFO, XeFGLogCallback);

	xefgd_init_params_t initParams{};
	initParams.outputResolution = { settings.width, settings.height };
	initParams.backBufferFormat = settings.format;
	initParams.initFlags = settings.initFlags;
	initParams.maxInterpolatedFrames = MaxFrames;
	initParams.uiMode = settings.uiMode;

	Log::Info("Creating XeFG context: {}x{}, format: {}, flags: {:X}, ui mode: {}, model: {}", settings.width,
		settings.height, (uint32_t)settings.format, settings.initFlags, settings.uiMode, settings.model);

	// Init creates the network's pipelines
	const WaveMatrix::Scope waveMatrix(settings.waveMatrix, settings.width, settings.height);

    DirectOutput::Scope outputHeaps(reserveOutput);
    outputHeaps.textureHeap = prepareTextureHeap ? &textureHeap : nullptr;
	DirectOutput::InitUploads uploads{device.Get()};
	outputHeaps.uploads = poolUploads ? &uploads : nullptr;
	if (auto result = XeFG::Init(newContext->handle, initParams); result != XEFGD_RESULT_SUCCESS)
	{
		Log::Error("XeFG Init error: {}", result);
		return false;
	}

	context = std::move(newContext);
	return true;
}

void FrameGenerator::CaptureRealFrame(ID3D12GraphicsCommandList* cmdList, const NGXParameter& params, ID3D12Resource* outputReal)
{
	static bool warnedCameraMotion = false;
	if (params.GetOr<uint32_t>("DLSSG.CameraMotionIncluded", 1) == 0 && !std::exchange(warnedCameraMotion, true))
		Log::Warn("DLSSG.CameraMotionIncluded is 0, the camera's motion is missing from the motion vectors");

	auto backbuffer = params.GetOr<ID3D12Resource*>("DLSSG.Backbuffer", nullptr);
	auto hudless = params.GetOr<ID3D12Resource*>("DLSSG.HUDLess", nullptr);
	Plugin::hudlessProvided = hudless != nullptr;

	auto depth = params.GetOr<ID3D12Resource*>("DLSSG.Depth", nullptr);
	auto mvecs = params.GetOr<ID3D12Resource*>("DLSSG.MVecs", nullptr);
	auto output = params.GetOr<ID3D12Resource*>("DLSSG.OutputInterpolated", nullptr);

	const auto backend = NetworkPort::EnvironmentBackend();
	const bool requested = backend == NetworkPort::BackendOverride::Dedicated ||
		(backend == NetworkPort::BackendOverride::None && Plugin::options.dedicatedAco);
	const bool portEnabled = Plugin::options.networkPort && !NetworkPort::DisabledByEnvironment();
	const bool wantAco = portEnabled && requested;
	const bool realAliasesInput = outputReal == backbuffer || outputReal == hudless || outputReal == depth || outputReal == mvecs;
	if (Plugin::options.uiInterpolation)
		hudless = nullptr;

	const bool depthInverted = params.GetOr<uint32_t>("DLSSG.DepthInverted", 0) != 0;

	Settings wanted;
	auto outputDesc = output->GetDesc();
	wanted.width = (uint32_t)outputDesc.Width;
	wanted.height = outputDesc.Height;
	wanted.format = TypedFormat(outputDesc.Format);
	wanted.initFlags = (depthInverted ? XEFGD_INIT_FLAG_INVERTED_DEPTH : 0) |
		(params.GetOr<uint32_t>("DLSSG.MvecJittered", 0) ? XEFGD_INIT_FLAG_JITTERED_MV : 0);
	wanted.uiMode = hudless ? XEFGD_UI_MODE_BACKBUFFER_HUDLESS : XEFGD_UI_MODE_AUTO;
	wanted.model = PickModel(device.Get());
	using NetworkPort::AcoSupport;
	wanted.waveMatrix = PickWaveMatrix(device.Get(), wanted.model, wantAco && acoDevice.support == AcoSupport::Known);
	portPath = portEnabled ? wanted.waveMatrix : WaveMatrix::Path::None;
	const auto matrices = Plugin::ForApi(Plugin::options.waveMatrices, false);
	const bool amdRequested = matrices == Plugin::WaveMatrices::Auto || matrices == Plugin::WaveMatrices::AmdIntrinsics;
	const char* block = NetworkPort::AcoBlockReason(acoDevice.support);
	if (!block && NetworkPort::ReducedAcoSet(acoDevice.expected))
	{
		const auto& sdk = XeFG::Library();
		if (!sdk.knownBuild || sdk.major != 1 || sdk.minor != 3 || sdk.patch != 1)
			block = "Navi 31 ACO requires a recognized XeFG 1.3.1 build.";
		else if (wanted.model != XeFGModel)
			block = "Navi 31 ACO requires the default XeFG network.";
		else if (!SupportedAcoOutput(wanted.width, wanted.height))
			block = "Unsupported Navi 31 ACO output resolution.";
		else if (wanted.format != DXGI_FORMAT_R10G10B10A2_UNORM &&
			wanted.format != DXGI_FORMAT_R8G8B8A8_UNORM && wanted.format != DXGI_FORMAT_B8G8R8A8_UNORM)
			block = "Navi 31 ACO requires R10, RGBA8 or BGRA8 output.";
		else if (Plugin::options.debugLines)
			block = "Disable Debug lines for Navi 31 ACO.";
		// Evaluate both captured frames in Interpolate. Nonstandard input
		// rectangles and flags can still use the network with SDK image passes.
	}
	if (!block && acoDevice.support == AcoSupport::NeedsTest && portEnabled && (requested || backend == NetworkPort::BackendOverride::Other) &&
		wanted.model == XeFGModel && amdRequested && !WaveMatrix::DisabledByEnvironment())
	{
		acoDevice.support = NetworkPort::TestAcoDevice(device.Get());
		block = NetworkPort::AcoBlockReason(acoDevice.support);
	}
	Plugin::dedicatedAcoBlock = block;
	wanted.dedicatedAco = wantAco && !block && (acoDevice.support == AcoSupport::Known || acoDevice.support == AcoSupport::Passed) &&
		portPath == WaveMatrix::Path::AmdIntrinsics && WaveMatrix::Layout() == acoDevice.expected;
	const bool navi31 = NetworkPort::ReducedAcoSet(acoDevice.expected);
	const bool directAvailable = navi31 && SupportedAcoOutput(wanted.width, wanted.height) &&
		wanted.uiMode == XEFGD_UI_MODE_AUTO && wanted.initFlags == XEFGD_INIT_FLAG_INVERTED_DEPTH;
	Plugin::navi31DirectAvailable = directAvailable;
	const bool tailAvailable = directAvailable && wanted.format == DXGI_FORMAT_R10G10B10A2_UNORM &&
		((wanted.width == 2560 && wanted.height == 1440) || (wanted.width == 3840 && wanted.height == 2160));
	Plugin::navi31TailAvailable = tailAvailable;
	wanted.navi31TailFusion = wanted.dedicatedAco && tailAvailable && Plugin::options.navi31TailFusion;
	wanted.outputHooks = wanted.dedicatedAco && (!navi31 || (directAvailable && Plugin::options.navi31DirectOutput));
	if (wanted.outputHooks && !settings.outputHooks)
		WaveMatrix::EnableAcoHooks(device.Get());

	// Decide whether to skip the real copy only after the device tests and path selection.
	if (wanted.dedicatedAco && outputReal == output && output != backbuffer)
		outputReal = nullptr;
	if (outputReal && (!wanted.dedicatedAco || realAliasesInput))
	{
		Copy(cmdList, outputReal, OutputState, backbuffer, BackbufferState);
		outputReal = nullptr;
	}
	acoReason = NetworkPort::DisabledByEnvironment() ? "Network port disabled by DLSSG_TO_XEFG_PORT=0." :
		backend == NetworkPort::BackendOverride::Other ? "The startup environment overrides the menu." :
		WaveMatrix::DisabledByEnvironment() ? "Wave matrices disabled by DLSSG_TO_XEFG_WMMA=0." :
		!portEnabled ? "Network port is disabled." :
		block ? block :
		!requested ? "Dedicated ACO is disabled in Settings." :
		wanted.model != XeFGModel ? "ACO needs the default XeFG network." :
		!wanted.dedicatedAco ? "AMD intrinsics are unavailable or another matrix path is selected." : nullptr;

	const bool debug = Plugin::options.debugLines;
	const bool share = Plugin::options.shareFlows;
	const auto count = std::clamp(params.GetOr<uint32_t>("DLSSG.MultiFrameCount", 1), 1u, MaxFrames);
	if (wanted != settings || timedCount != count || timedShare != share || debugLines != debug ||
		timedHalf != Plugin::options.halfInputs || timedPort != portEnabled)
		Timing::ResetWindow(wanted != settings);
	timedCount = count;
	timedShare = share;
	timedHalf = Plugin::options.halfInputs;
	timedPort = portEnabled;
	debugLines = debug;
	if (wanted != settings)
	{
		settings = wanted;
		createFailed = false;

		if (context)
			DeferredDestroy::Add(std::move(context));
	}

    if (!context && !createFailed)
    {
        createFailed = !CreateContext(count);
        auto desc = outputDesc;
        desc.Format = settings.format;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const auto& sdk = XeFG::Library();
        if (context && settings.dedicatedAco && sdk.knownBuild && sdk.major == 1 && sdk.minor == 3 && sdk.patch == 1 &&
            count > 1 && IsStandardPrivateOutput(desc) && settings.model == XeFGModel &&
            settings.uiMode == XEFGD_UI_MODE_AUTO && settings.initFlags == XEFGD_INIT_FLAG_INVERTED_DEPTH)
        {
            try
            {
                context->pendingOutputs = std::async(std::launch::async, [owner = device, desc, count]
                {
                    Context::Outputs targets{};
                    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        if (FAILED(owner->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, OutputState,
                            nullptr, IID_PPV_ARGS(&targets[i]))))
                            break;
                        targets[i]->SetName(L"dlssg-to-xefg output");
                    }
                    return targets;
                });
            }
            catch (const std::system_error&) {}
            catch (const std::bad_alloc&) {}
        }
    }

	if (!context)
	{
		if (outputReal) Copy(cmdList, outputReal, OutputState, backbuffer, BackbufferState);
		return;
	}

	XeFG::SetDebugLines(debugLines);

	context->current ^= 1;
	auto& frame = context->frames[context->current];
	auto& previous = context->frames[context->current ^ 1];

	frame.luma.ready = false;
	auto& data = frame.data;
	data = {};
	data.backBuffer = Subrect(params, "Backbuffer", backbuffer);
	data.depth = Subrect(params, "Depth", depth);
	data.motionVectors = Subrect(params, "MVecs", mvecs);

	// Unlike Streamline's constant, the NGX parameter already converts to pixels
	data.motionVectorScale[0] = params.GetOr("DLSSG.MvecScaleX", 1.0f);
	data.motionVectorScale[1] = params.GetOr("DLSSG.MvecScaleY", 1.0f);

	if (data.motionVectorScale[0] == 0.0f || data.motionVectorScale[1] == 0.0f)
		data.motionVectorScale[0] = data.motionVectorScale[1] = 1.0f;

	bool captured = PrepareCapture(device.Get(), backbuffer, frame.backbuffer);
	frame.cameraR10 = captured && !hudless && frame.backbuffer->GetDesc().Format == DXGI_FORMAT_R10G10B10A2_UNORM;

	const bool halfUsable = HalfUsable(depth, mvecs, data);
	Plugin::halfInputsUsable = halfUsable;

	// XeFG splats at the motion vectors' size where they are smaller than the output, an upscaler's as much as halved
	// ones, and its own splat loses edges there (shaders/XeFGSplatPadded.hlsl)
	const bool smallInputs = data.motionVectors.size.x < data.backBuffer.size.x &&
		data.motionVectors.size.y < data.backBuffer.size.y;
	frame.halved = halfUsable && timedHalf && CaptureHalf(cmdList, depth, mvecs, depthInverted, frame);
	frame.padSplat = frame.halved || smallInputs;

	if (!frame.halved)
	{
		captured &= PrepareCapture(device.Get(), depth, frame.depth, true);
		captured &= PrepareCapture(device.Get(), mvecs, frame.mvecs);
	}

	PrepareCapture(device.Get(), hudless, frame.hudless);
	CopyInputs(cmdList, {{{backbuffer, frame.backbuffer.Get(), BackbufferState},
		{depth, frame.halved ? nullptr : frame.depth.Get(), InputState},
		{mvecs, frame.halved ? nullptr : frame.mvecs.Get(), InputState},
		{hudless, frame.hudless.Get(), InputState}}}, portPath == WaveMatrix::Path::AmdIntrinsics, outputReal);

	if (hudless)
		data.hudlessColor = Subrect(params, "HUDLess", hudless);

	if (!captured)
		data.backBuffer = data.depth = data.motionVectors = data.hudlessColor = {};

	// The outputs are full size, XeFG writes its region at the back buffer's offset to keep letterboxing aligned
	std::ranges::fill(context->outputBases, data.backBuffer.base);

	GetViewMatrix(params, data.viewMatrix);
	GetProjectionMatrix(params, depthInverted, (float)settings.width / (float)settings.height,
		data.projectionMatrix);

	data.outputResolution[0] = (float)settings.width;
	data.outputResolution[1] = (float)settings.height;
	data.jitterOffset[0] = params.GetOr("DLSSG.JitterOffsetX", 0.0f);
	data.jitterOffset[1] = params.GetOr("DLSSG.JitterOffsetY", 0.0f);

	bool reset = params.GetOr<uint32_t>("DLSSG.Reset", 0) != 0;
#ifdef FSR_FIELDS_PREVIEW
	// Do not interpolate against the last XeFG frame from before a switch.
	reset |= std::exchange(previewXeReset, false);
#endif
	data.resetHistory = reset;

	// XeFG needs both frames to have hudless or neither
	context->pairValid = captured && previous.valid && !reset && (frame.hudless != nullptr) == (previous.hudless != nullptr);
	frame.valid = captured;
}

FrameGenerator::InterpolateResult FrameGenerator::Interpolate(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* output, bool distinct,
	uint32_t frameIndex, uint32_t frameCount, float time)
{
	phaseInfo = {};
	if (!context || !context->pairValid)
	{
		if (aco != NetworkPort::AcoStatus::Failed) acoReason = nullptr;
		return InterpolateResult::Skipped;
	}

	aco = NetworkPort::AcoStatus::Waiting;
	auto outputDesc = output->GetDesc();
	const auto supplied = outputDesc;
	outputDesc.Format = settings.format;
	outputDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    if (context->pendingOutputs.valid())
    {
        auto prepared = context->pendingOutputs.get();
        if (IsStandardPrivateOutput(outputDesc))
            for (uint32_t i = 0; i < frameCount; ++i)
                context->outputs[i] = std::move(prepared[i]);
    }

	for (uint32_t i = 0; i < frameCount; i++)
	{
		if (!context->outputs[i])
			context->outputs[i] = CreateTexture(device.Get(), outputDesc, OutputState, L"dlssg-to-xefg output");

		if (!context->outputs[i])
		{
			acoReason = "Could not allocate an interpolation output.";
			return InterpolateResult::Failed;
		}
	}

	auto fill = [this](const Frame& frame, xefgd_frame_t& out)
		{
			out = frame.data;
			out.backBuffer.pResource = frame.backbuffer.Get();
			out.depth.pResource = frame.depth.Get();
			out.motionVectors.pResource = frame.mvecs.Get();
			out.hudlessColor.pResource = frame.hudless.Get();
		};

	xefgd_exec_params_t params{};
	fill(context->frames[context->current ^ 1], params.prev);
	fill(context->frames[context->current], params.next);

	// XeFG wants the same array for every frame of a pair
	static_assert(sizeof(ComPtr<ID3D12Resource>) == sizeof(ID3D12Resource*));
	params.ppOutputs = reinterpret_cast<ID3D12Resource* const*>(context->outputs);
	params.pOutputBases = context->outputBases;
	params.numInterpolatedFrames = (uint8_t)frameCount;
	params.uiCompositionEnabled = settings.uiMode != XEFGD_UI_MODE_AUTO;

	// Frame 1 runs the per pair work and generates its frame, the rest only generate theirs
	params.firstFrameIndex = frameIndex - 1;
	params.frameCount = 1;

	// The network port records its own kernels for the parts of XeFG's network it has, and scales the flows of the
	// default network to a chosen time
	const bool scaleFlows = settings.model == XeFGModel;

	// XeFG's own times above 4X (fifths and sixths) are as much outside what its flow nets place well as a chosen one,
	// computed the way XeFG does. At 3X and 4X the tab's switch decides: XeFG's own times, or 0.5 as well. Wherever the
	// nets run at 0.5 the generated frames of a pair share them
	constexpr uint32_t XeFGOwnFrames = 3;
	const bool ownTimes = time <= 0.0f && frameCount <= XeFGOwnFrames;
	const bool middle = !ownTimes || (frameCount > 1 && timedShare);
	const float flowTime = !middle ? 0.0f : time > 0.0f ? time : (float)frameIndex * (1.0f / (float)(frameCount + 1));

	// This XeFG build consumes only RGB from the third reprojection surface.
	const auto& sdk = XeFG::Library();
	auto mark = NetworkPort::ColorMark::None;
	if (settings.format == DXGI_FORMAT_R10G10B10A2_UNORM &&
		sdk.knownBuild && sdk.major == 1 && sdk.minor == 3 && sdk.patch == 1)
		mark = context->frames[0].cameraR10 && context->frames[1].cameraR10 ?
			NetworkPort::ColorMark::WithCamera : NetworkPort::ColorMark::Reprojected;
	auto fullInput = [](const xefgd_resource_t& r, uint32_t w, uint32_t h) {
		return r.base.x == 0 && r.base.y == 0 && r.size.x == w && r.size.y == h;
	};
	const bool dedicatedAco = settings.dedicatedAco;
	const auto w = settings.width, h = settings.height;
	const auto rw = params.next.depth.size.x, rh = params.next.depth.size.y;
	const bool tenBit = settings.format == DXGI_FORMAT_R10G10B10A2_UNORM;
	const bool eightBit = settings.format == DXGI_FORMAT_R8G8B8A8_UNORM || settings.format == DXGI_FORMAT_B8G8R8A8_UNORM;
	const bool uhd = w == 3840 && h == 2160;
	const bool supportedOutput = SupportedAcoOutput(w, h);
	// The generic XeFG image kernels read each frame's render extent from constants.
	// Use the active rectangles, including odd sizes, independently of allocation padding.
	auto scaled = [&](uint32_t x, uint32_t y) {
		return x >= w / 3 && y >= h / 3 && x < w && y < h;
	};
	auto fits = [](const xefgd_resource_t& r) {
		if (!r.pResource) return false;
		const auto desc = r.pResource->GetDesc();
		return uint64_t(r.base.x) + r.size.x <= desc.Width && uint64_t(r.base.y) + r.size.y <= desc.Height;
	};
	auto supportedFrame = [&](const xefgd_frame_t& f) {
		const auto& depth = f.depth;
		const auto& mv = f.motionVectors;
		if (!supportedOutput || !fullInput(f.backBuffer, w, h) || !fits(f.backBuffer) || !scaled(depth.size.x, depth.size.y) ||
			depth.size.x != mv.size.x || depth.size.y != mv.size.y ||
			depth.base.x != mv.base.x || depth.base.y != mv.base.y || !fits(depth) || !fits(mv))
			return false;
		if (!depth.base.x && !depth.base.y) return true;
		return uhd && tenBit && depth.size.x == 2227 && depth.size.y == 1253;
	};
	const bool prevSupported = supportedFrame(params.prev), nextSupported = supportedFrame(params.next);
	const bool inverted = settings.initFlags == XEFGD_INIT_FLAG_INVERTED_DEPTH;
	const bool supportedCount = frameCount >= 1 && frameCount <= MaxFrames;
	const bool jittered = settings.initFlags == (XEFGD_INIT_FLAG_INVERTED_DEPTH | XEFGD_INIT_FLAG_JITTERED_MV);
	const bool autoUi = settings.uiMode == XEFGD_UI_MODE_AUTO;
	const bool hudless = settings.uiMode == XEFGD_UI_MODE_BACKBUFFER_HUDLESS &&
		fullInput(params.prev.hudlessColor, w, h) && fullInput(params.next.hudlessColor, w, h) &&
		fits(params.prev.hudlessColor) && fits(params.next.hudlessColor);
	const bool supportedMode = supportedCount && (autoUi || hudless) &&
		(inverted || (tenBit && (jittered || (autoUi && settings.initFlags == 0))));
	// Native-resolution motion vectors select a different XeFG feature shader.
	const auto prevSize = params.prev.depth.size;
	const bool native = (rw == w && rh == h) || (prevSize.x == w && prevSize.y == h);
	// Offline A/B check for Navi 31. This can only disable image kernels.
	static const bool networkOnly = [] {
		wchar_t value[2]{};
		return GetEnvironmentVariableW(L"DLSSG_TO_XEFG_NAVI31_NETWORK_ONLY", value, 2) == 1 && value[0] == L'1';
	}();
	const bool navi31 = NetworkPort::ReducedAcoSet(acoDevice.expected);
	const char* imageReason = navi31 && networkOnly ? "Navi 31 network-only diagnostic enabled." :
		!sdk.knownBuild || sdk.major != 1 || sdk.minor != 3 || sdk.patch != 1 ?
		"Image kernels require a recognized XeFG 1.3.1 build." :
		!tenBit && !eightBit ? "No image kernels for this output format." :
		TypedFormat(params.prev.backBuffer.pResource->GetDesc().Format) != settings.format ||
		TypedFormat(params.next.backBuffer.pResource->GetDesc().Format) != settings.format ? "Input and output formats differ." :
		debugLines ? "XeFG debug lines are enabled." :
		context->frames[0].halved || context->frames[1].halved ? "Half-resolution input conversion is active." :
		native ? "Native-resolution motion vectors use a different XeFG feature shader." :
		!supportedOutput ? "Unsupported output resolution." :
		!scaled(rw, rh) || !scaled(prevSize.x, prevSize.y) ? "Unsupported depth / motion-vector scale." :
		!prevSupported || !nextSupported ? "Unsupported offsets, bounds or mismatched input rectangles." :
		settings.uiMode == XEFGD_UI_MODE_BACKBUFFER_HUDLESS && !hudless ? "Both HUDless inputs must cover the full output." :
		!supportedMode ? "Unsupported UI, depth or motion-vector flags." :
		nullptr;
	if (dedicatedAco)
		acoReason = imageReason;
	const bool nativeImages = !imageReason && settings.model == XeFGModel;
	if (!NetworkPort::Begin(cmdList, portPath, scaleFlows ? flowTime : 0.0f, dedicatedAco,
		{ scaleFlows && frameCount > 1 ? context.get() : nullptr, frameIndex == 1 },
		context->frames[context->current].padSplat, mark, nativeImages, params.next.backBuffer.pResource,
		context->outputs[frameIndex-1].Get()))
	{
		aco = NetworkPort::AcoStatus::Failed;
		acoReason = portPath != WaveMatrix::Path::AmdIntrinsics ?
			"The selected backend requires Network port and AMD intrinsics." : "Could not start ACO recording.";
		context->pairValid = false;
		return InterpolateResult::Failed;
	}
	const bool canRedirect = distinct &&
		supplied.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && supplied.Format == settings.format &&
		supplied.Width == settings.width && supplied.Height == settings.height &&
		supplied.DepthOrArraySize == 1 && supplied.MipLevels == 1 && supplied.SampleDesc.Count == 1 &&
		(supplied.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
	// Navi 31 can redirect a full final compose only. Keep the SDK's private
	// output array available for scene cuts, missing views and incompatible phases.
	const bool useOutputHooks = settings.outputHooks && nativeImages;
	// Fusion can write to the SDK's private target without reserving direct-output views.
	// At 2x there is one phase. Keep the same timing and share-option gate as
	// the other multipliers, even though there is no later phase to reuse flow.
	const bool defaultTiming = supportedCount && timedShare && time == 0.0f;
	// The original QHD 4x path also supports unshared flow and custom timing.
	const bool qhdTail = w == 2560 && h == 1440 && (frameCount == 3 || defaultTiming) && tenBit && inverted &&
		rw == 1706 && rh == 960 && prevSize.x == rw && prevSize.y == rh;
	const bool cellTail = !navi31 && frameCount == 3 && timedShare && time == 0.0f &&
		inverted && tenBit && prevSize.x == rw && prevSize.y == rh &&
		((w == 3440 && h == 1440 && rw == 2293 && rh == 960));
	const bool fuseTail = (navi31 ? settings.navi31TailFusion && nativeImages : (uhd || qhdTail || cellTail) && useOutputHooks) &&
		settings.uiMode == XEFGD_UI_MODE_AUTO && mark == NetworkPort::ColorMark::WithCamera && !debugLines;
	DirectOutput::Scope direct(useOutputHooks || fuseTail, useOutputHooks && canRedirect ? output : nullptr);
	direct.fuseTail = fuseTail;
	direct.cellTailWidth = fuseTail && cellTail ? w : 0;
	// Keep the single-phase UHD path on 758. E96 did not confirm its async gain.
	direct.pairProjection = fuseTail && uhd && !navi31 && frameCount > 1 && defaultTiming &&
		inverted && tenBit && rw == 2560 && rh == 1440 && prevSize.x == rw && prevSize.y == rh;
	direct.outputIndex = frameIndex - 1;
	if (frameIndex == 1 && mark == NetworkPort::ColorMark::WithCamera && useOutputHooks && !navi31)
	{
		direct.previousLuma = &context->frames[context->current ^ 1].luma;
		direct.currentLuma = &context->frames[context->current].luma;
	}
	const auto describe = [](const xefgd_resource_t& t) {
        if (!t.pResource) return std::string("absent");
        auto desc = t.pResource->GetDesc();
        return std::format("{}x{} fmt{} rect {},{}+{}x{}", desc.Width, desc.Height, UINT(desc.Format),
            t.base.x, t.base.y, t.size.x, t.size.y);
    };
    const auto& prev = context->frames[context->current ^ 1];
    const auto& next = context->frames[context->current];
    auto route = std::format("dedicated={} nativeImages={} prevSupported={} nextSupported={} prevCameraR10={} nextCameraR10={} prevHalf={} nextHalf={} distinct={} output={}x{} fmt{} flags{:X} scope={} fuseEligible={} debug={}",
        dedicatedAco, dedicatedAco && nativeImages, prevSupported, nextSupported, prev.cameraR10, next.cameraR10, prev.halved, next.halved,
        distinct, supplied.Width, supplied.Height, UINT(supplied.Format), UINT(supplied.Flags), DirectOutput::Scope::current == &direct,
        direct.fuseTail, debugLines);
	if (acoReason) route += std::format(" reason={}", acoReason);
    auto &last = context->lastRoute[frameIndex-1];
    const auto detail = [&](const char* reason) {
        Log::Info("YYSLS-DIAG {} phase={}/{} {} prev[bb {} depth {} mv {}] next[bb {} depth {} mv {}] prevFwd=({},{},{}) nextFwd=({},{},{}) reset={}/{} motionScalePrev=({},{}) motionScaleNext=({},{}) jitterPrev=({},{}) jitterNext=({},{})",
            reason, frameIndex, frameCount, route, describe(params.prev.backBuffer), describe(params.prev.depth), describe(params.prev.motionVectors),
            describe(params.next.backBuffer), describe(params.next.depth), describe(params.next.motionVectors),
            params.prev.viewMatrix[2],params.prev.viewMatrix[6],params.prev.viewMatrix[10],
            params.next.viewMatrix[2],params.next.viewMatrix[6],params.next.viewMatrix[10],params.prev.resetHistory,params.next.resetHistory,
            params.prev.motionVectorScale[0],params.prev.motionVectorScale[1],params.next.motionVectorScale[0],params.next.motionVectorScale[1],
            params.prev.jitterOffset[0],params.prev.jitterOffset[1],params.next.jitterOffset[0],params.next.jitterOffset[1]);
    };
    if ((last != route || (frameIndex==1 && !context->loggedRoutes)) && context->loggedRoutes < 48) {
        last = route; ++context->loggedRoutes; detail("route");
    }
    auto result = XeFG::Execute(context->handle, cmdList, params, time);
	aco = NetworkPort::End(result == XEFGD_RESULT_SUCCESS, frameIndex, frameCount, phaseInfo);
	phaseInfo.direct = direct.written;
	if (aco == NetworkPort::AcoStatus::Dedicated && useOutputHooks && !direct.written)
		acoReason = !canRedirect ? "Output cannot be used as a direct UAV." : "No direct output view available. Using a copy.";
	if (aco == NetworkPort::AcoStatus::NetworkOnly && !acoReason)
		acoReason = "Could not verify every image pass for this phase.";
    if (aco == NetworkPort::AcoStatus::Failed) {
        Log::Info("YYSLS-DIAG failed-evaluate SDK result={} nativeStatus={} internalTarget={} directWritten={}", int(result), int(aco), !distinct, direct.written);
        detail("failed-phase");
    }
	if (result != XEFGD_RESULT_SUCCESS || aco == NetworkPort::AcoStatus::Failed)
		for (auto& frame : context->frames)
			frame.luma.ready = false;

	if (aco == NetworkPort::AcoStatus::Failed)
	{
		acoReason = "Could not record all required ACO stages. Check the plugin log.";
		context->pairValid = false;
		return InterpolateResult::Failed;
	}

	if (result == XEFGD_RESULT_SUCCESS)
		return direct.written ? InterpolateResult::Direct : InterpolateResult::Interpolated;

	if (result > 0)
	{
		// Warnings, like prev and next areas differing after a dynamic resolution change
		acoReason = "XeFG skipped this frame after an input change or warning.";
		Log::Debug("XeFG Execute warning: {}, frame {}/{}", result, frameIndex, frameCount);
		return InterpolateResult::Skipped;
	}

	acoReason = "XeFG execution failed. Check the plugin log.";
	Log::Error("XeFG Execute error: {}, frame {}/{}", result, frameIndex, frameCount);
	context->pairValid = false;
	return InterpolateResult::Failed;
}

#ifdef FSR_FIELDS_PREVIEW
#include "FsrFieldsPreview.inl"
#endif
NGXResult FrameGenerator::Evaluate(ID3D12GraphicsCommandList* cmdList, const NGXParameter& params)
{
	auto backbuffer = params.GetOr<ID3D12Resource*>("DLSSG.Backbuffer", nullptr);
	auto output = params.GetOr<ID3D12Resource*>("DLSSG.OutputInterpolated", nullptr);
	auto outputReal = params.GetOr<ID3D12Resource*>("DLSSG.OutputReal", nullptr);

	// FrameInterpolation.InterpolationTime in (0, 1) places the generated frame instead of
	// MultiFrameIndex / (MultiFrameCount + 1), like DLSS Enabler. 0 or nothing is the default without a word
	float time = params.GetOr("FrameInterpolation.InterpolationTime", 0.0f);
	static bool loggedTime = false;
	static bool loggedOutside = false;

	if (time > 0.0f && time < 1.0f && XeFG::SupportsTime())
	{
		if (!std::exchange(loggedTime, true))
			Log::Info("FrameInterpolation.InterpolationTime override active (first value {})", time);
	}
	else
	{
		if (time != 0.0f && !std::exchange(loggedOutside, true))
		{
			Log::Warn("FrameInterpolation.InterpolationTime = {} {}, using the default MultiFrameIndex / "
				"(MultiFrameCount + 1)", time, XeFG::SupportsTime() ? "is outside (0;1)" : "isn't supported");
		}

		time = 0.0f;
	}

	if (!backbuffer || !output)
	{
		Plugin::Report({});
		Log::Error("Missing backbuffer or output");
		return NGX_FAIL_INVALID_PARAMETER;
	}

	if (params.GetOr<uint32_t>("DLSSG.MultiFrameIndex", 1) <= 1)
		Timing::RealFrame();

	// Everything recorded from here on, whichever way out
	struct Timed
	{
		GpuTimer& timer;
		ID3D12GraphicsCommandList* list;
		~Timed() { timer.End(list); }
	} timed{ timer, cmdList };
	timer.Begin(device.Get(), cmdList);

	auto copyReal = [&] {
		if (outputReal)
			Copy(cmdList, outputReal, OutputState, backbuffer, BackbufferState);
	};

	if (!params.GetOr<uint32_t>("DLSSG.EnableInterp", 1))
	{
#ifdef FSR_FIELDS_PREVIEW
		previewReset = true;
		previewBatch = false;
#endif
		copyReal();
		if (context)
			context->pairValid = false;
		Timing::ResetWindow(true);
		Plugin::Report({});
		return NGX_SUCCESS;
	}

	if (!params.GetOr<ID3D12Resource*>("DLSSG.Depth", nullptr) ||
		!params.GetOr<ID3D12Resource*>("DLSSG.MVecs", nullptr))
	{
		copyReal();
		Plugin::Report({});
		Log::Error("Missing depth or motion vectors");
		return NGX_FAIL_INVALID_PARAMETER;
	}

	// 1 based index of the generated frame and the number of generated frames between two real frames
	const uint32_t frameCount = std::clamp(params.GetOr<uint32_t>("DLSSG.MultiFrameCount", 1), 1u, MaxFrames);
	const uint32_t frameIndex = std::clamp(params.GetOr<uint32_t>("DLSSG.MultiFrameIndex", 1), 1u, frameCount);

#ifdef FSR_FIELDS_PREVIEW
	if (TryPreview(cmdList, params, frameIndex, frameCount))
		return NGX_SUCCESS;
#endif
	if (frameIndex == 1)
	{
		aco = NetworkPort::AcoStatus::Waiting;
		CaptureRealFrame(cmdList, params, outputReal);
	}
	else if (!settings.dedicatedAco || outputReal != output || output == backbuffer)
		copyReal();

	// Only the ordinary backend uses the async worker. Its progress bar belongs to that backend's frames.
	const auto progress = settings.dedicatedAco ? NetworkPort::KernelProgress{} : NetworkPort::Progress();
	if (outputReal)
		DrawProgressBar(cmdList, outputReal, progress.done, progress.total);

	const auto result = Interpolate(cmdList, output, output != backbuffer, frameIndex, frameCount, time);
	Plugin::Status status{ settings.width, settings.height, frameCount,
		settings.uiMode != XEFGD_UI_MODE_AUTO, settings.model == XeFGXmxModel, settings.waveMatrix, context == nullptr,
		settings.format == DXGI_FORMAT_R16G16B16A16_FLOAT, aco, acoReason, phaseInfo, frameIndex,
		result == InterpolateResult::Failed };
#ifdef FSR_FIELDS_PREVIEW
	status.manualXe = previewManualXe;
#endif
	Plugin::Report(status);

	// Without a usable pair (first frame, reset) the real frame is shown again, that's not an error
	if (result == InterpolateResult::Interpolated)
		Copy(cmdList, output, OutputState, context->outputs[frameIndex - 1].Get(), OutputState);
	else if (result != InterpolateResult::Direct)
		Copy(cmdList, output, OutputState, backbuffer, BackbufferState);

	if (outputReal)
		DrawProgressBar(cmdList, output, progress.done, progress.total);

	return result == InterpolateResult::Failed ? NGX_FAIL : NGX_SUCCESS;
}
