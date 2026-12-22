#pragma once

#include "DirectOutput.h"
#include "NGX.h"
#include "NetworkPort.h"
#include "Timing.h"
#include "XeFG.h"

#include <wrl/client.h>

#include <future>
#include <memory>
#include <array>
#include <string>

using Microsoft::WRL::ComPtr;

// One DLSSG feature instance, driving one XeFG context
class FrameGenerator
{
public:
	// 6x
	static constexpr uint32_t MaxFrames = 5;

	explicit FrameGenerator(ID3D12Device* device) : device(device), acoDevice(NetworkPort::AcoDevice(device)) {}

	// Called once per generated frame, DLSSG.MultiFrameIndex 1 starts a new real frame
	NGXResult Evaluate(ID3D12GraphicsCommandList* cmdList, const NGXParameter& params);

private:
#ifdef FSR_FIELDS_PREVIEW
	struct Preview;
	std::shared_ptr<Preview> preview;
	bool previewDisabled = false, previewBatch = false, previewReset = true;
	bool previewManualXe = false, previewXeReset = false;
	bool TryPreview(ID3D12GraphicsCommandList*, const NGXParameter&, unsigned, unsigned);
#endif
	// What the context was created for, it's recreated when any of it changes
	struct Settings
	{
		uint32_t width = 0;
		uint32_t height = 0;
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
		uint32_t initFlags = 0;
		uint32_t uiMode = XEFGD_UI_MODE_AUTO;
		int32_t model = 0;
		bool dedicatedAco = false;
		bool navi31TailFusion = false;
		bool outputHooks = false; // Latched for the whole context, including heap creation.
		WaveMatrix::Path waveMatrix = WaveMatrix::Path::None; // int8 wave matrices for the default network

		bool operator==(const Settings&) const = default;
	};

	// Copies of a real frame's inputs, XeFG reads them after the game moved on
	struct Frame
	{
		ComPtr<ID3D12Resource> backbuffer;
		ComPtr<ID3D12Resource> hudless;
		ComPtr<ID3D12Resource> depth;
		ComPtr<ID3D12Resource> mvecs;
		DirectOutput::LumaCache luma;
		xefgd_frame_t data{};
		bool valid = false;
		bool cameraR10 = false;
		bool halved = false;    // depth and mvecs are half-size ones CaptureHalf wrote
		bool padSplat = false;  // XeFG's motion vector splat is recorded as the dll's padded one
	};

	struct Context
	{
		xefgd_handle_t handle = nullptr;
		using Outputs = std::array<ComPtr<ID3D12Resource>, MaxFrames>;
		std::future<Outputs> pendingOutputs;
		ComPtr<ID3D12Resource> outputs[MaxFrames];
		xefgd_2d_t outputBases[MaxFrames]{};

		// Ping-ponged between the previous and the current real frame
		Frame frames[2];
		uint32_t current = 0;

		// The previous and the current real frame can be interpolated
		bool pairValid = false;
		std::array<std::string, MaxFrames> lastRoute{};
		unsigned loggedRoutes = 0;

		~Context();
	};

	enum class InterpolateResult
	{
		Interpolated,
		Direct,
		Skipped, // no usable pair, the real frame is shown instead
		Failed,
	};

	// The pass that halves depth and motion vectors (shaders/HalfInputs.hlsl), created at its first use
	struct HalfPass
	{
		// Descriptor sets handed out in turn: command lists recorded a few frames back still use theirs
		static constexpr uint32_t Sets = 16;

		ComPtr<ID3D12RootSignature> rootSignature;
		ComPtr<ID3D12PipelineState> pipeline;
		ComPtr<ID3D12DescriptorHeap> heap;
		uint32_t next = 0;
		bool failed = false;
	};

	// Progress of the network port's kernels in the real and generated frames, see DrawProgressBar
	struct Bar
	{
		ComPtr<ID3D12Resource> strip; // the filled half on top of the empty one, in the outputs' format
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
		uint32_t width = 0;
		uint32_t thickness = 0;
	};

	bool CreateContext(uint32_t count);
	void DrawProgressBar(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* target, uint32_t done, uint32_t total);
	void CaptureRealFrame(ID3D12GraphicsCommandList* cmdList, const NGXParameter& params, ID3D12Resource* outputReal);
	bool HalfUsable(ID3D12Resource* depth, ID3D12Resource* mvecs, const xefgd_frame_t& data) const;
	bool CaptureHalf(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* depth, ID3D12Resource* mvecs, bool depthInverted,
		Frame& frame);
	InterpolateResult Interpolate(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* output, bool distinct,
		uint32_t frameIndex, uint32_t frameCount, float time);

	ComPtr<ID3D12Device> device;
	NetworkPort::AcoDeviceInfo acoDevice;
	// Latched with the real input frame so every phase of a batch records the same backend.
	WaveMatrix::Path portPath = WaveMatrix::Path::None;
	const char* acoReason = nullptr;
	NetworkPort::PhaseInfo phaseInfo;
	uint32_t timedCount = 0;
	bool timedShare = false, timedHalf = false, timedPort = false;
	bool debugLines = false;
	Settings settings;
	std::shared_ptr<Context> context;
	Bar bar;
	NetworkPort::AcoStatus aco = NetworkPort::AcoStatus::Waiting;
	HalfPass halfPass;
	GpuTimer timer;
	bool createFailed = false; // retried when the settings change
};
