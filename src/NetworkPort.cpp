#include "NativeAcoImageIds.h"
#include "DirectOutput.h"
#include "NetworkPort.h"
#include "D3D12OnVk.h"
#include "D3D12Vtables.h"
#ifdef XEFG_NATIVE_ACO
#include "NativeAcoTest.h"
#endif
#include "Log.h"
#include "Util.h"
#include "shaders/PortCoarse.h"
#include "shaders/PortCoop.h"
#include "shaders/PortCoopRdna3.h"
#include "shaders/PortConvAgs.h"
#include "shaders/PortConvLinAlg.h"
#include "shaders/PortConvLinAlgK32.h"
#include "shaders/PortConvLinAlgK32Rtx50.h"
#include "shaders/PortConvRdna3.h"
#include "shaders/PortDot.h"
#include "shaders/PortDotDxil.h"
#include "shaders/PortRefine.h"
#include "shaders/PortRefineDot.h"
#include "shaders/PortRefineLinAlg.h"
#include "shaders/PortRefineRdna3.h"
#include "shaders/PortUNetAgs.h"
#include "shaders/PortUNetLinAlg.h"
#include "shaders/PortUNetLinAlgK32.h"
#include "shaders/PortUNetLinAlgK32Rtx50.h"
#include "shaders/PortUNetRdna3.h"
#ifdef WMMA_EMULATION
#include "shaders/PortConvLinAlgK32Emu.h"
#include "shaders/PortConvLinAlgK32EmuRtx50.h"
#include "shaders/PortUNetLinAlgK32EmuRtx50.h"
#include "shaders/PortLinAlgK32Emu.h"
#include "shaders/PortUNetLinAlgK32Emu.h"
#include "shaders/PortCoopRdna3Emu.h"
#include "shaders/PortConvRdna3Emu.h"
#include "shaders/PortRefineRdna3Emu.h"
#include "shaders/PortUNetRdna3Emu.h"
#endif
#include "shaders/PortUNetUp.h"
#include "shaders/XeFGFlowUp.h"
#include "shaders/XeFGSplatPadded.h"

#include <Windows.h>
#include <wrl/client.h>
#ifdef XEFG_NATIVE_ACO
#include <wrl/implements.h>
#include <memory>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <format>
#include <initializer_list>
#include <map>
#include <mutex>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;
enum class TensorOrder { Planar, ChannelRow, ChannelTile };
#ifdef XEFG_LAYER_PROBE
#include "../experiments/native-aco/LayerProbe.h"
#else
#define PROBE_BEGIN(...)
#define PROBE_END(...)
#define PROBE_COUNT_BEGIN(...)
#define PROBE_COUNT_END(...)
#define PROBE_TENSOR_IF(...)
#define PROBE_TENSOR(...)
#endif
using Path = WaveMatrix::Path;

namespace
{
	// XeFG 1.3.4's shaders the port replaces, by size and FNV-1a 64 hash of the whole blob. The flow nets' shaders come
	// in two sets, XeFG creates one by the DXGI adapter's vendor (AMD, any other): same dispatches, bindings, constants
	// and weights, and the same outputs, only the shader code differs. The heads and the U-Net's are the same blobs in
	// both. The size comments are those of the AMD set
	enum class Layer : uint8_t
	{
		CoarseIn,    // 6468
		CoarseDown,  // 11764
		CoarseConv,  // 12068
		CoarseHead,  // 6972
		RefineIn,    // 16432
		RefineDown,  // 20336
		RefineConv,  // 20832
		RefineHead,  // 5860
		UNet0,       // 47728, the fusion U-Net's layers in XeFG's order (35852 is layers 9 and 11)
		UNet1,       // 53304
		UNet2,       // 54196
		UNet3,       // 54224
		UNet4,       // 56256
		UNet5,       // 57376
		UNet6,       // 56280
		UNet7,       // 57372
		UNet8,       // 35316
		UNet9,       // 35852
		UNet10,      // 28764
		FlowUp,      // 3892
		Compose,     // 6108
		FeaturePack, // 42068
		SdkImage,
	};

	struct Known
	{
		size_t size;
		uint64_t hash;
		Layer layer;
		uint32_t clamp; // of the sums before requantizing
		WORD sdkElf = 0;
	};

	constexpr Known KnownShaders[] = {
		{42068, 0x650b97d5a03a5927ULL, Layer::FeaturePack, 0, ID_ACO_FEATURE},
		{6108, 0x1213971ea7ad8726ULL, Layer::Compose, 0, ID_ACO_COMPOSE},
#ifdef XEFG_NATIVE_ACO
		{ 42068, 0xeb22e9f2b50412adULL, Layer::SdkImage, 0, ID_ACO_FEATURE_FORWARD },
		{ 42492, 0xfdf4f4f4df41139cULL, Layer::SdkImage, 0, ID_ACO_FEATURE_JITTER },
		{ 41888, 0x0e500914f10bb805ULL, Layer::SdkImage, 0, ID_ACO_FEATURE_8BIT },
		{ 6032, 0xd18d9634b80ffd65ULL, Layer::SdkImage, 0, ID_ACO_COMPOSE_8BIT },
		{ 7296, 0x8b8d4e8a62c9a4c5ULL, Layer::SdkImage, 0, ID_ACO_LUMA },
		{ 3916, 0xcaeef87fbb7e0959ULL, Layer::SdkImage, 0, ID_ACO_SDK_7424 },
		{ 3832, 0x651fedbd5c1b1bdbULL, Layer::SdkImage, 0, ID_ACO_SDK_7481 },
		{ 3216, 0x282eb50221c695ebULL, Layer::SdkImage, 0, ID_ACO_SDK_7467 },
		{ 4004, 0x93ba36c35641a467ULL, Layer::SdkImage, 0, ID_ACO_SDK_7456 },
#endif
		{ 6468, 0x021b07c6f988f1b3, Layer::CoarseIn, 65536 },
		{ 11764, 0xd4442f2667a7866c, Layer::CoarseDown, 131072 },
		{ 12068, 0x1f938761d8d596fb, Layer::CoarseConv, 65536 },
		{ 12068, 0xff2addc12427364c, Layer::CoarseConv, 131072 },
		{ 6972, 0x230a9c2c11eaaf3e, Layer::CoarseHead, 131072 },
		{ 16432, 0x060fddff6d47a1b9, Layer::RefineIn, 131072 },
		{ 20336, 0x84c9f8bc7a65a6e8, Layer::RefineDown, 131072 },
		{ 20832, 0x8fa295ed29c0e8fe, Layer::RefineConv, 65536 },
		{ 20832, 0x4716f16ed792e49f, Layer::RefineConv, 131072 },
		{ 5860, 0x70ecb216a19116ad, Layer::RefineHead, 131072 },
		{ 7004, 0xba22b3367bf2b905, Layer::CoarseIn, 65536 },
		{ 13592, 0x2c92381e99dfe77d, Layer::CoarseDown, 131072 },
		{ 13704, 0x11e9e499a6cc469e, Layer::CoarseConv, 65536 },
		{ 13704, 0xf751af3965a7e809, Layer::CoarseConv, 131072 },
		{ 18264, 0x39a241b9b28c52e6, Layer::RefineIn, 131072 },
		{ 23508, 0xce3d0c05362738f7, Layer::RefineDown, 131072 },
		{ 23912, 0xadd67a1f7bdd508a, Layer::RefineConv, 65536 },
		{ 23912, 0xacdcb7bf292678d8, Layer::RefineConv, 131072 },
		{ 47728, 0xe1baf9b34c7b55d1, Layer::UNet0, 0 },
		{ 53304, 0xc186d009be4ccbd1, Layer::UNet1, 0 },
		{ 54196, 0x10c80c9b41dc5a1f, Layer::UNet2, 0 },
		{ 54224, 0x4aad591e03412844, Layer::UNet3, 0 },
		{ 56256, 0x48ee9d2890e51bd3, Layer::UNet4, 0 },
		{ 57376, 0x7f5d33a6c12587b0, Layer::UNet5, 0 },
		{ 56280, 0xa363875501e17d22, Layer::UNet6, 0 },
		{ 57372, 0x82deeaebb53c1497, Layer::UNet7, 0 },
		{ 35316, 0xcab87d4c156b9173, Layer::UNet8, 0 },
		{ 35852, 0x1f9af5ebb3b64e33, Layer::UNet9, 0 },
		{ 28764, 0xb162cac2c4a02dad, Layer::UNet10, 0 },
		{ 3892, 0x0b7ec63a601e6fc4, Layer::FlowUp, 0 },
	};

	// Where XeFG's root signature puts a register: root parameter and descriptor offset in its table
	struct Range
	{
		D3D12_DESCRIPTOR_RANGE_TYPE type;
		UINT base, count, space, offset;
	};

	struct Param
	{
		D3D12_ROOT_PARAMETER_TYPE type;
		UINT reg = 0, space = 0;
		std::vector<Range> ranges;
	};

	struct Shader
	{
		Layer layer;
		uint32_t clamp;
		WORD sdkElf;
		std::vector<Param> params;
		// Held so that no other pipeline gets its address while it's known (XeFG recreates its pipelines with its
		// context)
		ComPtr<ID3D12PipelineState> pso;
	};

	// A root argument as XeFG set it
	struct Arg
	{
		int type = -1; // unset slot, or a D3D12_ROOT_PARAMETER_TYPE
		uint64_t value = 0; // GPU descriptor handle or virtual address
		std::vector<uint32_t> constants;
	};

	// XeFG uses consecutive root parameter indices. Each dispatch snapshot owns
	// its arguments, including constants that later setters can partially update.
	struct RootArguments : std::vector<Arg>
	{
		Arg& Slot(UINT index)
		{
			if (size() <= index) resize(size_t(index) + 1);
			return (*this)[index];
		}
	};

	// One of XeFG's dispatches that wasn't recorded
	struct Capture
	{
		const Shader* shader = nullptr;
		ID3D12RootSignature* rootSignature = nullptr;
		ID3D12PipelineState* pso = nullptr;
		RootArguments args;
		UINT groups[3]{};
	};

	using NetworkPort::Parts;

	// The layers by part: coarse flow net, refinement flow net, fusion U-Net
	constexpr uint32_t PartOf(Layer layer)
	{
		return layer <= Layer::CoarseHead ? 0 : layer <= Layer::RefineHead ? 1 : 2;
	}
	constexpr const char* PathName(Path path)
	{
		return path == Path::LinAlg ? "LinAlg" : path == Path::CooperativeMatrix ? "cooperative matrices"
			: path == Path::DotProduct ? "int8 dot products" : "AMD intrinsics";
	}
	// The parts the port's kernels run on a path: every part on every path but None
	constexpr bool Ports(Path path, uint32_t)
	{
		return path != Path::None;
	}
	constexpr const char* PartNames[Parts] = { "coarse flow net", "refinement flow net", "fusion U-Net" };
	constexpr const char* LayerNames[] = { "CoarseIn", "CoarseDown", "CoarseConv", "CoarseHead", "RefineIn", "RefineDown",
		"RefineConv", "RefineHead", "UNet0", "UNet1", "UNet2", "UNet3", "UNet4", "UNet5", "UNet6", "UNet7", "UNet8", "UNet9",
		"UNet10", "FlowUp", "Compose", "FeaturePack", "SdkImage" };

	// Every compute pipeline XeFG created, by blob size and hash: what a part that didn't match should have found
	struct Seen
	{
		size_t size;
		uint64_t hash;
		bool known;
	};

	std::mutex lock;
	// Never destroyed, as the port below
	auto& shaders = *new std::unordered_map<ID3D12PipelineState*, Shader>;
	auto& seen = *new std::vector<Seen>;
	constexpr size_t MaxSeen = 512;
	std::atomic_bool off = false;

	// XeFG's motion vector splat (4000 bytes) and the dll's padded one for the same root signature, which takes its
	// place on a list while padSplat is set (shaders/XeFGSplatPadded.hlsl). splatLock is its own lock: the hook that
	// reads the pairs also runs for pipelines the port sets while it holds lock
	constexpr size_t SplatSize = 4000;
	constexpr uint64_t SplatHash = 0xde5e3e4d72bb12dc;
	struct Splat
	{
		ComPtr<ID3D12PipelineState> xefg, padded;
	};
	auto& splats = *new std::vector<Splat>;
	std::mutex splatLock;
	thread_local bool padSplat = false;

	// A part that didn't match runs XeFG's shaders for good, its dispatches aren't captured any more
	std::atomic_bool partOff[Parts];
	// A part whose dispatches the port's kernels took when XeFG last recorded it
	std::atomic_bool partPorted[Parts];

	// Command list methods, hooked process wide; they only do something on the list and thread XeFG records into
	using SetPipelineStateFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12PipelineState*);
	using SetRootSignatureFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12RootSignature*);
	using SetTableFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
	using SetConstantFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT);
	using SetConstantsFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, const void*, UINT);
	using SetViewFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
	using DispatchFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT);
	using BarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);

	// The original methods of each command list class XeFG has recorded into, by vtable. Entries are filled before
	// classCount covers them and never change after
	enum Method { SetPipelineState, SetRootSignature, SetTable, SetConstant, SetConstants, SetCbv, SetSrv, SetUav,
		Dispatch, Barrier, SetHeaps, ClearUint, CopyFull, IndirectCall, BundleCall, Methods };
	struct ListClass
	{
		void** vtable;
		void* original[Methods];
	};
	constexpr size_t MaxListClasses = 8;
	ListClass listClasses[MaxListClasses];
	std::atomic_size_t classCount = 0;

#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
	thread_local ID3D12GraphicsCommandList* auditList;
	thread_local ID3D12PipelineState* auditPipeline;
	thread_local unsigned auditPhase;

	void AuditDispatch(ID3D12GraphicsCommandList* list, UINT x, UINT y, UINT z)
	{
		if (list != auditList || (!LayerProbe::active && auditPhase > 3)) return;
		WORD resource = 0;
		UINT bytes = sizeof(resource);
		if (auditPipeline) auditPipeline->GetPrivateData(NativeAco::ImportedResource, &bytes, &resource);
		if (auditPhase <= 3)
			std::printf("physical-start,%u,%u,%u,%u,%u\n", auditPhase, resource, x, y, z);
		if (LayerProbe::active)
		{
			LayerProbe::Begin(list, "ELF", resource);
			auto& s = LayerProbe::spans.back();
			s.grid[0] = x; s.grid[1] = y; s.grid[2] = z;
		}
	}
#endif
	// Calls a list's original method, whichever class it is of
	template <class F, Method M> struct Original;
	template <class R, class... Args, Method M>
	struct Original<R(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, Args...), M>
	{
		using F = R(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, Args...);
		R operator()(ID3D12GraphicsCommandList* list, Args... args) const
		{
#ifdef XEFG_LAYER_PROBE
			if constexpr (M == Dispatch) TensorAudit::Groups(args...);
#endif
			auto vtable = *reinterpret_cast<void***>(list);
			const size_t count = classCount;
			size_t i = 0;
			while (i + 1 < count && listClasses[i].vtable != vtable)
				i++;
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
			if (LayerProbe::Physical())
			{
				if constexpr (M == SetPipelineState) ((auditPipeline = args), ...);
				if constexpr (M == Dispatch) AuditDispatch(list, args...);
			}
#endif
			reinterpret_cast<F>(listClasses[i].original[M])(list, args...);
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
			if constexpr (M == Dispatch)
				if (LayerProbe::Physical() && list == auditList) LayerProbe::End(list);
#endif
		}
	};

	constexpr Original<SetPipelineStateFn, SetPipelineState> setPipelineState;
	constexpr Original<SetRootSignatureFn, SetRootSignature> setRootSignature;
	constexpr Original<SetTableFn, SetTable> setTable;
	constexpr Original<SetConstantFn, SetConstant> setConstant;
	constexpr Original<SetConstantsFn, SetConstants> setConstants;
	constexpr Original<SetViewFn, SetCbv> setCbv;
	constexpr Original<SetViewFn, SetSrv> setSrv;
	constexpr Original<SetViewFn, SetUav> setUav;
	constexpr Original<DispatchFn, Dispatch> dispatch;
	constexpr Original<BarrierFn, Barrier> barrier;

	// The original tail can still be issued until its full-frame consumer is identified.
	struct CellTail
	{
		UINT width, height, renderWidth, renderHeight;
		WORD resource;
		const char* reason;
	};
	constexpr CellTail cellTails[] = {
		{ 3440, 1440, 2293, 960, ID_ACO_TAIL_COMPOSE_W3440, "fused-788-plain" },
	};

	struct PendingTail
	{
		UINT columns = 32;
		const CellTail* cell = nullptr;
		ID3D12PipelineState* pso = nullptr;
		ID3D12RootSignature* root = nullptr;
		ID3D12DescriptorHeap* heap = nullptr;
		D3D12_GPU_DESCRIPTOR_HANDLE skip{}, output{};
		std::array<UINT, 32> words{};
		std::array<UINT64, 3> addresses{};
		D3D12_RESOURCE_BARRIER transition{};
	};

	// What XeFG set on the list it records into, from Begin to End
	struct Recording
	{
		ID3D12GraphicsCommandList* list = nullptr;
		Path path = Path::None;
		float time = 0.0f;         // the frame's interpolation time when the flows are scaled to it, 0: XeFG's nets get it
		uint32_t retimed = 0;      // flow nets given 0.5 instead of time so far
		ID3D12RootSignature* rootSignature = nullptr;
		ID3D12PipelineState* pso = nullptr;
		const Shader* shader = nullptr;
		RootArguments args;
		std::vector<Capture> captured;
		bool strict = false, failed = false;
		NetworkPort::ColorMark colorMark = NetworkPort::ColorMark::None;
		bool nativeImages = false;
		bool recordedFeature = false, recordedCompose = false, fused = false;
		ID3D12DescriptorHeap* activeHeap = nullptr;
		bool pairProjection = false;
		UINT markedWidth = 0;
		UINT plainTailWidth = 0; // Full output width confirmed by the generic feature pass.
		PendingTail tail;
		D3D12_GPU_DESCRIPTOR_HANDLE camera[2]{};
		UINT cameraX = 0, cameraY = 0;
		UINT nativeParts = 0;
        ID3D12Resource* cutSource = nullptr;
        ID3D12Resource* cutTarget = nullptr;
        unsigned copies = 0;
        bool copiedFrame = false, indirectWork = false;
        UINT diagCalls = 0, diagUnknown = 0, diagPsoBinds = 0;
        UINT diagLayers = 0, diagFirstX = 0, diagFirstY = 0;
        WORD diagFeature = 0, diagCompose = 0, diagTail = 0;
        int diagPQ = -1;
        bool diagHeap = false;
        UINT diagMark = 0;
        const char* diagTailReason = "tail-not-reached";
        const char* diagReplay = nullptr;

		// Sharing the flow nets between the generated frames of a pair, see PairFlows
		const void* pair = nullptr;    // the pair's key, null: not shared
		bool reuse = false;            // the flow nets' dispatches are left out, XeFG's buffers hold the pair's flows
		bool between = false;          // inside the flow nets: after the coarse net's first dispatch, before the flow upsample
		bool left = false;             // the flow nets were left out in this evaluation
		bool scaled = false;           // the flow upsample got its scales
		uint32_t span = 0;             // dispatches of the flow nets: counted while they run, expected while left out
		std::vector<Capture> skipped;  // the dispatches left out so far, should XeFG record something else than expected
	};

	thread_local Recording* recording = nullptr;

	Recording* On(ID3D12GraphicsCommandList* list)
	{
		return recording && recording->list == list ? recording : nullptr;
	}

	// The port's kernels, buffers and repacked weights on one device
	constexpr uint32_t Layers = 9;      // XeFG's dispatches per ported flow net
	constexpr uint32_t UNetLayers = 12; // and of the U-Net

#ifdef XEFG_NATIVE_ACO
	struct TailVariant { WORD resource; UINT query, columns, rows=16; };
	constexpr TailVariant tailKernels[]={{630,920,16},{631,921,32},{634,940,16},{635,941,32},{638,970,32},{639,971,32},{640,980,32},
		{658,1120,32},{659,1121,32},{660,1122,32},{661,1130,32},{662,1131,32,8},{663,1132,32,8},{664,1140,32},{665,1141,32},{680,1210,32},{681,1220,32}};
#endif

	struct Kernel
	{
		ComPtr<ID3D12RootSignature> rootSignature;
		ComPtr<ID3D12PipelineState> pso;
#ifdef XEFG_NATIVE_ACO
		NativeAco::Pipeline pool, tail, conv, convWide, unet, misc, dedicated, stripe, alternate, channel, splitUp, splitConv;
		NativeAco::Pipeline refineRow, refineTile, rowFusedInt, rowFusedHalf, poolPairs;
		NativeAco::Pipeline doubleRows[2][2], refineInput[2][2], tailVariants[std::size(tailKernels)], columnLoad, columnPool, parityPool, directPool, columnDecoder, shiftDecoder, paddedDecoder, coarseBands, coarseScatter, coarseRows, imageRow, imagePair, coarseTwinsX, coarseTwinsY;
		UINT miscId = 0;
#endif
	};

	struct Tensor
	{
		ComPtr<ID3D12Resource> buffer;
		uint32_t width = 0, height = 0, channels = 0, padded = 0, rows = 0; // padded: WP, pixels per buffer row; rows
		                                                                // per channel block, halo included
		TensorOrder order = TensorOrder::Planar;
	};

	// Layers 0 and 1 have distinct shapes or a later residual consumer.
	// After layer 1, each hidden result is read only by the following layer.
	struct FlowTensors
	{
		Tensor* storage;
		bool reuse = false;
		Tensor& operator[](UINT layer) const
		{
			return storage[reuse && layer >= 2 ? 2 + layer % 2 : layer];
		}
	};

	// A ported part's repacked weights and params per layer and its tensors between the layers (ups: the U-Net's up
	// layers' inputs)
	struct Part
	{
		ComPtr<ID3D12Resource> weights[UNetLayers], params[UNetLayers];
		Tensor tensors[UNetLayers], ups[UNetLayers];
		bool repacked = false, logged = false;
		bool k32 = false; // the 3x3 convs' weights are repacked for 16x32x8 matrices (K32)
	};

	// The 3x3 convs (PortConv*.h)
	enum class ConvKind
	{
		In224,        // 12068
		Stride2In112, // 11764
		In64,         // 20832
		Stride2In32,  // 20336
	};

	struct Blob
	{
		const uint8_t* data;
		size_t size;
	};

	template <size_t N> constexpr Blob B(const uint8_t (&blob)[N]) { return { blob, N }; }

	// Whether the GPU's cooperative matrices have the layout the Vulkan kernels are written for, AMD's of RDNA4
	// (PortMatrixSelfTest.comp): asked once per device, in the game's command buffer, answered some frames later
	enum class MatrixTest { NotRun, Recorded, Passed, Failed };

	// Which of the two layouts the Vulkan kernels are built for the self-test found: an invocation's accumulator
	// elements in consecutive rows (RDNA4) or in every other row (RDNA3), see shaders/PortMatrix.glsl. Rdna3Emulated:
	// the RDNA3 kernels on a GPU with the other layout, which shuffles them the elements (dev builds,
	// DLSSG_TO_XEFG_COOP_RDNA3_EMU=1)
	enum class MatrixLayout { Rdna4, Rdna3, Rdna3Emulated };

	struct Port
	{
		ID3D12Device* device = nullptr;
		UINT increment = 0;
		std::map<const uint8_t*, Kernel> kernels; // the created ones, by blob
		ComPtr<ID3D12Resource> magic;             // the AMD intrinsics' UAV
		ComPtr<ID3D12Resource> matrixTestOut;     // the self-test's answer, mapped
		MatrixTest matrixTest = MatrixTest::NotRun;
		MatrixLayout matrixLayout = MatrixLayout::Rdna4;
		uint32_t matrixTestFrames = 0;            // recordings since the test's
		uint32_t dotTable = 0;                    // PortDotConvs' for the device's subgroup size: 0 for 32, 1 for 64
		bool dxilDots = false;                    // the dot product kernels are DXIL (PortDotDxil.h), not SPIR-V
		Part coarse, refine, unet;
#ifdef XEFG_NATIVE_ACO
		// Each physical layout keeps its own zero halo across mixed-arm submissions.
		Tensor refineRowTensors[8], refineTileTensors[8];
		Tensor coarsePitchTensors[3][4];
		std::array<ComPtr<ID3D12PipelineState>, ID_ACO_COMPOSE_8BIT - ID_ACO_LUMA + 1> sdkImages;
		ComPtr<ID3D12PipelineState> fullCameraCompose;
		ComPtr<ID3D12PipelineState> wideFeature, fullFrameFeature;
		NativeAco::Pipeline tailCompose, tailCompose1440;
		NativeAco::Pipeline pairFeature, pairTail, pairCompose;
		NativeAco::Pipeline cellCompose[std::size(cellTails)];
		bool triedPair = false;
		NativeAco::Pipeline flow;
		NativeAco::Pipeline flowCells, scatterClear, lumaSeed, lumaReuse;
		ComPtr<ID3D12PipelineState> imagePasses[ID_FEATURE_CAMERA_NEIGHBORHOOD_1440 - ID_FEATURE_PACK + 1];
#ifdef XEFG_LAYER_PROBE
		NativeAco::Pipeline edgeAudit;
#endif
		bool triedFlow = false;
#endif
		std::vector<ComPtr<ID3D12Resource>> retired; // tensors of other sizes, maybe still in flight
		bool failed = false;
	};

	// Never destroyed: at process exit the device may be gone before static destructors run
	Port& defaultPort = *new Port;
#ifdef XEFG_NATIVE_ACO
	// Keep both sets of tensors and pipelines alive across in-flight menu switches.
	Port& dedicatedPort = *new Port;
#endif
	ID3D12Device* portDevice = nullptr;

	Port& CurrentPort()
	{
#ifdef XEFG_NATIVE_ACO
		if (NativeAco::playerDedicated)
			return dedicatedPort;
#endif
		return defaultPort;
	}

	void ResetPorts(ID3D12Device* device)
	{
		defaultPort = Port{};
#ifdef XEFG_NATIVE_ACO
		dedicatedPort = Port{};
#endif
		portDevice = device;
	}

	uint64_t Fnv(const void* data, size_t size)
	{
		uint64_t hash = 0xCBF29CE484222325;
		for (size_t i = 0; i < size; i++)
			hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001B3;
		return hash;
	}

	ComPtr<ID3D12Resource> CreateBuffer(uint64_t size)
	{
		D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
		D3D12_RESOURCE_DESC desc{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 },
			D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS };
		ComPtr<ID3D12Resource> buffer;
		// Committed resources start zeroed: the tensors' halos stay zero, the kernels never write them
		if (FAILED(CurrentPort().device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
			nullptr, IID_PPV_ARGS(&buffer))))
			return nullptr;
		buffer->SetName(L"dlssg-to-xefg network port");
		return buffer;
	}

	// The kernels a part needs are created on a worker thread; until they're all there the part runs XeFG's own shaders
	struct Job
	{
		uint64_t generation;
		ComPtr<ID3D12Device> device;
		Blob blob;
	};

	struct Queue
	{
		std::mutex mutex; // never held together with lock the other way round: lock, then this
		std::condition_variable wake, idle;
		std::deque<Job> jobs;
		std::set<std::pair<uint64_t, const uint8_t*>> pending; // queued or being created, by generation and blob
		std::atomic_uint32_t total = 0, done = 0;              // of the work since the queue was last empty
		bool started = false;
		bool busy = false; // the worker holds a job
	};

	// Never destroyed, the worker waits on it for the life of the process
	Queue& queue = *new Queue;
	// Counts the port's devices: a job of an older one is dropped instead of written into the port
	std::atomic_uint64_t generation = 0;

	// Set while this thread creates one of the port's own pipelines, which OnPipeline then leaves alone
	thread_local bool creatingKernel = false;

#ifdef XEFG_NATIVE_ACO
	Blob ConvBlob(Path path, ConvKind kind, int sizeClass);
	Blob RefineInBlob();
#endif

	bool CreateKernel(const Job& job, Kernel& kernel)
	{
		const auto [data, size] = job.blob;
		// DXIL carries its root signature, the SPIR-V kernels' are apart
		Blob rootSignature = job.blob;
		const auto find = [&](std::span<const PortCoopKernel> kernels)
			{
				for (const auto& k : kernels)
					if (k.blob == data)
						rootSignature = { k.rootSignature, k.size };
			};
		find(PortCoopKernels);
		find(PortCoopRdna3Kernels);
		find(PortDotKernels);
#ifdef WMMA_EMULATION
		find(PortCoopRdna3EmuKernels);
#endif

		if (FAILED(job.device->CreateRootSignature(0, rootSignature.data, rootSignature.size,
			IID_PPV_ARGS(&kernel.rootSignature))))
			return false;

		D3D12_COMPUTE_PIPELINE_STATE_DESC desc{ kernel.rootSignature.Get(), { data, size } };
		creatingKernel = true;
		HRESULT result = job.device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&kernel.pso));
#ifdef XEFG_NATIVE_ACO
		if (SUCCEEDED(result))
		{
			auto load = [&](WORD id,UINT threads,NativeAco::Pipeline& destination) {
				if (!NativeAco::Needed(id)) return;
				destination=NativeAco::Import(job.device.Get(),id==412 || id==413 ? 411 : 501,id,threads,1);
				if (!destination.pso && NativeAco::Required(id))
				{
					Log::Error("Required native ACO pipeline {} unavailable",id);
					result=E_FAIL;
				}
			};
			const auto& layers = WaveMatrix::Layout() == WaveMatrix::AmdLayout::Rdna3 ?
				PortUNetRdna3Layers : PortUNetAgsLayers;
			const auto* refineInput = RefineInBlob().data;
			auto matchesLayer = [&](UINT i) {
				return std::ranges::any_of(layers, [&](const auto& size) { return size[i].blob == data; });
			};
			if (matchesLayer(0) || matchesLayer(1))
			{
				const bool image = matchesLayer(0);
				load(image?412:413,128,kernel.pool);
				load(image?502:503,128,kernel.dedicated);
				load(image?570:571,128,kernel.alternate);
				load(image?645:646,128,kernel.columnPool);
				load(image?672:673,128,kernel.parityPool);
				if (!image) load(676,128,kernel.directPool);
				if (image)
				{
					load(632,128,kernel.imageRow);
					load(633,128,kernel.imagePair);
				}
			}
			if (matchesLayer(11))
			{
				load(415,128,kernel.tail);
				load(508,128,kernel.dedicated);
				for (size_t i=0;i<std::size(tailKernels);++i)
					load(tailKernels[i].resource,128,kernel.tailVariants[i]);
			}
			const uint8_t* const misc[]={PortCoarseIn,PortCoarseHead,refineInput,PortRefineHead,nullptr,
				PortRepack6468,PortRepackConv,PortRepackParams,PortRepackHead,PortRepackHeadBias,
				PortRepack16432,PortRepackUNet,PortRepackUNetParams};
			for (UINT i=0;i<std::size(misc);++i)
				if (data==misc[i])
				{
					kernel.miscId=430+i;
					load(WORD(430+i),i==1?32:i==2?128:64,kernel.misc);
					load(WORD(i<4 ? 541+i : 525+i),i<4?128:64,kernel.dedicated);
				}
			if (data==PortRefineHead)
			{
				load(599,128,kernel.alternate);
				load(613,128,kernel.refineRow);
				load(617,128,kernel.refineTile);
				load(618,128,kernel.stripe);
				load(619,128,kernel.channel);
				load(622,128,kernel.rowFusedInt);
				load(623,128,kernel.rowFusedHalf);
			}
			if (data == refineInput)
			{
				load(610,128,kernel.refineRow);
				load(614,128,kernel.refineTile);
			}
			if (data==PortUNetUp) load(429,64,kernel.unet);
			for (const auto& size : layers)
				for (UINT i=2;i<=10;++i)
					if (size[i].blob==data)
					{
						load(WORD(418+i),128,kernel.unet);
						load(WORD(510+i),128,kernel.dedicated);
						if (i<=3)
						{
							load(WORD(570+i),128,kernel.alternate);
							load(WORD(622+i),128,kernel.poolPairs);
							load(WORD(645+i),128,kernel.columnPool);
							load(WORD(672+i),128,kernel.parityPool);
							load(WORD(675+i),128,kernel.directPool);
						}
						if (i>=4 && i%2==0)
						{
							load(WORD(560+i/2),128,kernel.stripe);
							load(WORD(641+(i-4)/2),128,kernel.columnLoad);
						}
						if (i==5 || i==7 || i==9)
						{
							load(WORD(566+(i-5)/2),128,kernel.stripe);
							load(WORD(604+(i-5)/2),128,kernel.channel);
							load(WORD(649+(i-5)/2),128,kernel.columnDecoder);
							load(WORD(666+(i-5)/2),128,kernel.shiftDecoder);
							load(WORD(669+(i-5)/2),128,kernel.paddedDecoder);
							if (i==5)
							{
								load(620,128,kernel.splitUp);
								load(621,128,kernel.splitConv);
							}
						}
					}
			// Match the same layout and size tables used to select the DXIL shaders.
			constexpr ConvKind kinds[]{ConvKind::Stride2In112, ConvKind::In224, ConvKind::Stride2In32, ConvKind::In64};
			constexpr WORD ids[]{505,504,506,507};
			for (UINT i=0;i<std::size(kinds);++i)
				if (std::ranges::any_of(std::array{0,1,2}, [&](int sizeClass) {
					return ConvBlob(Path::AmdIntrinsics, kinds[i], sizeClass).data == data;
				}))
				{
					load(WORD(416+i),128,kernel.conv);
					load(ids[i],128,kernel.dedicated);
					if (i>=2)
					{
						load(WORD(590+i),128,kernel.channel);
						load(WORD(609+i),128,kernel.refineRow);
						load(WORD(613+i),128,kernel.refineTile);
					}
					if (i==3)
						for (WORD pack=0;pack<2;++pack)
							for (WORD order=0;order<2;++order)
								load(WORD(626+2*pack+order),128,kernel.doubleRows[pack][order]);
					if (i==3)
						for (UINT method=0;method<2;++method)
							for (UINT row=0;row<2;++row)
								load(WORD(654+2*method+row),128,kernel.refineInput[method][row]);
					if (i==1)
					{
						load(652,128,kernel.coarseBands);
						load(679,128,kernel.coarseScatter);
						load(653,128,kernel.coarseRows);
						load(636,128,kernel.coarseTwinsX);
						load(637,128,kernel.coarseTwinsY);
					}
					if (i==1 || i==3) load(i==1?560:561,128,kernel.stripe);
					if (i==1 || i==3) load(i==1?443:444,128,kernel.convWide);
				}
		}
#endif
		creatingKernel = false;
		return SUCCEEDED(result);
	}

	void Work()
	{
		std::chrono::steady_clock::time_point started;
		uint32_t created = 0;

		for (;;)
		{
			Job job;
			{
				std::unique_lock guard(queue.mutex);
				queue.wake.wait(guard, [] { return !queue.jobs.empty(); });
				job = std::move(queue.jobs.front());
				queue.jobs.pop_front();
				queue.busy = true;
			}

			const bool stale = job.generation != generation;
			Kernel kernel;
			bool ok = true;
			if (!stale)
			{
				if (!created)
					started = std::chrono::steady_clock::now();
				ok = CreateKernel(job, kernel);
				created++;
			}

			{
				std::scoped_lock guard(lock);
				if (job.generation == generation)
				{
					if (ok)
						defaultPort.kernels[job.blob.data] = std::move(kernel);
					else
						defaultPort.failed = true;
				}
			}

			if (!ok && !stale)
				Log::Error("Network port: creating a kernel failed, XeFG's shaders run");

			// Nothing of the job's device is held once the worker is idle (Release waits for that)
			job.device.Reset();
			kernel = {};

			bool drained;
			{
				std::scoped_lock guard(queue.mutex);
				queue.pending.erase({ job.generation, job.blob.data });
				queue.done++;
				if (drained = queue.jobs.empty())
					queue.total = queue.done = 0;
				queue.busy = false;
			}
			queue.idle.notify_all();

			if (drained && created)
			{
				const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
				Log::Info("Network port: {} kernels created in {:.0f} ms", created, ms);
				created = 0;
			}
		}
	}

	// Queues the kernels that aren't queued yet, with lock held. False: no worker
	bool Enqueue(ID3D12Device* device, const std::vector<Blob>& blobs)
	{
		std::scoped_lock guard(queue.mutex);
		if (!queue.started)
		{
			try
			{
				std::thread(Work).detach();
			}
			catch (const std::exception&)
			{
				return false;
			}
			queue.started = true;
			// The worker runs dll code, which must stay mapped for as long as it does
			PinThisModule();
		}

		for (const auto& blob : blobs)
			if (queue.pending.insert({ generation, blob.data }).second)
			{
				queue.jobs.push_back({ generation, device, blob });
				queue.total++;
			}
		queue.wake.notify_one();
		return true;
	}

	// The kernels are all created. The ones that aren't are queued, with lock held
	bool Ready(ID3D12Device* device, const std::vector<Blob>& blobs)
	{
		auto& port = CurrentPort();
		std::vector<Blob> missing;
		for (const auto& blob : blobs)
			if (!port.kernels.contains(blob.data))
				missing.push_back(blob);

		if (missing.empty())
			return true;

#ifdef XEFG_NATIVE_ACO
		if (NativeAco::Configuration().test != NativeAco::Mode::Individual)
		{
			for (const auto& blob : missing)
			{
				Kernel kernel;
				if (!CreateKernel({generation, device, blob}, kernel))
					return false;
				port.kernels.emplace(blob.data,std::move(kernel));
			}
			return true;
		}
#endif
		if (!Enqueue(device, missing))
		{
			Log::Error("Network port: starting its worker thread failed, XeFG's shaders run");
			port.failed = true;
		}
		return false;
	}

	const Kernel& K(const uint8_t* blob) { return CurrentPort().kernels.at(blob); }

	// Size classes of the 3x3 convs by tensor width: 1/64 (coarse net) and 1/16 (refinement net) of about 1080p,
	// 1440p, 4K
	int CoarseSizeClass(uint32_t width) { return width <= 32 ? 0 : width <= 48 ? 1 : 2; }
	int RefineSizeClass(uint32_t width) { return width <= 128 ? 0 : width <= 192 ? 1 : 2; }
	// and of the U-Net by the pixels of its half-resolution input (1080p: 518400, 1440p: 921600, 4K: 2073600)
	int UNetSizeClass(uint32_t width, uint32_t height)
	{
		const uint64_t pixels = uint64_t(width) * height;
		return pixels <= 700000 ? 0 : pixels <= 1500000 ? 1 : 2;
	}

	// The dot product kernels have no MT and NT but OC, PX and LANES (PortConvDot.comp)
	struct ConvConfig
	{
		uint32_t MT, NT, WAVES, KSPLIT;
		uint32_t OC = 0, PX = 0, LANES = 0;
	};

	// The cooperative matrix kernels of the layout the self-test found
	const PortCoopConv& CoopConv(ConvKind kind, int sizeClass)
	{
		switch (CurrentPort().matrixLayout)
		{
		case MatrixLayout::Rdna3:
			return PortCoopRdna3Convs[int(kind)][sizeClass];
#ifdef WMMA_EMULATION
		case MatrixLayout::Rdna3Emulated:
			return PortCoopRdna3EmuConvs[int(kind)][sizeClass];
#endif
		default:
			return PortCoopConvs[int(kind)][sizeClass];
		}
	}

	Blob CoopRefineIn()
	{
		switch (CurrentPort().matrixLayout)
		{
		case MatrixLayout::Rdna3:
			return B(PortRefineInCoopRdna3);
#ifdef WMMA_EMULATION
		case MatrixLayout::Rdna3Emulated:
			return B(PortRefineInCoopRdna3Emu);
#endif
		default:
			return B(PortRefineInCoop);
		}
	}

	const PortDotConv& DotConv(ConvKind kind, int sizeClass)
	{
		const auto& port = CurrentPort();
		return (port.dxilDots ? PortDotDxilConvs : PortDotConvs)[port.dotTable][int(kind)][sizeClass];
	}

	// Whether path's kernels are LinAlg's for 16x32x8 matrices, which take the 3x3 convs' weights in 16x32 tiles
	// (shaders/PortLinAlg.hlsli)
	bool K32(Path path)
	{
		return path == Path::LinAlg && WaveMatrix::LinAlg() != WaveMatrix::LinAlgShape::M16K16N16;
	}

	// As build.py compiles them
	ConvConfig Config(Path path, ConvKind kind, int sizeClass)
	{
		if (path == Path::CooperativeMatrix)
		{
			const auto& conv = CoopConv(kind, sizeClass);
			return { conv.MT, conv.NT, conv.WAVES, conv.KSPLIT };
		}
		if (path == Path::DotProduct)
		{
			const auto& conv = DotConv(kind, sizeClass);
			return { 0, 0, conv.WAVES, conv.KSPLIT, conv.OC, conv.PX, conv.LANES };
		}

		if (K32(path))
		{
			// [tuning][In224, Stride2In112, In64, Stride2In32][size class], build.py's k32_convs
			constexpr ConvConfig k32[2][4][3] = { {
				{ { 2, 2, 6, 3 }, { 1, 2, 8, 1 }, { 4, 2, 2, 1 } }, { { 2, 2, 6, 3 }, { 1, 2, 4, 1 }, { 4, 2, 2, 1 } },
				{ { 4, 2, 2, 1 }, { 2, 2, 4, 1 }, { 2, 4, 1, 1 } }, { { 2, 2, 1, 1 }, { 2, 2, 1, 1 }, { 2, 2, 1, 1 } }
				}, {
				{ { 2, 2, 3, 3 }, { 2, 2, 6, 3 }, { 2, 2, 3, 3 } }, { { 2, 2, 3, 3 }, { 1, 2, 6, 3 }, { 2, 2, 3, 3 } },
				{ { 2, 1, 8, 1 }, { 2, 2, 1, 1 }, { 4, 2, 1, 1 } }, { { 1, 2, 4, 1 }, { 1, 2, 1, 1 }, { 2, 4, 1, 1 } }
				} };
			return k32[int(WaveMatrix::Tuning())][int(kind)][sizeClass];
		}

		const bool linAlg = path == Path::LinAlg;
		if (kind == ConvKind::In224 || kind == ConvKind::Stride2In112)
		{
			constexpr ConvConfig configs[3] = { { 2, 2, 6, 3 }, { 1, 2, 4, 1 }, { 2, 2, 8, 1 } };
			return sizeClass == 2 && linAlg ? ConvConfig{ 2, 2, 2, 1 } : configs[sizeClass];
		}
		constexpr ConvConfig stride2In32[2][3] = { { { 2, 1, 2, 1 }, { 2, 2, 2, 1 }, { 1, 4, 2, 1 } },
			{ { 1, 2, 2, 1 }, { 2, 2, 2, 1 }, { 1, 2, 2, 1 } } };
		constexpr ConvConfig in64[2][3] = { { { 2, 1, 2, 1 }, { 2, 2, 2, 1 }, { 2, 2, 2, 1 } },
			{ { 2, 1, 2, 1 }, { 1, 2, 4, 1 }, { 1, 2, 2, 1 } } };
		return (kind == ConvKind::In64 ? in64 : stride2In32)[linAlg][sizeClass];
	}

	Blob ConvBlob(Path path, ConvKind kind, int sizeClass)
	{
#define PORT_CONV(prefix, layer) \
	{ { prefix##layer##Small, sizeof(prefix##layer##Small) }, { prefix##layer##Medium, sizeof(prefix##layer##Medium) }, \
	  { prefix##layer##Large, sizeof(prefix##layer##Large) } }
		static constexpr Blob ags[4][3] = { PORT_CONV(PortConvAgs, In224), PORT_CONV(PortConvAgs, Stride2In112),
			PORT_CONV(PortConvAgs, In64), PORT_CONV(PortConvAgs, Stride2In32) };
		static constexpr Blob linAlg[4][3] = { PORT_CONV(PortConvLinAlg, In224), PORT_CONV(PortConvLinAlg, Stride2In112),
			PORT_CONV(PortConvLinAlg, In64), PORT_CONV(PortConvLinAlg, Stride2In32) };
		static constexpr Blob linAlgK32[2][4][3] = { { PORT_CONV(PortConvLinAlgK32, In224),
			PORT_CONV(PortConvLinAlgK32, Stride2In112), PORT_CONV(PortConvLinAlgK32, In64),
			PORT_CONV(PortConvLinAlgK32, Stride2In32) }, { PORT_CONV(PortConvLinAlgK32Rtx50, In224),
			PORT_CONV(PortConvLinAlgK32Rtx50, Stride2In112), PORT_CONV(PortConvLinAlgK32Rtx50, In64),
			PORT_CONV(PortConvLinAlgK32Rtx50, Stride2In32) } };
		static constexpr Blob rdna3[4][3] = { PORT_CONV(PortConvRdna3, In224), PORT_CONV(PortConvRdna3, Stride2In112),
			PORT_CONV(PortConvRdna3, In64), PORT_CONV(PortConvRdna3, Stride2In32) };
#ifdef WMMA_EMULATION
		static constexpr Blob rdna3Emu[4][3] = { PORT_CONV(PortConvRdna3Emu, In224),
			PORT_CONV(PortConvRdna3Emu, Stride2In112), PORT_CONV(PortConvRdna3Emu, In64),
			PORT_CONV(PortConvRdna3Emu, Stride2In32) };
		static constexpr Blob linAlgK32Emu[2][4][3] = { { PORT_CONV(PortConvLinAlgK32Emu, In224),
			PORT_CONV(PortConvLinAlgK32Emu, Stride2In112), PORT_CONV(PortConvLinAlgK32Emu, In64),
			PORT_CONV(PortConvLinAlgK32Emu, Stride2In32) }, { PORT_CONV(PortConvLinAlgK32EmuRtx50, In224),
			PORT_CONV(PortConvLinAlgK32EmuRtx50, Stride2In112), PORT_CONV(PortConvLinAlgK32EmuRtx50, In64),
			PORT_CONV(PortConvLinAlgK32EmuRtx50, Stride2In32) } };
#endif
#undef PORT_CONV
		if (path == Path::LinAlg)
		{
			switch (WaveMatrix::LinAlg())
			{
			case WaveMatrix::LinAlgShape::M16K32N8:
				return linAlgK32[int(WaveMatrix::Tuning())][int(kind)][sizeClass];
#ifdef WMMA_EMULATION
			case WaveMatrix::LinAlgShape::M16K32N8Emulated:
				return linAlgK32Emu[int(WaveMatrix::Tuning())][int(kind)][sizeClass];
#endif
			default:
				return linAlg[int(kind)][sizeClass];
			}
		}
		if (path == Path::CooperativeMatrix)
			return { CoopConv(kind, sizeClass).blob, CoopConv(kind, sizeClass).size };
		if (path == Path::DotProduct)
			return { DotConv(kind, sizeClass).blob, DotConv(kind, sizeClass).size };
		switch (WaveMatrix::Layout())
		{
		case WaveMatrix::AmdLayout::Rdna3:
			return rdna3[int(kind)][sizeClass];
#ifdef WMMA_EMULATION
		case WaveMatrix::AmdLayout::Rdna3Emulated:
			return rdna3Emu[int(kind)][sizeClass];
#endif
		default:
			return ags[int(kind)][sizeClass];
		}
	}

	// LinAlg's refinement input kernel for the matrices found
	Blob LinAlgRefineIn()
	{
		switch (WaveMatrix::LinAlg())
		{
		case WaveMatrix::LinAlgShape::M16K32N8:
			return B(PortRefineInLinAlgK32);
#ifdef WMMA_EMULATION
		case WaveMatrix::LinAlgShape::M16K32N8Emulated:
			return B(PortRefineInLinAlgK32Emu);
#endif
		default:
			return B(PortRefineInLinAlg);
		}
	}

	// The AMD intrinsics' refinement input kernel for the register layout found
	Blob RefineInBlob()
	{
		switch (WaveMatrix::Layout())
		{
		case WaveMatrix::AmdLayout::Rdna3:
			return B(PortRefineInRdna3);
#ifdef WMMA_EMULATION
		case WaveMatrix::AmdLayout::Rdna3Emulated:
			return B(PortRefineInRdna3Emu);
#endif
		default:
			return B(PortRefineInAgs);
		}
	}

	// The U-Net's kernels per size class and layer
	const PortUNetVariant (*UNetVariants(Path path))[12]
	{
		if (path == Path::LinAlg)
		{
			switch (WaveMatrix::LinAlg())
			{
			case WaveMatrix::LinAlgShape::M16K32N8:
				return WaveMatrix::Tuning() == WaveMatrix::LinAlgTuning::Rtx50 ? PortUNetLinAlgK32Rtx50Layers :
					PortUNetLinAlgK32Layers;
#ifdef WMMA_EMULATION
			case WaveMatrix::LinAlgShape::M16K32N8Emulated:
				return WaveMatrix::Tuning() == WaveMatrix::LinAlgTuning::Rtx50 ? PortUNetLinAlgK32EmuRtx50Layers :
					PortUNetLinAlgK32EmuLayers;
#endif
			default:
				return PortUNetLinAlgLayers;
			}
		}
		if (path == Path::CooperativeMatrix)
		{
			switch (CurrentPort().matrixLayout)
			{
			case MatrixLayout::Rdna3:
				return PortUNetCoopRdna3Layers;
#ifdef WMMA_EMULATION
			case MatrixLayout::Rdna3Emulated:
				return PortUNetCoopRdna3EmuLayers;
#endif
			default:
				return PortUNetCoopLayers;
			}
		}

		switch (WaveMatrix::Layout())
		{
		case WaveMatrix::AmdLayout::Rdna3:
			return PortUNetRdna3Layers;
#ifdef WMMA_EMULATION
		case WaveMatrix::AmdLayout::Rdna3Emulated:
			return PortUNetRdna3EmuLayers;
#endif
		default:
			return PortUNetAgsLayers;
		}
	}

	// PortUNetConvDot.comp's (and .hlsl's) groups along x for outW x outH output pixels (its header comment)
	uint32_t UNetDotGroups(const PortUNetDotVariant& v, uint32_t outW, uint32_t outH)
	{
		const auto up = [](uint32_t a, uint32_t b) { return (a + b - 1) / b; };
		const uint32_t threads = v.LANES * v.WAVES / (v.OSPLIT * v.BSPLIT);
		if (v.TW)
		{
			const uint32_t tileW = v.patch ? v.TW * v.PX : v.TW, tileH = v.patch ? threads / v.TW : threads * v.PX / v.TW;
			return up(outW, tileW) * up(outH, tileH);
		}
		return v.patch ? up(up(outW, v.PX) * outH, threads) : up(outW * outH, threads * v.PX);
	}

	// Moves the port to a device. Its kernels come from the worker as they're needed (Ready)
	bool Prepare(ID3D12Device* device)
	{
		auto& port = CurrentPort();
		if (port.device == device)
			return !port.failed;

		if (portDevice != device)
		{
			ResetPorts(device);
			generation++;
		}
		port.device = device;
		port.increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		// The dot product kernels: SPIR-V on D3D12OnVk, DXIL on the others, of the device's subgroup or wave size
		port.dxilDots = !D3D12OnVk::IsDevice(device);
		port.dotTable = (port.dxilDots ? WaveMatrix::DotWaveSize() : D3D12OnVk::DotSubgroupSize(device)) == 64;
		if (!(port.magic = CreateBuffer(4096)))
		{
			port.failed = true;
			Log::Error("Network port: creating its buffers failed, XeFG's shaders run");
		}

		return !port.failed;
	}

	// XeFG's descriptor for register reg of type type in the captured dispatch
	D3D12_GPU_DESCRIPTOR_HANDLE Descriptor(const auto& c, D3D12_DESCRIPTOR_RANGE_TYPE type, UINT reg)
	{
		for (UINT i = 0; i < c.shader->params.size(); i++)
		{
			const auto& p = c.shader->params[i];
			if (p.type != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || i >= c.args.size() || c.args[i].type != p.type)
				continue;
			for (const auto& r : p.ranges)
				if (r.type == type && r.space == 0 && reg >= r.base && reg - r.base < r.count)
					return { c.args[i].value + uint64_t(r.offset + reg - r.base) * CurrentPort().increment };
		}
		return { 0 };
	}

	constexpr auto Srv = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	constexpr auto Uav = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;

	// XeFG's root constants (usually b0) of the captured dispatch
	const std::vector<uint32_t>* Constants(const auto& c, UINT reg = 0)
	{
		for (UINT i = 0; i < c.shader->params.size(); i++)
		{
			const auto& p = c.shader->params[i];
			if (p.type == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS && p.reg == reg && p.space == 0 && i < c.args.size() && c.args[i].type == p.type)
				return &c.args[i].constants;
		}
		return nullptr;
	}

	// XeFG's root constants of every captured dispatch, at least count words each
	bool AllConstants(const std::vector<Capture>& c, const std::vector<uint32_t>* (&k)[Layers], const uint32_t (&count)[Layers])
	{
		for (uint32_t i = 0; i < Layers; i++)
			if (k[i] = Constants(c[i]); !k[i] || k[i]->size() < count[i])
				return false;
		return true;
	}

	void UavBarrier(ID3D12GraphicsCommandList* list, ID3D12Resource* resource = nullptr)
	{
		D3D12_RESOURCE_BARRIER b{ D3D12_RESOURCE_BARRIER_TYPE_UAV };
		b.UAV.pResource = resource;
		barrier(list, 1, &b);
	}

	struct MissingNativeKernel {};
	void Use(ID3D12GraphicsCommandList* list, const Kernel& kernel)
	{
		if (recording && recording->strict) throw MissingNativeKernel{};
		setRootSignature(list, kernel.rootSignature.Get());
		setPipelineState(list, kernel.pso.Get());
	}

	// The cooperative matrices of list's device have the kernels' layout. Until the self-test has answered they don't:
	// it's recorded into list once its kernel is there, and read on a later recording, when the GPU has run it
	bool MatricesTested(ID3D12GraphicsCommandList* list)
	{
		auto& port = CurrentPort();
		std::scoped_lock guard(lock);
		ComPtr<ID3D12Device> device;
		if (FAILED(list->GetDevice(IID_PPV_ARGS(&device))) || !Prepare(device.Get()))
			return false;

		constexpr uint32_t Words = 33, Sentinel = 0xD0E5 | 32 << 16, WaitFrames = 240;
		if (port.matrixTest == MatrixTest::NotRun && Ready(device.Get(), { B(PortMatrixSelfTest) }))
		{
			D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_READBACK };
			D3D12_RESOURCE_DESC desc{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, 4096, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 },
				D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS };
			// Only D3D12OnVk takes a shader's writes into mapped memory, and only it has cooperative matrices
			if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
				nullptr, IID_PPV_ARGS(&port.matrixTestOut))))
			{
				port.matrixTest = MatrixTest::Failed;
				Log::Error("Network port: creating the matrix self-test's buffer failed, XeFG's shaders run");
				return false;
			}

			Use(list, K(PortMatrixSelfTest));
			setUav(list, 0, port.matrixTestOut->GetGPUVirtualAddress());
			dispatch(list, 1, 1, 1);
			UavBarrier(list);
			port.matrixTest = MatrixTest::Recorded;
		}
		else if (port.matrixTest == MatrixTest::Recorded)
		{
			const uint32_t* words = nullptr;
			if (FAILED(port.matrixTestOut->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint32_t**>(&words)))))
				words = nullptr;

			if (words && words[Words - 1] == Sentinel)
			{
				const auto all = [words](uint32_t code)
					{ return std::all_of(words, words + Words - 1, [code](uint32_t w) { return w >> 16 == code; }); };
				const bool rdna4 = all(0x600D), rdna3 = all(0x600E), ok = rdna4 || rdna3;
				port.matrixTest = ok ? MatrixTest::Passed : MatrixTest::Failed;
				port.matrixLayout = rdna3 ? MatrixLayout::Rdna3 : MatrixLayout::Rdna4;
#ifdef WMMA_EMULATION
				char setting[8]{};
				if (rdna4 && GetEnvironmentVariableA("DLSSG_TO_XEFG_COOP_RDNA3_EMU", setting, sizeof(setting)) &&
					setting[0] == '1')
					port.matrixLayout = MatrixLayout::Rdna3Emulated;
#endif
				if (ok)
					Log::Info("Network port: cooperative matrices have the kernels' {} layout",
						port.matrixLayout == MatrixLayout::Rdna4 ? "RDNA4" :
						port.matrixLayout == MatrixLayout::Rdna3 ? "RDNA3" : "RDNA3 (emulated by shuffles)");
				else
					Log::Warn("Network port: cooperative matrices have another layout ({:08X} {:08X} .. {:08X}), XeFG's "
						"shaders run", words[0], words[1], words[31]);
			}
			else if (!words || ++port.matrixTestFrames > WaitFrames)
			{
				port.matrixTest = MatrixTest::Failed;
				Log::Warn("Network port: the cooperative matrix self-test never answered, XeFG's shaders run");
			}
		}

		return port.matrixTest == MatrixTest::Passed;
	}

	// halo: rows of zeros around the image (the U-Net's pooling convs read 2 past it)
	bool EnsureTensor(Tensor& t, uint32_t width, uint32_t height, uint32_t channels, uint32_t halo = 2,
		TensorOrder order = TensorOrder::Planar, UINT explicitPitch = 0)
	{
		const UINT defaultPitch = order == TensorOrder::Planar ? (width + 15) / 16 * 16 + 18 : (width + 24 + 15) / 16 * 16;
		const UINT pitch = explicitPitch ? explicitPitch : defaultPitch;
		if (t.buffer && t.width == width && t.height == height && t.channels == channels && t.rows == height + halo && t.order == order && t.padded == pitch)
			return true;
		if (t.buffer)
			CurrentPort().retired.push_back(std::move(t.buffer));
		t = { nullptr, width, height, channels, pitch, height + halo, order };
		// The tail takes the reads of pixels past the image and the convs' stores of lanes outside it
		t.buffer = CreateBuffer(uint64_t(channels / 16) * t.rows * t.padded * 16 + 65536);
		return t.buffer != nullptr;
	}

#ifdef XEFG_NATIVE_ACO
	struct NativeArgs
	{
		UINT words[48]{};

		void Buffer(UINT slot, ID3D12Resource* resource, UINT offset = 0)
		{
			const auto va = resource->GetGPUVirtualAddress() + offset;
			UINT* descriptor = words + 16 + 4 * slot;
			descriptor[0] = UINT(va);
			descriptor[1] = UINT(va >> 32) & 0xffffu;
			descriptor[2] = UINT(std::min<UINT64>(resource->GetDesc().Width - offset, UINT_MAX));
			descriptor[3] = 0x22014facu;
		}

		void Bind(ID3D12GraphicsCommandList* list, const NativeAco::Pipeline& pipeline, UINT usedSlots) const
		{
			setRootSignature(list, pipeline.root.Get());
			setPipelineState(list, pipeline.pso.Get());
			setConstants(list, 0, 16 + 4 * usedSlots, words, 0);
		}
	};
#endif

#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
	void AuditSdkWords(ID3D12GraphicsCommandList* list,const char* stage,D3D12_GPU_DESCRIPTOR_HANDLE source,
		UINT rowWords,UINT strideWords,UINT rows)
	{
		auto& port = CurrentPort();
		if (!TensorAudit::EdgesEnabled()) return;
		if (!port.edgeAudit.pso)
			port.edgeAudit=NativeAco::Import(port.device,414,545,64,1);
		if (!port.edgeAudit.pso || !source.ptr || !rowWords || !rows || rowWords>strideWords)
			throw std::runtime_error("invalid diagnostic SDK gather");
		auto scratch=CreateBuffer(UINT64(rowWords)*rows*4);
		if (!scratch) throw std::runtime_error("cannot allocate diagnostic SDK gather");
		UavBarrier(list);
		NativeArgs args{rowWords,strideWords,rows};
		args.Buffer(0,scratch.Get());
		args.Bind(list,port.edgeAudit,1);
		setTable(list,4,source);
		dispatch(list,(rowWords*rows+63)/64,1,1);
		D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
		auto desc=scratch->GetDesc();
		desc.Flags=D3D12_RESOURCE_FLAG_NONE;
		TensorAudit::SdkSample sample{stage,rowWords,rows,scratch};
		TensorAudit::Check(port.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
			D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&sample.readback)));
		D3D12_RESOURCE_BARRIER b{D3D12_RESOURCE_BARRIER_TYPE_TRANSITION};
		b.Transition={scratch.Get(),0,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
		barrier(list,1,&b);
		list->CopyResource(sample.readback.Get(),scratch.Get());
		TensorAudit::sdk.push_back(std::move(sample));
	}
#define AUDIT_SDK(...) AuditSdkWords(__VA_ARGS__)
#else
#define AUDIT_SDK(...)
#endif

	struct BufferView { UINT slot; bool write; ID3D12Resource* resource; };
	struct TableView { UINT stock, native; D3D12_GPU_DESCRIPTOR_HANDLE handle; };

#ifdef XEFG_NATIVE_ACO
	template<size_t N>
	bool EdgePass(ID3D12GraphicsCommandList* list, const NativeAco::Pipeline& pipeline, const UINT (&constants)[N],
		std::initializer_list<ID3D12Resource*> buffers, std::initializer_list<TableView> tables,
		const char* stage, UINT layer, UINT query, UINT x, UINT y, UINT z)
	{
		if (!pipeline.Active()) return false;
		NativeArgs args;
		std::copy_n(constants, N, args.words);
		UINT slot=0;
		for (auto* buffer : buffers) args.Buffer(slot++,buffer);
		args.Bind(list,pipeline,slot);
		for (const auto& t : tables) setTable(list,t.native,t.handle);
		PROBE_BEGIN(list,stage,layer);
		PROBE_COUNT_BEGIN(list,query);
		dispatch(list,x,y,z);
		PROBE_COUNT_END(list);
		PROBE_END(list);
		return true;
	}
#endif

	template<size_t N>
	bool BindPass(ID3D12GraphicsCommandList* list, const Kernel& kernel, const UINT (&constants)[N],
		std::initializer_list<BufferView> buffers, std::initializer_list<TableView> tables, UINT magicSlot = 0)
	{
#ifdef XEFG_NATIVE_ACO
		if (kernel.misc.Active() && (!NativeAco::Fast() ||
			(kernel.miscId == 433 && N == 16 && (constants[N-2] == 90 || constants[N-2] == 135))))
		{
			NativeArgs args;
			std::copy_n(constants, N, args.words);
			UINT slots = 0;
			for (const auto& b : buffers)
			{
				args.Buffer(b.slot, b.resource);
				slots = std::max(slots, b.slot + 1);
			}
			args.Bind(list, kernel.misc, slots);
			for (const auto& t : tables) setTable(list, t.native, t.handle);
			return true;
		}
#endif
		Use(list, kernel);
		setConstants(list, 0, UINT(N), constants, 0);
		for (const auto& b : buffers)
		{
			const auto va = b.resource->GetGPUVirtualAddress();
			if (b.write) setUav(list, b.slot, va);
			else setSrv(list, b.slot, va);
		}
		for (const auto& t : tables) setTable(list, t.stock, t.handle);
		if (magicSlot) setUav(list, magicSlot, CurrentPort().magic->GetGPUVirtualAddress());
		return false;
	}

	// One repacking dispatch (PortCoarse.hlsl KIND 10..15): count threads, XeFG's buffers t0 / t1 -> out
	void Repack(ID3D12GraphicsCommandList* list, const Kernel& kernel, ID3D12Resource* out, uint32_t count,
		uint32_t cout, uint32_t chunks, uint32_t group, D3D12_GPU_DESCRIPTOR_HANDLE t0, D3D12_GPU_DESCRIPTOR_HANDLE t1 = {})
	{
		const uint32_t constants[4] = { count, cout, chunks, group };
		UINT groups=(count+63)/64, query=0;
#ifdef XEFG_NATIVE_ACO
		if (kernel.dedicated.Active())
		{
			constexpr UINT perLane[]{4,16,4,4,4,8,16,8};
			const UINT n=count/perLane[kernel.miscId-435];
			NativeArgs args{n,cout,chunks,group};
			args.Buffer(0,out);
			args.Bind(list,kernel.dedicated,1);
			setTable(list,2,t0);
			if (t1.ptr) setTable(list,3,t1);
			groups=(n+63)/64;
			query=kernel.miscId+95;
		}
		else
#endif
		{
			const bool native=BindPass(list,kernel,constants,{{3,true,out}},{{1,1,t0},{2,2,t1.ptr?t1:t0}});
#ifdef XEFG_NATIVE_ACO
			if (native) query=kernel.miscId;
#endif
		}
#if defined(XEFG_NATIVE_ACO) && defined(XEFG_LAYER_PROBE)
		TensorAudit::BeginCount(list,query,true);
#endif
		dispatch(list,groups,1,1);
#ifdef XEFG_LAYER_PROBE
		#ifdef XEFG_NATIVE_ACO
		TensorAudit::EndCount(list, true);
#endif
		TensorAudit::CopyInit(list, out);
#endif
	}

	// A layer's buffers; the ones it had (another weight layout's) may still be in flight
	bool CreateLayer(Part& part, uint32_t i, uint64_t weightBytes, uint64_t paramBytes)
	{
		auto& port = CurrentPort();
		if (part.weights[i])
			port.retired.push_back(std::move(part.weights[i]));
		if (part.params[i])
			port.retired.push_back(std::move(part.params[i]));
		part.weights[i] = CreateBuffer(weightBytes);
		part.params[i] = CreateBuffer(paramBytes);
		return part.weights[i] && part.params[i];
	}

	// Whether part's weights are repacked for path's kernels: the LinAlg 16x32x8 ones take other tiles than the rest
	bool Repacked(const Part& part, Path path)
	{
		return part.repacked && part.k32 == K32(path);
	}

	// The repacked buffers are read-only from here on: after each ExecuteCommandLists they decay to common and get
	// promoted on reads
	void ToRead(ID3D12GraphicsCommandList* list, Part& part, bool k32)
	{
		part.k32 = k32;
		std::vector<D3D12_RESOURCE_BARRIER> barriers;
		for (uint32_t i = 0; i < UNetLayers; i++)
			for (ID3D12Resource* r : { part.weights[i].Get(), part.params[i].Get() })
				if (r)
				{
					D3D12_RESOURCE_BARRIER b{ D3D12_RESOURCE_BARRIER_TYPE_TRANSITION };
					b.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
						D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
					barriers.push_back(b);
				}
		barrier(list, UINT(barriers.size()), barriers.data());
		part.repacked = true;
	}

	// One of the port's 3x3 convs (PortConv.hlsl, PortConvDot.comp / .hlsl) from tensor src to dst, UAV barrier after it
	void RecordConv(ID3D12GraphicsCommandList* list, Path path, const Kernel& kernel, const ConvConfig& cfg,
		const Tensor& src, const Tensor& dst, ID3D12Resource* weights, ID3D12Resource* params, uint32_t posScale,
		uint32_t shifts, uint32_t clamp, const char* stage, unsigned layer)
	{
#ifdef XEFG_NATIVE_ACO
		// A specialized build may omit the generic patch PSO. Use the actual
		// selected pipeline for eligibility and workgroup geometry.
		const bool specialized = NativeAco::ReducedSet() && (kernel.coarseRows.Active() ||
			kernel.refineRow.Active());
		if (path==Path::AmdIntrinsics && (kernel.dedicated.Active() || specialized) &&
			(!NativeAco::Fast() || (dst.width==40 && dst.height==23)))
		{
			NativeArgs args{dst.width, dst.height, dst.padded, dst.rows, posScale, shifts, clamp,
				src.width, src.height, src.padded, src.rows};
			args.Buffer(0, weights);
			args.Buffer(1, params);
			args.Buffer(2, dst.buffer.Get());
			args.Buffer(3, src.buffer.Get());
			if (kernel.coarseTwinsX.Active() || kernel.coarseTwinsY.Active())
			{
				const bool vertical=kernel.coarseTwinsY.Active();
				const UINT columns=vertical ? 4 : 8, rows=vertical ? 8 : 4;
				args.Bind(list,vertical ? kernel.coarseTwinsY : kernel.coarseTwinsX,4);
				PROBE_BEGIN(list,stage,layer);
				PROBE_COUNT_BEGIN(list,(vertical ? 960 : 950)+layer);
				dispatch(list,(dst.width+columns-1)/columns,(dst.height+rows-1)/rows,4);
				PROBE_COUNT_END(list);
				PROBE_END(list);
				PROBE_TENSOR(list,stage,dst);
				UavBarrier(list);
				return;
			}
			const bool keepPatch=dst.channels==224 && dst.width==40 &&
				NativeAco::Dedicated(NativeAco::current);
			const bool scatter=kernel.coarseScatter.Active();
			const bool columnRow=kernel.coarseRows.Active(), columnPatch=scatter || kernel.coarseBands.Active();
			const bool stripe=columnRow || (kernel.stripe.Active() && !keepPatch && !columnPatch);
			const bool channel=kernel.channel.Active() || (NativeAco::ReducedSet() && kernel.refineRow.Active());
			const UINT blocks=NativeAco::RefineBlocks(NativeAco::current,dst.width,dst.height);
			const bool widePack=blocks==4;
			const bool doubleRows=blocks!=0 && layer>=2 && layer<=6 && dst.channels==64;
			const bool rowOrder=dst.order==TensorOrder::ChannelRow;
			const bool refineGrid=(dst.width==160 && dst.height==90) || (dst.width==240 && dst.height==135);
			const auto& direct=kernel.refineInput[0][rowOrder];
			const auto& bytes=kernel.refineInput[1][rowOrder];
			const bool refineInput=dst.channels==64 && refineGrid && layer>=2 && layer<=6 && (direct.Active() || bytes.Active());
			const auto& selected = refineInput ? (direct.Active() ? direct : bytes) : columnRow ? kernel.coarseRows : scatter ? kernel.coarseScatter : columnPatch ? kernel.coarseBands :
				doubleRows ? kernel.doubleRows[widePack][dst.order==TensorOrder::ChannelRow] :
				dst.order == TensorOrder::ChannelRow ? kernel.refineRow :
				dst.order == TensorOrder::ChannelTile ? kernel.refineTile :
				channel ? kernel.channel : stripe ? kernel.stripe : kernel.dedicated;
			if (!selected.Active() || dst.order != src.order) throw MissingNativeKernel{};
			args.Bind(list,selected,4);
			PROBE_BEGIN(list, stage, layer);
			PROBE_COUNT_BEGIN(list, (refineInput ? (direct.Active()?1080:1100)+(rowOrder?10:0) : columnRow ? 1070 : scatter ? 1200 : columnPatch ? 1060 : doubleRows ? (widePack?900:880)+(dst.order==TensorOrder::ChannelRow?10:0) :
				dst.order == TensorOrder::ChannelRow ? 820 : dst.order == TensorOrder::ChannelTile ? 830 :
				dst.channels==64 ? (channel?750:stripe?620:580) : (stripe?610:500)) + layer);
			// 655 computes two rows per wave and two channel blocks per Z group.
			if (doubleRows || (refineInput && NativeAco::ReducedSet()))
				dispatch(list,(dst.width+15)/16,(dst.height+7)/8,widePack?1:2);
			else if (channel) dispatch(list,(dst.width+15)/16,(dst.height+3)/4,1);
			else if (stripe) dispatch(list,(dst.width+15)/16,(dst.height+3)/4,(dst.channels+63)/64);
			else dispatch(list, (dst.width + 3) / 4, (dst.height + 3) / 4, (dst.channels + 63) / 64);
			PROBE_COUNT_END(list);
			PROBE_END(list);
			PROBE_TENSOR(list, stage, dst);
			UavBarrier(list);
			return;
		}
		if (path == Path::AmdIntrinsics && kernel.conv.Active() &&
			(!NativeAco::Fast() || ((dst.width == 40 && dst.height == 23) || (dst.width == 60 && dst.height == 34 && layer == 1))))
		{
			const bool wide = layer >= 2 && (dst.channels == 64 || dst.width > 40) && kernel.convWide.Active();
			const UINT pixelTiles = (dst.width + 15) / 16;
			const UINT tiles = wide ? (pixelTiles + 1) / 2 : pixelTiles;
			NativeArgs args{dst.width, dst.height, dst.padded, posScale, shifts, tiles, src.height, src.padded, clamp};
			args.Buffer(1, src.buffer.Get());
			args.Buffer(2, weights);
			args.Buffer(3, params);
			args.Buffer(4, dst.buffer.Get());
			args.Bind(list, wide ? kernel.convWide : kernel.conv, 5);
			PROBE_BEGIN(list, stage, layer);
			PROBE_COUNT_BEGIN(list, (dst.channels == 224 ? 100 : 200) + layer);
			dispatch(list, (tiles * dst.height + 3) / 4, dst.channels / 32, 1);
			PROBE_COUNT_END(list);
			PROBE_END(list);
			PROBE_TENSOR(list, stage, dst);
			UavBarrier(list);
			return;
		}
#endif
		Use(list, kernel);
		const bool dot = path == Path::DotProduct;
		const uint32_t unitsX = dot ? 0 : ((dst.width + 15) / 16 + cfg.MT - 1) / cfg.MT;
		const uint32_t k[12] = { dst.width, dst.height, dst.padded, posScale, shifts, unitsX, src.height, src.padded,
			clamp, 0, 0, 0 };
		setConstants(list, 0, 12, k, 0);
		setUav(list, 1, src.buffer->GetGPUVirtualAddress());
		setSrv(list, 2, weights->GetGPUVirtualAddress());
		setSrv(list, 3, params->GetGPUVirtualAddress());
		setUav(list, 4, dst.buffer->GetGPUVirtualAddress());
		if (path == Path::AmdIntrinsics)
			setUav(list, 5, CurrentPort().magic->GetGPUVirtualAddress());
		PROBE_BEGIN(list, stage, layer);
		if (dot)
		{
			// Pixels of the row-major image and OC output channels per group
			const uint32_t pixels = cfg.LANES * cfg.WAVES / cfg.KSPLIT * cfg.PX;
			dispatch(list, (dst.width * dst.height + pixels - 1) / pixels, dst.channels / cfg.OC, 1);
		}
		else
		{
			const uint32_t perGroup = cfg.WAVES / cfg.KSPLIT;
			dispatch(list, (unitsX * dst.height + perGroup - 1) / perGroup, dst.channels / 16 / cfg.NT, 1);
		}
		PROBE_END(list);
		PROBE_TENSOR(list, stage, dst);
		UavBarrier(list);
	}

	// XeFG's weights of the coarse net -> the port's layouts, on the GPU, once, in the game's list ahead of the chain
	bool RepackCoarse(ID3D12GraphicsCommandList* list, const std::vector<Capture>& c, bool k32)
	{
		auto& part = CurrentPort().coarse;
		for (uint32_t i = 0; i < Layers; i++)
		{
			const auto& l = c[i];
			const auto w = Descriptor(l, Srv, i == 8 ? 2 : 1);
			const auto bias = Descriptor(l, Srv, i == 8 ? 3 : 2);
			const auto neg = Descriptor(l, Srv, 3);
			if (!w.ptr || !bias.ptr || (i < 8 && !neg.ptr))
				return false;

			const uint32_t cout = i == 0 ? 128 : i == 8 ? 20 : 224, chunks = i == 1 ? 7 : 14;
			// The 3x3 convs' tiles: 9 taps of 16 bytes per chunk and output channel, or (k32) 6 steps of 32
			const uint64_t weightBytes = i == 0 ? 128 * 9 * 4 : i == 8 ? 20 * 56 * 4 :
				uint64_t(cout) * chunks * (k32 ? 6 * 32 : 9 * 16);
			if (!CreateLayer(part, i, weightBytes, i == 8 ? 20 * 4 : cout * 8))
				return false;

			const uint32_t dwords = uint32_t(weightBytes / 4);
			if (i == 0)
				Repack(list, K(PortRepack6468), part.weights[i].Get(), dwords, cout, 0, 0, w);
			else if (i == 8)
				Repack(list, K(PortRepackHead), part.weights[i].Get(), dwords, cout, 0, 0, w);
			else
				Repack(list, k32 ? K(PortRepackConvK32) : K(PortRepackConv), part.weights[i].Get(), dwords, cout, chunks,
					8, w);

			if (i == 8)
				Repack(list, K(PortRepackHeadBias), part.params[i].Get(), 20, 20, 0, 0, bias);
			else
				Repack(list, K(PortRepackParams), part.params[i].Get(), cout, cout, 0, 0, bias, neg);
		}
		ToRead(list, part, k32);
		return true;
	}

	// NotReady: kernels are still being created, nothing recorded
	enum class Result { Failed, NotReady, Done };

	// The captured coarse net, the port's way. Failed: nothing recorded
	Result RecordCoarse(Recording& r)
	{
		auto& port = CurrentPort();
		// Before any descriptor offset: it sets the descriptor size
		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))) || !Prepare(device.Get()))
			return Result::Failed;

		const auto& c = r.captured;
		const std::vector<uint32_t>* k[Layers];
		const auto features = Descriptor(c[0], Srv, 0);
		const auto flow = Descriptor(c[8], Uav, 0);
		if (!AllConstants(c, k, { 12, 11, 11, 11, 11, 11, 11, 11, 9 }) || !features.ptr || !flow.ptr)
			return Result::Failed;

		const auto& k0 = *k[0];
		const uint32_t w0 = k0[4], h0 = k0[5], w1 = (*k[1])[4], h1 = (*k[1])[5];
#ifdef XEFG_NATIVE_ACO
		const NativeAco::ScopedGridRoute gridRoute(NativeAco::Stage::Coarse,w1,h1);
#endif
		const int sizeClass = CoarseSizeClass(w1);
		const Blob convDown = ConvBlob(r.path, ConvKind::Stride2In112, sizeClass);
		const Blob conv = ConvBlob(r.path, ConvKind::In224, sizeClass);
		const bool k32 = K32(r.path);
		if (!Ready(device.Get(), { B(PortCoarseIn), B(PortCoarseHead), B(PortRepack6468),
			k32 ? B(PortRepackConvK32) : B(PortRepackConv), B(PortRepackParams), B(PortRepackHead),
			B(PortRepackHeadBias), convDown, conv }))
			return Result::NotReady;

		auto& part = port.coarse;
		FlowTensors t{part.tensors};
		UINT inputPitch=0, hiddenPitch=0;
#ifdef XEFG_NATIVE_ACO
		const bool measuredShape=(w1==40 && h1==23) || (w1==60 && h1==34);
		t.reuse=(measuredShape && NativeAco::UsesSelectedKernels(NativeAco::current)) ||
			NativeAco::current==NativeAco::Mode::ReuseCoarse || NativeAco::ReuseBothChains(NativeAco::current);
		if (measuredShape && NativeAco::current>=NativeAco::Mode::PitchCopy && NativeAco::current<=NativeAco::Mode::PitchWide)
		{
			const UINT variant=UINT(NativeAco::current)-UINT(NativeAco::Mode::PitchCopy);
			// Separate banks preserve live submissions and zero halos when test arms switch.
			t.storage=port.coarsePitchTensors[variant];
			if (variant!=0)
			{
				// Each pixel occupies 16 bytes. Both candidates cover the complete existing halo.
				const UINT extra=variant==2 ? 48 : 32;
				inputPitch=(w0+15)/16*16+extra;
				hiddenPitch=(w1+15)/16*16+extra;
			}
		}
#endif
		if (!EnsureTensor(t[0], w0, h0, 128, 2, TensorOrder::Planar, inputPitch))
			return Result::Failed;
		for (uint32_t i = 1; i < (t.reuse ? 4u : 8u); i++)
			if (!EnsureTensor(t[i], w1, h1, 224, 2, TensorOrder::Planar, hiddenPitch))
				return Result::Failed;

		auto list = r.list;
		if (!Repacked(part, r.path) && !RepackCoarse(list, c, k32))
			return Result::Failed;

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): coarse flow net {}x{} -> {}x{} -> {}x{} on the port's kernels",
				PathName(r.path), k0[2], k0[3], w0, h0, w1, h1);
		}

		UavBarrier(list);

		// 6468: features + t -> 128 channels
		const uint32_t c0[12] = { w0, h0, t[0].padded, k0[9], k0[10], k0[2], k0[3], k0[6], k0[7], k0[11],
			c[0].shader->clamp, 0 };
#ifdef XEFG_NATIVE_ACO
		if (!EdgePass(list,K(PortCoarseIn).dedicated,c0,{part.weights[0].Get(),part.params[0].Get(),t[0].buffer.Get()},{{0,1,features}},
			"coarse",0,541,(w0+3)/4,(h0+3)/4,2))
#endif
		{
			const bool native0 = BindPass(list, K(PortCoarseIn), c0, {{2,false,part.weights[0].Get()},
				{3,false,part.params[0].Get()},{4,true,t[0].buffer.Get()}}, {{1,1,features}});
			if (native0) { PROBE_COUNT_BEGIN(list, 100); }
			PROBE_BEGIN(list, "coarse", 0);
			dispatch(list, (w0 * h0 + 63) / 64, 128 / 16, 1);
			if (native0) { PROBE_COUNT_END(list); }
			PROBE_END(list);
		}
		PROBE_TENSOR(list, "coarse", t[0]);
		UavBarrier(list);

		// 11764 and 12068 x6: 3x3 convs on wave matrices or dot products
		for (uint32_t i = 1; i < 8; i++)
			RecordConv(list, r.path, K(i == 1 ? convDown.data : conv.data),
				Config(r.path, i == 1 ? ConvKind::Stride2In112 : ConvKind::In224, sizeClass), t[i - 1], t[i],
				part.weights[i].Get(), part.params[i].Get(), (*k[i])[9], (*k[i])[10], c[i].shader->clamp, "coarse", i);

		// 6972: head on (last + first 224-channel tensor) -> XeFG's flow buffer
		const auto& kh = *k[8];
		const uint32_t ch[12] = { t[7].width, t[7].height, kh[2], kh[7], kh[8], t[7].padded, t[1].padded,
			c[8].shader->clamp, 0, 0, 0, 0 };
#ifdef XEFG_NATIVE_ACO
		if (!EdgePass(list,K(PortCoarseHead).dedicated,ch,{t[7].buffer.Get(),t[1].buffer.Get(),part.weights[8].Get(),part.params[8].Get()},{{0,4,flow}},
			"coarse",8,542,((kh[2]/2)*t[7].height+7)/8,1,1))
#endif
		{
			const bool native8 = BindPass(list, K(PortCoarseHead), ch, {{1,true,t[7].buffer.Get()},
				{2,true,t[1].buffer.Get()},{3,false,part.weights[8].Get()},{4,false,part.params[8].Get()}}, {{5,4,flow}});
			if (native8) { PROBE_COUNT_BEGIN(list, 108); }
			PROBE_BEGIN(list, "coarse", 8);
			dispatch(list, kh[2] / 2 * t[7].height, 1, 1);
			if (native8) { PROBE_COUNT_END(list); }
			PROBE_END(list);
		}
		UavBarrier(list);
		AUDIT_SDK(list,"coarse-head",flow,kh[2]*2,kh[2]*2,2*t[7].height);
		return Result::Done;
	}

	// XeFG's weights of the refinement net's layers 0..7 -> the port's layouts (5860 reads XeFG's own)
	bool RepackRefine(ID3D12GraphicsCommandList* list, const std::vector<Capture>& c, bool k32)
	{
		auto& part = CurrentPort().refine;
		for (uint32_t i = 0; i < 8; i++)
		{
			const auto w = Descriptor(c[i], Srv, 1), bias = Descriptor(c[i], Srv, 2), neg = Descriptor(c[i], Srv, 3);
			if (!w.ptr || !bias.ptr || !neg.ptr)
				return false;

			const uint32_t cout = i == 0 ? 32 : 64, chunks = i == 1 ? 2 : 4;
			const uint64_t weightBytes = i == 0 ? cout * 10 * 8 : uint64_t(cout) * chunks * (k32 ? 6 * 32 : 9 * 16);
			// The 16x32x8 input kernel's last A row reads 16 bytes past 16432's weights
			if (!CreateLayer(part, i, weightBytes + (i == 0 ? 16 : 0), cout * 8))
				return false;

			if (i == 0)
				Repack(list, K(PortRepack16432), part.weights[i].Get(), uint32_t(weightBytes / 4), cout, 0, 0, w);
			else
				Repack(list, k32 ? K(PortRepackConvK32) : K(PortRepackConv), part.weights[i].Get(),
					uint32_t(weightBytes / 4), cout, chunks, 16, w);
			Repack(list, K(PortRepackParams), part.params[i].Get(), cout, cout, 0, 0, bias, neg);
		}
		ToRead(list, part, k32);
		return true;
	}

	// The captured refinement net, the port's way. Failed: nothing recorded
	Result RecordRefine(Recording& r)
	{
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))) || !Prepare(device.Get()))
			return Result::Failed;

		const auto& c = r.captured;
		const std::vector<uint32_t>* k[Layers];
		const auto flow = Descriptor(c[0], Srv, 0), features = Descriptor(c[0], Srv, 4);
		const auto headWeights = Descriptor(c[8], Srv, 2), headBias = Descriptor(c[8], Srv, 3);
		const auto out = Descriptor(c[8], Uav, 0);
		if (!AllConstants(c, k, { 12, 11, 11, 11, 11, 11, 11, 11, 9 }) || !flow.ptr || !features.ptr ||
			!headWeights.ptr || !headBias.ptr || !out.ptr)
			return Result::Failed;

		const auto& k0 = *k[0];
		const uint32_t w0 = k0[4], h0 = k0[5], w1 = (*k[1])[4], h1 = (*k[1])[5];
		for (uint32_t i = 2; i < 8; i++)
			if ((*k[i])[4] != w1 || (*k[i])[5] != h1)
				return Result::Failed;

#ifdef XEFG_NATIVE_ACO
		const NativeAco::ScopedGridRoute gridRoute(NativeAco::Stage::Refine,w1,h1);
#endif
		const int sizeClass = RefineSizeClass(w1);
		const bool k32 = K32(r.path);
		const Blob in = r.path == Path::LinAlg ? LinAlgRefineIn() : r.path == Path::CooperativeMatrix ? CoopRefineIn()
			: r.path == Path::DotProduct ? B(PortRefineInDot) : RefineInBlob();
		const Blob convDown = ConvBlob(r.path, ConvKind::Stride2In32, sizeClass);
		const Blob conv = ConvBlob(r.path, ConvKind::In64, sizeClass);
		if (!Ready(device.Get(), { B(PortRefineHead), B(PortRepack16432), k32 ? B(PortRepackConvK32) : B(PortRepackConv),
			B(PortRepackParams), in, convDown, conv }))
			return Result::NotReady;

		auto& part = port.refine;
		const auto& kh = *k[8];
		const UINT gx=c[8].groups[0]*8, gy=c[8].groups[1]*8;
		bool fuse=false, writeIntermediate=false;
#ifdef XEFG_NATIVE_ACO
		const auto& head=K(PortRefineHead);
		// XeFG can request extra output columns. The separate dedicated head
		// already implements that shape; only fuse exactly coincident grids.
		const auto route=NativeAco::RefineVariant(NativeAco::current,w1,h1);
		const NativeAco::Pipeline* fused=nullptr;
		switch (route)
		{
		case NativeAco::Mode::FusedInt: fused=&head.stripe; break;
		case NativeAco::Mode::FusedHalf: fused=&head.channel; break;
		case NativeAco::Mode::RowInt: fused=&head.rowFusedInt; break;
		case NativeAco::Mode::RowHalf: fused=&head.rowFusedHalf; break;
		default: break;
		}
		fuse=fused && fused->Active() && gx==w1 && (std::min)(kh[5]/2,gy)==h1;
#ifdef XEFG_LAYER_PROBE
		writeIntermediate=TensorAudit::active;
#endif
#endif
		FlowTensors t{part.tensors};
		auto order = TensorOrder::Planar;
#ifdef XEFG_NATIVE_ACO
		const bool measuredShape=(w1==160 && h1==90) || (w1==240 && h1==135);
		t.reuse=(measuredShape && (NativeAco::UsesSelectedKernels(NativeAco::current) ||
			(NativeAco::ReducedSet() && NativeAco::current==NativeAco::Mode::RowHalf))) ||
			NativeAco::current==NativeAco::Mode::ReuseRefine || NativeAco::ReuseBothChains(NativeAco::current);
		if (NativeAco::RowLayout(route))
		{
			order = TensorOrder::ChannelRow;
			t.storage = port.refineRowTensors;
		}
		if (route == NativeAco::Mode::RefineTile)
		{
			order = TensorOrder::ChannelTile;
			t.storage = port.refineTileTensors;
		}
#endif
		if (!EnsureTensor(t[0], w0, h0, 32, 2, order))
			return Result::Failed;
		for (uint32_t i = 1; i < (t.reuse ? 4u : fuse && !writeIntermediate ? 7u : 8u); i++)
			if (!EnsureTensor(t[i], w1, h1, 64, 2, order))
				return Result::Failed;

		auto list = r.list;
		if (!Repacked(part, r.path) && !RepackRefine(list, c, k32))
			return Result::Failed;

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): refinement flow net {}x{} -> {}x{} on the port's kernels",
				PathName(r.path), w0, h0, w1, h1);
		}

		UavBarrier(list);

		// 16432: warped features + 1/4 flow + t -> 32 channels, on wave matrices or (one thread per pixel and 16
		// channels) dot products
		uint32_t c0[16] = {};
		std::copy_n(k0.begin(), 12, c0);
		c0[12] = t[0].padded, c0[13] = (w0 + 15) / 16;
#ifdef XEFG_NATIVE_ACO
		const auto& inputKernel = K(in.data);
		const auto& inputPipe = order == TensorOrder::ChannelRow ? inputKernel.refineRow :
			order == TensorOrder::ChannelTile ? inputKernel.refineTile : inputKernel.dedicated;
		if (order != TensorOrder::Planar && !inputPipe.Active()) return Result::Failed;
		if (!EdgePass(list,inputPipe,c0,{part.weights[0].Get(),part.params[0].Get(),t[0].buffer.Get()},{{0,1,flow},{0,2,features}},
			"refine",0,order == TensorOrder::ChannelRow ? 820 : order == TensorOrder::ChannelTile ? 830 : 543,(w0+7)/8,(h0+3)/4,1))
#endif
		{
			const bool native0 = BindPass(list, K(in.data), c0, {{3,false,part.weights[0].Get()},
				{4,false,part.params[0].Get()},{5,true,t[0].buffer.Get()}}, {{1,1,flow},{2,2,features}},
				r.path == Path::AmdIntrinsics ? 6 : 0);
			if (native0) { PROBE_COUNT_BEGIN(list, 200); }
			PROBE_BEGIN(list, "refine", 0);
			if (r.path == Path::DotProduct)
				dispatch(list, (w0 * h0 + 63) / 64, 32 / 16, 1);
			else
				dispatch(list, (c0[13] * h0 + 3) / 4, 1, 1);
			if (native0) { PROBE_COUNT_END(list); }
			PROBE_END(list);
		}
		PROBE_TENSOR(list, "refine", t[0]);
		UavBarrier(list);

		// 20336 and 20832 x6
		for (uint32_t i = 1; i < (fuse ? 7u : 8u); i++)
			RecordConv(list, r.path, K(i == 1 ? convDown.data : conv.data),
				Config(r.path, i == 1 ? ConvKind::Stride2In32 : ConvKind::In64, sizeClass), t[i - 1], t[i],
				part.weights[i].Get(), part.params[i].Get(), (*k[i])[9], (*k[i])[10], c[i].shader->clamp, "refine", i);

#ifdef XEFG_NATIVE_ACO
		if (fuse)
		{
			NativeArgs args{w1,h1,t[6].padded,t[6].rows,(*k[7])[9],(*k[7])[10],c[7].shader->clamp,
				kh[2],kh[7],kh[8],t[1].padded,t[1].rows,UINT(writeIntermediate)};
			args.Buffer(0,part.weights[7].Get());
			args.Buffer(1,part.params[7].Get());
			args.Buffer(2,writeIntermediate ? t[7].buffer.Get() : t[6].buffer.Get());
			args.Buffer(3,t[6].buffer.Get());
			args.Buffer(4,t[1].buffer.Get());
			args.Bind(list,*fused,5);
			setTable(list,1,headWeights);
			setTable(list,2,headBias);
			setTable(list,4,out);
			PROBE_BEGIN(list,"refine",7);
			PROBE_COUNT_BEGIN(list,fused->resource>=622 ? 860+fused->resource-622 : 840+fused->resource-618);
			dispatch(list,(w1+15)/16,(h1+3)/4,1);
			PROBE_COUNT_END(list);
			PROBE_END(list);
			PROBE_TENSOR_IF(writeIntermediate,list,"refine",t[7]);
			UavBarrier(list);
			AUDIT_SDK(list,"refine-head",out,(std::min)(2*w1,kh[2]),kh[2],2*h1);
			return Result::Done;
		}
#endif
		// 5860: head on (last + first 64-channel tensor) -> XeFG's flow buffer
		uint32_t ch[16] = {};
		std::copy_n(kh.begin(), (std::min)(kh.size(), size_t(12)), ch);
		// XeFG's threads: 8 x 8 per group of its dispatch
		ch[12] = t[7].padded, ch[13] = t[1].padded, ch[14] = h1, ch[15] = gx | gy << 16;
#ifdef XEFG_NATIVE_ACO
		const bool matrix=order == TensorOrder::ChannelRow || head.alternate.Active();
		const auto& pipeline=order == TensorOrder::ChannelRow ? head.refineRow :
			order == TensorOrder::ChannelTile ? head.refineTile : matrix ? head.alternate : head.dedicated;
		if (order != TensorOrder::Planar && !pipeline.Active()) return Result::Failed;
		const UINT height=(std::min)(kh[5]/2,gy);
		if (!EdgePass(list,pipeline,ch,{t[7].buffer.Get(),t[1].buffer.Get()},{{0,1,headWeights},{0,2,headBias},{0,4,out}},
			"refine",8,order == TensorOrder::ChannelRow ? 828 : order == TensorOrder::ChannelTile ? 838 : matrix ? 790 : 544, matrix ? (gx+15)/16 : (gx*height+7)/8, matrix ? (height+3)/4 : 1,1))
#endif
		{
			const bool native8 = BindPass(list, K(PortRefineHead), ch, {{1,true,t[7].buffer.Get()},
				{2,true,t[1].buffer.Get()}}, {{3,1,headWeights},{4,2,headBias},{5,4,out}});
			if (native8) { PROBE_COUNT_BEGIN(list, 208); }
			PROBE_BEGIN(list, "refine", 8);
			dispatch(list, (gx * (std::min)(kh[5] / 2, gy) * 4 + 63) / 64, 1, 1);
			if (native8) { PROBE_COUNT_END(list); }
			PROBE_END(list);
		}
		UavBarrier(list);
		AUDIT_SDK(list,"refine-head",out,(std::min)(2*gx,kh[2]),kh[2],2*(std::min)(kh[5]/2,gy));
		return Result::Done;
	}

	// The U-Net's layers: channels, kind, the layer whose output an up layer adds (-1: XeFG's input texture)
	enum class UNetKind : uint8_t { Pool, Conv, Up };

	struct UNetLayer
	{
		uint32_t cin, cout;
		UNetKind kind;
		int skip;
	};

	constexpr UNetLayer UNetDefs[UNetLayers] = {
		{ 16, 16, UNetKind::Pool, 0 }, { 16, 32, UNetKind::Pool, 0 }, { 32, 64, UNetKind::Pool, 0 },
		{ 64, 128, UNetKind::Pool, 0 }, { 128, 64, UNetKind::Conv, 0 }, { 64, 64, UNetKind::Up, 2 },
		{ 64, 32, UNetKind::Conv, 0 }, { 32, 32, UNetKind::Up, 1 }, { 32, 16, UNetKind::Conv, 0 },
		{ 16, 16, UNetKind::Up, 0 }, { 16, 16, UNetKind::Conv, 0 }, { 16, 16, UNetKind::Up, -1 },
	};

	// XeFG's U-Net weights -> the port's tiles, its scales and biases -> one buffer per layer (scale, then bias)
	bool RepackUNet(ID3D12GraphicsCommandList* list, const std::vector<Capture>& c, bool k32)
	{
		auto& part = CurrentPort().unet;
		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto w = Descriptor(c[i], Srv, 1), scale = Descriptor(c[i], Srv, 2), bias = Descriptor(c[i], Srv, 3);
			if (!w.ptr || !scale.ptr || !bias.ptr)
				return false;

			const auto& d = UNetDefs[i];
			const uint32_t dwords = d.cout * d.cin * (k32 ? 6 * 2 : 9) / 4;
			if (!CreateLayer(part, i, uint64_t(dwords) * 4, d.cout * 8))
				return false;

			Repack(list, k32 ? K(PortRepackUNetK32) : K(PortRepackUNet), part.weights[i].Get(), dwords, d.cout, d.cin, 0,
				w);
			Repack(list, K(PortRepackUNetParams), part.params[i].Get(), 2 * d.cout, d.cout, 0, 0, scale, bias);
		}
		ToRead(list, part, k32);
		return true;
	}

	// The captured U-Net, the port's way: XeFG's input texture (R81, half resolution, 16 channels) -> its output
	// texture, the 11 textures between them (read by nothing else) stay unwritten. Failed: nothing recorded
	Result RecordUNet(Recording& r)
	{
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))) || !Prepare(device.Get()))
			return Result::Failed;

		const auto& c = r.captured;
		const auto input = Descriptor(c[0], Srv, 0), output = Descriptor(c[11], Uav, 0);
		const std::vector<uint32_t>* k[UNetLayers];
		for (uint32_t i = 0; i < UNetLayers; i++)
			if (k[i] = Constants(c[i]); !k[i] || k[i]->size() < 2)
				return Result::Failed;
		if (!input.ptr || !output.ptr)
			return Result::Failed;

		// Sizes from the input's: pooling halves (rounding up), up layers take their skip's; XeFG's constants hold each
		// layer's input size for the pooling ones and the output size for the others
		const uint32_t W = (*k[0])[0], H = (*k[0])[1];
#ifdef XEFG_NATIVE_ACO
		const NativeAco::ScopedGridRoute gridRoute(NativeAco::Stage::UNet,W,H);
#endif
		const int sizeClass = UNetSizeClass(W, H);
		const bool dot = r.path == Path::DotProduct;
		const auto& variants = UNetVariants(r.path)[sizeClass];
		const auto& dots = (port.dxilDots ? PortUNetDotDxilLayers : PortUNetDotLayers)[port.dotTable][sizeClass];
		// A layer's kernel, and whether it computes the up layer's input itself
		const auto blobOf = [&](uint32_t i)
			{ return dot ? Blob{ dots[i].blob, dots[i].size } : Blob{ variants[i].blob, variants[i].size }; };
		const auto fused = [&](uint32_t i) { return dot ? dots[i].fused : variants[i].fused; };
		auto& part = port.unet;
		Tensor* layers[UNetLayers];
		for (UINT i = 0; i < UNetLayers; ++i)
			layers[i] = &part.tensors[i];
#ifdef XEFG_NATIVE_ACO
		// Once the skip has been consumed, its zero-bordered buffer can hold
		// the next convolution on that grid. Layers 6 and 8 use half the channels.
		Tensor decoderViews[3];
		const bool reuseSkips = NativeAco::current == NativeAco::Mode::ReuseTailRows;
#endif
		uint32_t widths[UNetLayers], heights[UNetLayers];
		uint32_t w = W, h = H;
		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto& d = UNetDefs[i];
			if (d.kind == UNetKind::Pool && ((*k[i])[0] != w || (*k[i])[1] != h))
				return Result::Failed;
			if (d.kind == UNetKind::Pool)
				w = (w + 1) / 2, h = (h + 1) / 2;
			else if (d.kind == UNetKind::Up)
				w = d.skip < 0 ? W : widths[d.skip], h = d.skip < 0 ? H : heights[d.skip];
			if (d.kind != UNetKind::Pool && ((*k[i])[0] != w || (*k[i])[1] != h))
				return Result::Failed;
			widths[i] = w, heights[i] = h;
		}

		// The SPIR-V paths' up pass is PortUNetUp.comp
		const bool vulkan = r.path == Path::CooperativeMatrix || (dot && !port.dxilDots);
		const Blob upKernel = vulkan ? B(PortUNetUpCoop) : B(PortUNetUp);
		const Blob upTexKernel = vulkan ? B(PortUNetUpTexCoop) : B(PortUNetUpTex);
		const bool k32 = K32(r.path);
		std::vector<Blob> wanted = { k32 ? B(PortRepackUNetK32) : B(PortRepackUNet), B(PortRepackUNetParams), upKernel,
			upTexKernel };
		for (uint32_t i = 0; i < UNetLayers; i++)
			wanted.push_back(blobOf(i));
		if (!Ready(device.Get(), wanted))
			return Result::NotReady;

		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto& d = UNetDefs[i];
			bool needUp = !fused(i);
#ifdef XEFG_NATIVE_ACO
			if (i==5 && r.path==Path::AmdIntrinsics && K(variants[i].blob).splitUp.Active()) needUp=true;
#endif
#ifdef XEFG_LAYER_PROBE
			needUp=needUp || TensorAudit::EdgesEnabled();
#endif
			if (d.kind == UNetKind::Up && needUp && !EnsureTensor(part.ups[i], widths[i], heights[i], d.cin, 4))
				return Result::Failed;
#ifdef XEFG_NATIVE_ACO
			if (reuseSkips && (i == 6 || i == 8 || i == 10))
			{
				const UINT slot = (i - 6) / 2;
				auto& view = decoderViews[slot];
				view = part.tensors[2 - slot];
				view.channels = d.cout;
				layers[i] = &view;
				continue;
			}
#endif
			if (i < UNetLayers - 1 && !EnsureTensor(part.tensors[i], widths[i], heights[i], d.cout, 4))
				return Result::Failed;
		}

		auto list = r.list;
		if (!Repacked(part, r.path) && !RepackUNet(list, c, k32))
			return Result::Failed;

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): fusion U-Net {}x{} on the port's kernels",
				PathName(r.path), W, H);
		}

		UavBarrier(list);

		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto& d = UNetDefs[i];
			const auto& v = variants[i];
			const Tensor* in = i > 0 ? layers[i - 1] : nullptr;
			const Tensor* skip = d.kind == UNetKind::Up && d.skip >= 0 ? layers[d.skip] : nullptr;

#ifdef XEFG_NATIVE_ACO
			if (i<=3 && r.path==Path::AmdIntrinsics &&
				(K(v.blob).alternate.Active() || (NativeAco::ReducedSet() && K(v.blob).columnPool.Active())))
			{
				const auto& dst=*layers[i];
				const auto& kernel=K(v.blob);
				const bool measuredShape=(W==1280 && H==720) || (W==1920 && H==1080);
				const bool twoBlocks=(kernel.poolPairs.Active() || (NativeAco::ReducedSet() && i >= 2 && kernel.columnPool.Active())) &&
					(NativeAco::ReducedSet() || !NativeAco::UsesSelectedKernels(NativeAco::current) || measuredShape);
				const UINT blocksPerWave=twoBlocks ? 2 : 1;
				const UINT channelWaves=(std::min)(4u,dst.channels/(16*blocksPerWave));
				const UINT tileHeight=(4/channelWaves)*(kernel.imagePair.Active() ? 2 : 1);
				const auto& columns=kernel.parityPool.Active() ? kernel.parityPool : kernel.directPool.Active() ? kernel.directPool : kernel.columnPool;
				const bool columnPool=columns.Active() && (i<2 || twoBlocks);
				const auto& pool=columnPool ? columns : kernel.imageRow.Active() ? kernel.imageRow : kernel.imagePair.Active() ? kernel.imagePair :
					twoBlocks ? kernel.poolPairs : kernel.alternate;
				NativeArgs args{dst.width,dst.height,dst.padded,dst.rows,in?in->width:W,in?in->height:H,
					in?in->padded:0,in?in->rows:0};
				args.Buffer(0,part.weights[i].Get());
				args.Buffer(1,part.params[i].Get());
				args.Buffer(2,dst.buffer.Get());
				if (in) args.Buffer(3,in->buffer.Get());
				args.Bind(list,pool,in?4:3);
				if (!in) setTable(list,1,input);
				PROBE_BEGIN(list,"unet",i);
				PROBE_COUNT_BEGIN(list,columnPool ? (pool.resource>=676 ? 1180 : pool.resource>=672 ? 1170 : 1020)+i : pool.resource==632 ? 930 : pool.resource==633 ? 931 : (twoBlocks ? 870 : 720)+i);
				dispatch(list,(dst.width+15)/16,(dst.height+tileHeight-1)/tileHeight,dst.channels/(channelWaves*blocksPerWave*16));
				PROBE_COUNT_END(list);
				PROBE_END(list);
				PROBE_TENSOR(list,"unet",dst);
				UavBarrier(list);
				continue;
			}
			const bool nativeSize = (W == 1280 && H == 720) || (W == 1920 && H == 1080) ||
				NativeAco::Strict();
			if (i == 11 && r.path == Path::AmdIntrinsics && (NativeAco::playerDedicated || WaveMatrix::Layout() == WaveMatrix::AmdLayout::Rdna4) &&
				nativeSize)
			{
				auto& kernel = port.kernels.at(v.blob);
				const bool cells = kernel.dedicated.Active();
				auto* pipeline=cells ? &kernel.dedicated : &kernel.tail;
				UINT rows=cells ? 16 : 8, columns=cells ? 16 : 32, query=cells ? 511 : i;
				for (size_t j=0;j<std::size(tailKernels);++j)
				{
					if (!kernel.tailVariants[j].Active()) continue;
					pipeline=&kernel.tailVariants[j];
					rows=tailKernels[j].rows;
					columns=tailKernels[j].columns;
					query=tailKernels[j].query;
					break;
				}
				auto& tail=*pipeline;
#ifdef XEFG_LAYER_PROBE
				if (!tail.Active() && v.fused && !r.strict && TensorAudit::EdgesEnabled())
				{
					const Tensor& up=part.ups[i];
					const auto& original=K(upTexKernel.data);
					const UINT shape[]{up.width,up.height,up.padded,up.rows,in->padded,in->rows,0,0,0,0,0,0};
					setRootSignature(list,original.rootSignature.Get());
					setPipelineState(list,original.pso.Get());
					setConstants(list,0,12,shape,0);
					setUav(list,1,in->buffer->GetGPUVirtualAddress());
					setUav(list,2,in->buffer->GetGPUVirtualAddress());
					setUav(list,3,up.buffer->GetGPUVirtualAddress());
					setTable(list,4,input);
					dispatch(list,(up.width*up.height+63)/64,1,1);
					PROBE_TENSOR(list,"up-final",up);
					UavBarrier(list);
				}
#endif
				if (tail.Active())
				{
					const auto& up = part.ups[i];
					bool audit = false;
#ifdef XEFG_LAYER_PROBE
					audit = TensorAudit::active && (!v.fused || TensorAudit::EdgesEnabled());
#endif
					NativeArgs args{W, H, in->padded, audit ? up.padded : 0};
					ID3D12Resource* buffers[]{in->buffer.Get(), part.weights[i].Get(), part.params[i].Get(),
						audit ? up.buffer.Get() : in->buffer.Get()};
					for (UINT j = 0; j < 4; ++j)
						args.Buffer(j, buffers[j]);
					auto* scope = DirectOutput::Scope::current;
					r.diagTail = tail.resource;
                    r.diagHeap = r.activeHeap != nullptr; r.diagMark = r.markedWidth;
                    r.diagTailReason = !scope ? "no-direct-scope" : !scope->fuseTail ? "frame-gate" :
                        !r.activeHeap ? "no-sdk-heap" : (r.markedWidth!=3840 && !r.plainTailWidth) ? "feature-geometry" :
                        audit ? "tensor-audit" : tail.resource!=680 ? "different-tail" : "tail-grid";
					const CellTail* cell = nullptr;
					if (scope && scope->cellTailWidth && !NativeAco::ReducedSet() && tail.resource == 508 && columns == 16)
						for (const auto& spec : cellTails)
							if (scope->cellTailWidth == spec.width && r.plainTailWidth == spec.width &&
								W * 2 == spec.width && H * 2 == spec.height)
								cell = &spec;
					const bool compatibleTail =
						(W == 1920 && H == 1080 && (r.markedWidth == 3840 || r.plainTailWidth == 3840)) ||
						(W == 1280 && H == 720 && r.plainTailWidth == 2560);
					const bool qhdTail = !NativeAco::ReducedSet() && W == 1280 && H == 720 && tail.resource == 681;
					if (scope && scope->fuseTail && r.activeHeap && !audit && rows == 16 &&
						(cell || (compatibleTail && (tail.resource == 680 || qhdTail) && columns == 32)))
					{
						auto& pending = r.tail;
						r.diagTailReason = "pending-compose";
						pending.pso = tail.pso.Get();
						pending.columns = columns;
						pending.cell = cell;
						pending.root = tail.root.Get();
						pending.heap = r.activeHeap;
						pending.skip = input;
						pending.output = output;
						std::copy_n(args.words, pending.words.size(), pending.words.begin());
						for (size_t j = 0; j < pending.addresses.size(); ++j)
							pending.addresses[j] = buffers[j]->GetGPUVirtualAddress();
						continue;
					}
					args.Bind(list, tail, 4);
					setTable(list, 1, input);
					setTable(list, 4, output);
					PROBE_BEGIN(list, "unet", i);
					PROBE_COUNT_BEGIN(list, query);
					dispatch(list,(W+columns-1)/columns,(H+rows-1)/rows,1);
					PROBE_COUNT_END(list);
					PROBE_END(list);
					PROBE_TENSOR_IF(audit, list, v.fused ? "up-final" : "up", up);
					UavBarrier(list);
					if (!std::exchange(tail.logged, true))
						Log::Info("{} ACO dispatch U-Net {} {}x{}, fused upsample and convolution", NativeAco::TargetName(WaveMatrix::Layout()), i, W, H);
					continue;
				}
			}
#endif
#ifdef XEFG_NATIVE_ACO
			if (i==5 && r.path==Path::AmdIntrinsics && K(v.blob).splitUp.Active())
			{
				const auto& pipeline=K(v.blob);
				const auto& up=part.ups[i];
				const auto& dst=*layers[i];
				NativeArgs resize{up.width,up.height,up.padded,up.rows,in->width,in->height,
					in->padded,in->rows,skip->padded,skip->rows};
				resize.Buffer(0,in->buffer.Get());
				resize.Buffer(1,skip->buffer.Get());
				resize.Buffer(2,up.buffer.Get());
				resize.Bind(list,pipeline.splitUp,3);
				PROBE_BEGIN(list,"up",i);
				PROBE_COUNT_BEGIN(list,850);
				dispatch(list,(up.width+16)/16,(up.height+8)/8,up.channels/16);
				PROBE_COUNT_END(list);
				PROBE_END(list);
				PROBE_TENSOR(list,"up",up);
				UavBarrier(list);
				NativeArgs conv{dst.width,dst.height,dst.padded,dst.rows,up.width,up.height,up.padded,up.rows};
				conv.Buffer(0,part.weights[i].Get());
				conv.Buffer(1,part.params[i].Get());
				conv.Buffer(2,dst.buffer.Get());
				conv.Buffer(3,up.buffer.Get());
				conv.Bind(list,pipeline.splitConv,4);
				PROBE_BEGIN(list,"unet",i);
				PROBE_COUNT_BEGIN(list,851);
				dispatch(list,(dst.width+15)/16,(dst.height+3)/4,1);
				PROBE_COUNT_END(list);
				PROBE_END(list);
				PROBE_TENSOR(list,"unet",dst);
				UavBarrier(list);
				continue;
			}
			if (i >= 2 && i <= 10 && r.path == Path::AmdIntrinsics &&
				(K(v.blob).dedicated.Active() || (NativeAco::ReducedSet() &&
					(K(v.blob).columnLoad.Active() || K(v.blob).paddedDecoder.Active()))))
			{
				const auto& dst = *layers[i];
				const auto& intermediate = part.ups[i];
				bool audit = false;
#ifdef XEFG_LAYER_PROBE
				audit = skip && TensorAudit::active;
#endif
				const UINT channels = (std::min)(4u,dst.channels/16), tileWidth = 16/channels;
				NativeArgs a{dst.width,dst.height,dst.padded,dst.rows,in->width,in->height,in->padded,in->rows,
					skip ? skip->padded : 0,skip ? skip->rows : 0,audit ? intermediate.padded : 0,audit ? intermediate.rows : 0};
				a.Buffer(0,part.weights[i].Get());
				a.Buffer(1,part.params[i].Get());
				a.Buffer(2,dst.buffer.Get());
				a.Buffer(3,in->buffer.Get());
				if (skip)
				{
					a.Buffer(4,skip->buffer.Get());
					a.Buffer(5,audit ? intermediate.buffer.Get() : in->buffer.Get());
				}
				const auto& kernel=K(v.blob);
				const bool packed=kernel.channel.Active();
				const auto& decoder=kernel.shiftDecoder.Active() ? kernel.shiftDecoder :
					kernel.paddedDecoder.Active() ? kernel.paddedDecoder : kernel.columnDecoder;
				const bool column=kernel.columnLoad.Active();
				const bool stripe=kernel.stripe.Active();
				a.Bind(list,decoder.Active() ? decoder : column ? kernel.columnLoad : packed ? kernel.channel : stripe ? kernel.stripe : kernel.dedicated,skip ? 6 : 4);
				PROBE_BEGIN(list,"unet",i);
				PROBE_COUNT_BEGIN(list,(decoder.Active() ? (decoder.resource>=669 ? 1160 : decoder.resource>=666 ? 1150 : 1040) : column ? 990 : packed ? 800 : stripe ? (skip?650:630) : 510)+i);
				if (packed || stripe || (NativeAco::ReducedSet() && (column || decoder.Active()))) dispatch(list,(dst.width+15)/16,(dst.height+16/channels-1)/(16/channels),dst.channels/(16*channels));
				else dispatch(list,(dst.width+tileWidth-1)/tileWidth,(dst.height+3)/4,dst.channels/(16*channels));
				PROBE_COUNT_END(list);
				PROBE_END(list);
				PROBE_TENSOR_IF(audit,list,"up",intermediate);
				PROBE_TENSOR(list,"unet",dst);
				UavBarrier(list);
				continue;
			}
#endif
			if (d.kind == UNetKind::Up && !fused(i))
			{
				// skip + upsampled previous output -> the conv's input
				const Tensor& up = part.ups[i];
				const auto& upPipeline = K((skip ? upKernel : upTexKernel).data);
				const uint32_t ku[12] = { up.width, up.height, up.padded, up.rows, in->padded, in->rows,
					skip ? skip->padded : 0, skip ? skip->rows : 0, 0, 0, 0, 0 };
#ifdef XEFG_NATIVE_ACO
				const bool nativeUp = skip && r.path == Path::AmdIntrinsics && upPipeline.unet.Active() &&
					(!NativeAco::Fast());
				if (nativeUp)
				{
					NativeArgs args;
					std::copy_n(ku, 8, args.words);
					args.Buffer(1, in->buffer.Get());
					args.Buffer(2, skip->buffer.Get());
					args.Buffer(3, up.buffer.Get());
					args.Bind(list, upPipeline.unet, 4);
					PROBE_COUNT_BEGIN(list, 300+i);
				}
				else
#endif
				{
					Use(list, upPipeline);
					setConstants(list, 0, 12, ku, 0);
					setUav(list, 1, in->buffer->GetGPUVirtualAddress());
					setUav(list, 2, (skip ? skip : in)->buffer->GetGPUVirtualAddress());
					setUav(list, 3, up.buffer->GetGPUVirtualAddress());
					if (!skip)
						setTable(list, 4, input);
				}
				PROBE_BEGIN(list, "up", i);
				dispatch(list, (up.width * up.height + 63) / 64, d.cin / 16, 1);
#if defined(XEFG_NATIVE_ACO) && defined(XEFG_LAYER_PROBE)
				if (nativeUp) PROBE_COUNT_END(list);
#endif
				PROBE_END(list);
				PROBE_TENSOR(list, "up", up);
				UavBarrier(list);
				in = &up;
			}

#ifdef XEFG_NATIVE_ACO
			if (i >= 2 && i <= 10 && r.path == Path::AmdIntrinsics && K(v.blob).unet.Active() &&
				(!NativeAco::Fast() || (i <= 3 && nativeSize)))
			{
				const auto& dst = *layers[i];
				const bool pooling = d.kind == UNetKind::Pool;
				const UINT cw = pooling ? 2 * dst.width : dst.width, ch = pooling ? 2 * dst.height : dst.height;
				const UINT tiles = (cw+15)/16, nx = pooling ? tiles : (tiles+1)/2;
				NativeArgs args{cw, ch, dst.padded, nx, in->rows, in->padded, dst.width, dst.height,
					dst.rows, dst.height};
				args.Buffer(1, in->buffer.Get());
				args.Buffer(2, part.weights[i].Get());
				args.Buffer(3, part.params[i].Get());
				args.Buffer(4, part.params[i].Get(), d.cout * 4);
				args.Buffer(5, dst.buffer.Get());
				args.Bind(list, K(v.blob).unet, 6);
				PROBE_BEGIN(list, "unet", i);
				PROBE_COUNT_BEGIN(list, i);
				dispatch(list, (nx * dst.height + 3) / 4, (d.cout / 16 + 1) / 2, 1);
				PROBE_COUNT_END(list);
				PROBE_END(list);
				PROBE_TENSOR(list, "unet", dst);
				UavBarrier(list);
				continue;
			}
			if (i <= 1 && r.path == Path::AmdIntrinsics && (NativeAco::playerDedicated || WaveMatrix::Layout() == WaveMatrix::AmdLayout::Rdna4) &&
				nativeSize)
			{
				auto& k=port.kernels.at(v.blob);
				if (k.dedicated.Active())
				{
					const auto& dst=*layers[i];
					NativeArgs args{dst.width,dst.height,dst.padded,dst.rows,in ? in->padded : 0,dst.channels};
					args.Buffer(0,part.weights[i].Get());
					args.Buffer(1,part.params[i].Get());
					args.Buffer(2,dst.buffer.Get());
					if (in) args.Buffer(3,in->buffer.Get());
					args.Bind(list,k.dedicated,in?4:3);
					if (!in) setTable(list,1,input);
					PROBE_BEGIN(list,"unet",i);
					PROBE_COUNT_BEGIN(list,550+i);
					dispatch(list,(dst.width+7)/8,(dst.height+7)/8,dst.channels/16);
					PROBE_COUNT_END(list);
					PROBE_END(list);
					PROBE_TENSOR(list,"unet",dst);
					UavBarrier(list);
					continue;
				}
				auto& pool=k.pool;
				if (pool.Active())
				{
					const auto& dst = *layers[i];
					struct Args
					{
						uint64_t weights, params, output;
						uint32_t width, height, pitch, inputPitch;
						uint64_t previous;
						uint32_t outputRows;
					};
					static_assert(offsetof(Args, outputRows) == 48);
					const Args args{part.weights[i]->GetGPUVirtualAddress(), part.params[i]->GetGPUVirtualAddress(),
						dst.buffer->GetGPUVirtualAddress(), dst.width, dst.height, dst.padded, i ? layers[0]->padded : 0,
						i ? layers[0]->buffer->GetGPUVirtualAddress() : 0, dst.rows};
					setRootSignature(list, pool.root.Get());
					setPipelineState(list, pool.pso.Get());
					setConstants(list, 0, i ? 13 : 9, &args, 0);
					setTable(list, 1, input);
					setUav(list, 2, args.output);
					PROBE_BEGIN(list, "unet", i);
					PROBE_COUNT_BEGIN(list, i);
					dispatch(list, (dst.width + 15) / 16, (dst.height + 1) / 2, dst.channels / 16);
					PROBE_COUNT_END(list);
					PROBE_END(list);
					PROBE_TENSOR(list, "unet", dst);
					UavBarrier(list);
					if (!std::exchange(pool.logged, true))
						Log::Info("{} ACO dispatch U-Net {} {}x{}, 128 threads", NativeAco::TargetName(WaveMatrix::Layout()), i, W, H);
					continue;
				}
			}
#endif
			// Conv positions in units of MT x 16 pixels of a row, or (pooling, fused up) 16 pixels x MT rows; the dot
			// product kernels have no units
			const bool pool = d.kind == UNetKind::Pool, vertical = pool || fused(i);
			const uint32_t outW = widths[i], outH = heights[i];
			const uint32_t convW = pool ? 2 * outW : outW, convH = pool ? 2 * outH : outH;
			const uint32_t tilesX = (convW + 15) / 16;
			const uint32_t unitsX = dot ? 0 : vertical ? tilesX : (tilesX + v.MT - 1) / v.MT;
			const uint32_t unitsY = dot ? 0 : pool ? outH : vertical ? (convH + v.MT - 1) / v.MT : convH;
			const Tensor* out = i < UNetLayers - 1 ? layers[i] : nullptr;
			const uint32_t kc[12] = { convW, convH, out ? out->padded : 0, unitsX, in ? in->rows : 0, in ? in->padded : 0,
				outW, outH, out ? out->rows : 0, unitsY, skip ? skip->padded : 0, skip ? skip->rows : 0 };
			const auto params = part.params[i]->GetGPUVirtualAddress();
			Use(list, K(blobOf(i).data));
			setConstants(list, 0, 12, kc, 0);
			setUav(list, 1, (in ? in->buffer : port.magic)->GetGPUVirtualAddress());
			setSrv(list, 2, part.weights[i]->GetGPUVirtualAddress());
			setSrv(list, 3, params);
			setSrv(list, 4, params + d.cout * 4);
			setUav(list, 5, (out ? out->buffer : port.magic)->GetGPUVirtualAddress());
			UINT slot = 6;
			if (i == 0 || (fused(i) && !skip))
				setTable(list, slot++, input);
			else if (fused(i))
				setUav(list, slot++, skip->buffer->GetGPUVirtualAddress());
			if (!out)
				setTable(list, slot++, output);
			if (r.path == Path::AmdIntrinsics)
				setUav(list, slot++, port.magic->GetGPUVirtualAddress());
			PROBE_BEGIN(list, "unet", i);
			if (dot)
				dispatch(list, UNetDotGroups(dots[i], outW, outH), d.cout / (dots[i].OC * dots[i].OSPLIT), 1);
			else
				dispatch(list, (unitsX * unitsY + v.WAVES - 1) / v.WAVES, d.cout / 16 / v.NT, 1);
			PROBE_END(list);
			PROBE_TENSOR_IF(out, list, "unet", *out);
			UavBarrier(list);
		}
		return Result::Done;
	}

	void Apply(ID3D12GraphicsCommandList* list, ID3D12RootSignature* rootSignature, ID3D12PipelineState* pso,
		const RootArguments& args)
	{
		if (rootSignature)
			setRootSignature(list, rootSignature);
		for (UINT i = 0; i < args.size(); ++i)
		{
			const auto& a = args[i];
			switch (a.type)
			{
			case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE: setTable(list, i, { a.value }); break;
			case D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS:
				setConstants(list, i, UINT(a.constants.size()), a.constants.data(), 0);
				break;
			case D3D12_ROOT_PARAMETER_TYPE_CBV: setCbv(list, i, a.value); break;
			case D3D12_ROOT_PARAMETER_TYPE_SRV: setSrv(list, i, a.value); break;
			case D3D12_ROOT_PARAMETER_TYPE_UAV: setUav(list, i, a.value); break;
			}
		}
		if (pso)
			setPipelineState(list, pso);
	}

	void FinishTail(Recording& r, const char* why)
	{
		auto& t = r.tail;
		if (!t.pso) return;
        r.diagReplay = why;
		setRootSignature(r.list, t.root);
		setPipelineState(r.list, t.pso);
		setConstants(r.list, 0, UINT(t.words.size()), t.words.data(), 0);
		setTable(r.list, 1, t.skip);
		setTable(r.list, 4, t.output);
		dispatch(r.list, (t.words[0] + t.columns - 1) / t.columns, (t.words[1] + 15) / 16, 1);
		UavBarrier(r.list);
#ifdef XEFG_LAYER_PROBE
		LayerProbe::CaptureTail(r.list, t.transition.Transition.pResource, barrier);
#endif
		if (t.transition.Transition.pResource)
			barrier(r.list, 1, &t.transition);
		t = {};
		Apply(r.list, r.rootSignature, r.pso, r.args);
	}

    void STDMETHODCALLTYPE ObserveFullCopy(ID3D12GraphicsCommandList* list, ID3D12Resource* dst, ID3D12Resource* src)
    {
        if (auto* r=On(list); r && r->strict) {
            ++r->copies;
            r->copiedFrame = src && dst && src == r->cutSource && dst == r->cutTarget;
        }
        Original<decltype(&ObserveFullCopy), CopyFull>{}(list,dst,src);
    }
    void STDMETHODCALLTYPE ObserveIndirect(ID3D12GraphicsCommandList* list,ID3D12CommandSignature* sig,UINT count,ID3D12Resource* args,UINT64 offset,ID3D12Resource* counts,UINT64 countOffset)
    {
        if (auto* r=On(list)) r->indirectWork=true;
        Original<decltype(&ObserveIndirect), IndirectCall>{}(list,sig,count,args,offset,counts,countOffset);
    }
    void STDMETHODCALLTYPE ObserveBundle(ID3D12GraphicsCommandList* list,ID3D12GraphicsCommandList* bundle)
    {
        if (auto* r=On(list)) r->indirectWork=true;
        Original<decltype(&ObserveBundle), BundleCall>{}(list,bundle);
    }

	void STDMETHODCALLTYPE HookResourceBarrier(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers)
	{
#ifdef XEFG_LAYER_PROBE
		if (ProjectionAudit::pending && On(list)) ProjectionAudit::Observe(list, count, barriers, barrier);
#endif
		if (auto* r = On(list); r && r->tail.pso)
		{
			if (!r->tail.transition.Transition.pResource && count == 1 &&
				barriers->Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && !barriers->Flags)
			{
				const auto& t = barriers->Transition;
				if (t.pResource && t.Subresource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES &&
					t.StateBefore == D3D12_RESOURCE_STATE_UNORDERED_ACCESS && t.StateAfter == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
				{
					const auto desc = t.pResource->GetDesc();
					const UINT w = r->tail.words[0], h = r->tail.words[1];
					if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width == w &&
						desc.Height >= h && desc.Height <= ((h + 15u) & ~15u) &&
						desc.DepthOrArraySize == 1 && desc.SampleDesc.Count == 1)
					{
						r->tail.transition = *barriers;
						return;
					}
				}
			}
			FinishTail(*r, "barrier-before-compose");
		}
		barrier(list, count, barriers);
	}

	// XeFG's own dispatches as captured, when the port can't take them
	void Replay(Recording& r)
	{
		for (const auto& c : r.captured)
		{
			Apply(r.list, c.rootSignature, c.pso, c.args);
			dispatch(r.list, c.groups[0], c.groups[1], c.groups[2]);
			UavBarrier(r.list);
		}
	}

	// The captured dispatches are a whole part: first, down, 6 convs, head (the head is the last one captured)
	bool IsPart(const std::vector<Capture>& c, Layer first)
	{
		if (c.size() != Layers || c[0].shader->layer != first || c[1].shader->layer != Layer(int(first) + 1))
			return false;
		for (uint32_t i = 2; i < 8; i++)
			if (c[i].shader->layer != Layer(int(first) + 2))
				return false;
		return true;
	}

	// The captured dispatches are the whole U-Net (the last one is its second 35852)
	bool IsUNet(const std::vector<Capture>& c)
	{
		if (c.size() != UNetLayers)
			return false;
		for (uint32_t i = 0; i < UNetLayers; i++)
			if (c[i].shader->layer != (i < 11 ? Layer(int(Layer::UNet0) + i) : Layer::UNet9))
				return false;
		return true;
	}

	// What XeFG recorded of a part that didn't match and every pipeline it created: no entry of the part's first shader's
	// size means the pipelines never reached OnPipeline or are other blobs
	void LogSeen(uint32_t part, const std::vector<Capture>& c)
	{
		// The sizes of the part's first layer, in every set
		std::set<size_t> firsts;
		const Layer first = Layer(part == 0 ? int(Layer::CoarseIn) : part == 1 ? int(Layer::RefineIn) : int(Layer::UNet0));
		for (const auto& k : KnownShaders)
			if (k.layer == first)
				firsts.insert(k.size);

		std::string layers;
		for (const auto& cap : c)
			layers += std::format("{}{}", layers.empty() ? "" : ", ", LayerNames[int(cap.shader->layer)]);

		std::vector<Seen> list;
		{
			std::scoped_lock guard(lock);
			list = seen;
		}

		const auto sameSize = std::ranges::count_if(list, [&](const Seen& s) { return firsts.contains(s.size); });
		Log::Info("Network port: {} captured [{}], XeFG created {} distinct compute pipelines, {} of the first shader's sizes "
			"(size:hash, ? unknown)", PartNames[part], layers, list.size(), sameSize);

		std::string line;
		uint32_t n = 0;
		for (const auto& s : list)
		{
			line += std::format("{}{}:{:016x}{}", line.empty() ? "" : " ", s.size, s.hash, s.known ? "" : "?");
			if (++n % 6 == 0 || n == list.size())
			{
				Log::Info("Network port: pipelines {}", line);
				line.clear();
			}
		}
	}

	// A part that didn't match: its captured dispatches run as XeFG recorded them, from now on its shaders are left alone
	void Fail(Recording& r, uint32_t part)
	{
		if (r.strict)
		{
			Log::Error("Full ACO could not record {} ({} captured dispatches)", PartNames[part], r.captured.size());
			r.failed = true;
			r.captured.clear();
			Apply(r.list, r.rootSignature, r.pso, r.args);
			return;
		}
		Log::Error("Network port: XeFG's {} wasn't as expected ({} dispatches), XeFG's shaders run from now on",
			PartNames[part], r.captured.size());
		LogSeen(part, r.captured);
		partOff[part] = true;
		Replay(r);
		r.captured.clear();
		// XeFG's state as it left it
		Apply(r.list, r.rootSignature, r.pso, r.args);
	}

	// Set when the flow upsample runs XeFG's own shader, which can't scale
	std::atomic<bool> flowUnscaled = false;

	// With both flow nets at 0.5 their outputs don't depend on the generated frame: the coarse flow at 1/4 and the
	// refinement's residual at 1/16 are the same for every frame of a pair, and nothing but the nets writes XeFG's two
	// buffers that hold them. So only a pair's first evaluation runs the nets (with what feeds them: the coarse flow's
	// upsamples and the feature warp), the others leave everything from the coarse net's first dispatch up to the flow
	// upsample out and only scale the flows again. This is the pair whose flows the buffers hold
	struct PairFlows
	{
		const void* key = nullptr;
		uint32_t dispatches = 0; // of the flow nets in the first evaluation
		bool strict = false; // both flow nets were recorded with native kernels
	};
	PairFlows pairFlows;
	// XeFG didn't record the flow nets the same way in a later evaluation: every evaluation runs them from then on
	std::atomic<bool> shareOff = false;

	// XeFG recorded something else than the first evaluation's flow nets: the dispatches left out run after all, as
	// XeFG set them up (with the frame's own time, so its flows aren't scaled either)
	void Unshare(Recording& r)
	{
		Log::Error("Network port: XeFG recorded {} dispatches where the pair's first evaluation had {} for its flow nets, "
			"every generated frame runs them from now on", r.skipped.size(), r.span);
		shareOff = true;
		if (r.strict)
		{
			r.failed = true;
			r.skipped.clear();
			r.reuse = r.between = false;
			return;
		}
		for (const auto& c : r.skipped)
		{
			Apply(r.list, c.rootSignature, c.pso, c.args);
			dispatch(r.list, c.groups[0], c.groups[1], c.groups[2]);
			UavBarrier(r.list);
		}
		r.skipped.clear();
		r.reuse = r.between = false;
		r.time = 0.0f;
		// XeFG's state as it left it
		Apply(r.list, r.rootSignature, r.pso, r.args);
	}

	// True for a dispatch of the flow nets that is left out. In the evaluation that runs them it only counts them
	bool Shared(Recording& r, UINT x, UINT y, UINT z)
	{
		if (!r.pair)
			return false;

		const bool first = r.shader && r.shader->layer == Layer::CoarseIn;
		const bool up = r.shader && r.shader->layer == Layer::FlowUp;

		if (!r.reuse)
		{
			if (r.between && up)
				r.between = false;
			else if (r.between)
				r.span++;
			else if (first && r.span == 0)
				r.between = true, r.span = 1;
			return false;
		}

		if (r.between)
		{
			if (up)
			{
				r.between = false;
				if (r.skipped.size() != r.span)
					Unshare(r);
				r.skipped.clear();
				return false;
			}

			r.skipped.push_back({ r.shader, r.rootSignature, r.pso, r.args, { x, y, z } });
			if (r.skipped.size() > r.span)
				Unshare(r);
			return true;
		}

		if (!first || r.left)
			return false;

		r.between = r.left = true;
		r.skipped.push_back({ r.shader, r.rootSignature, r.pso, r.args, { x, y, z } });
		return true;
	}

	// The time XeFG's flow nets take, as their first layers get it in word 11 of their root constants
	constexpr uint32_t NetTime(float time) { return uint32_t(std::clamp(int(time * 127.0f), 0, 127)); }

	// A time to scale the flows to: the first layer of both flow nets gets 0.5 instead, and the flow upsample the scales
	// from the middle frame's flows to the time's. Just before the dispatch, when the shader and its constants are known
	void Retime(Recording& r)
	{
		if (r.time <= 0.0f || !r.shader || flowUnscaled)
			return;

		const Layer layer = r.shader->layer;
		const bool net = layer == Layer::CoarseIn || layer == Layer::RefineIn;
		if (!net && layer != Layer::FlowUp)
			return;

		if (net)
		{
			// Without the upsample that scales, the nets keep the time
			std::scoped_lock guard(lock);
			if (std::ranges::none_of(shaders, [](const auto& s) { return s.second.layer == Layer::FlowUp; }))
				return;
		}

		for (UINT index = 0; index < r.args.size(); ++index)
		{
			auto& arg = r.args[index];
			if (arg.type != D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS)
				continue;

			if (net)
			{
				if (arg.constants.size() != 12 || arg.constants[11] != NetTime(r.time))
					continue;
				arg.constants[11] = NetTime(0.5f);
				r.retimed++;
			}
			else
			{
				// Only flows of nets that ran at 0.5 are the middle frame's
				if (arg.constants.size() != 13 || r.retimed != 2)
					continue;
				const float scales[2] = { 2.0f * r.time, 2.0f * (1.0f - r.time) };
				memcpy(&arg.constants[1], &scales[0], sizeof(float));
				memcpy(&arg.constants[5], &scales[1], sizeof(float));
				r.scaled = true;

				static bool logged = false;
				if (!std::exchange(logged, true))
					Log::Info("Interpolation time: XeFG's flow nets run at 0.5, their flows are scaled to the frame's time");
			}

			setConstants(r.list, index, UINT(arg.constants.size()), arg.constants.data(), 0);
		}
	}

	// The hooks below run for every list of the class, the game's and other mods' too. Unless XeFG records into it
	// they only tail call the original, so hooks behind them see their caller's return address and no frame of the
	// dll's. The recording's work is in functions of its own, which keep the hooks free of anything needing a frame

	__declspec(noinline) ID3D12PipelineState* SetPipelineStateSeen(ID3D12GraphicsCommandList* list,
		ID3D12PipelineState* pso)
	{
		if (auto r = On(list))
		{
            ++r->diagPsoBinds;
			r->pso = pso;
			std::scoped_lock guard(lock);
			auto it = shaders.find(pso);
			r->shader = it == shaders.end() ? nullptr : &it->second;
		}
		if (padSplat)
		{
			std::scoped_lock guard(splatLock);
			for (const auto& splat : splats)
				if (splat.xefg.Get() == pso && splat.padded)
					pso = splat.padded.Get();
		}
		return pso;
	}

	void STDMETHODCALLTYPE HookSetPipelineState(ID3D12GraphicsCommandList* list, ID3D12PipelineState* pso)
	{
		if (On(list) || padSplat)
			pso = SetPipelineStateSeen(list, pso);
		return setPipelineState(list, pso);
	}

	__declspec(noinline) void RootSignatureSeen(Recording& r, ID3D12RootSignature* rootSignature)
	{
		r.rootSignature = rootSignature;
		r.args.clear();
	}

	using ClearUintFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, D3D12_GPU_DESCRIPTOR_HANDLE,
		D3D12_CPU_DESCRIPTOR_HANDLE, ID3D12Resource*, const UINT*, UINT, const D3D12_RECT*);

	void STDMETHODCALLTYPE HookClearUint(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE gpu,
		D3D12_CPU_DESCRIPTOR_HANDLE cpu, ID3D12Resource* resource, const UINT* value, UINT rects, const D3D12_RECT* areas)
	{
#ifdef XEFG_NATIVE_ACO
		auto* scope = DirectOutput::Scope::current;
		auto* r = On(list);
		if (r && r->tail.pso) FinishTail(*r, "clear-before-compose");
		if (r && r->nativeImages && r->activeHeap && scope && resource && resource == scope->scatter && !NativeAco::ReducedSet() &&
			cpu.ptr == scope->scatterViews[1].ptr && value && !(value[0] | value[1] | value[2] | value[3]) && rects == 0)
		{
			const auto cpuBase = r->activeHeap->GetCPUDescriptorHandleForHeapStart().ptr;
			const auto gpuBase = r->activeHeap->GetGPUDescriptorHandleForHeapStart().ptr;
			const auto visible = scope->scatterViews[0].ptr;
			if (visible >= cpuBase && gpu.ptr >= gpuBase && visible - cpuBase == gpu.ptr - gpuBase)
			{
				std::scoped_lock guard(lock);
				auto& pipe = CurrentPort().scatterClear;
				if (!pipe.pso)
				{
					ComPtr<ID3D12Device> device;
					if (SUCCEEDED(list->GetDevice(IID_PPV_ARGS(&device))) && Prepare(device.Get()))
						pipe = NativeAco::Import(device.Get(), 501, ID_ACO_CLEAR_SCATTER, 128, 1);
				}
				if (pipe.pso)
				{
					setRootSignature(list, pipe.root.Get());
					setPipelineState(list, pipe.pso.Get());
					setTable(list, 4, gpu);
					dispatch(list, (2560 * 1440 * 2) / (128 * 4 * 4), 1, 1);
					Apply(list, r->rootSignature, r->pso, r->args);
					return;
				}
			}
		}
#endif
		Original<ClearUintFn, ClearUint>{}(list, gpu, cpu, resource, value, rects, areas);
	}

	void STDMETHODCALLTYPE HookSetHeaps(ID3D12GraphicsCommandList* list, UINT count, ID3D12DescriptorHeap* const* heaps)
	{
		if (auto r = On(list); r && r->nativeImages && DirectOutput::Scope::current) {
			if (r->tail.pso && (!count || std::find(heaps, heaps + count, r->tail.heap) == heaps + count))
				FinishTail(*r, "heap-changed");
			r->activeHeap = nullptr;
			for (UINT i = 0; i < count; ++i)
				if (heaps[i] && heaps[i]->GetDesc().Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
					r->activeHeap = heaps[i];
		}
		Original<void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*,UINT,ID3D12DescriptorHeap* const*),SetHeaps>{}(list,count,heaps);
	}

	void STDMETHODCALLTYPE HookSetRootSignature(ID3D12GraphicsCommandList* list, ID3D12RootSignature* rootSignature)
	{
		if (auto r = On(list))
			RootSignatureSeen(*r, rootSignature);
		return setRootSignature(list, rootSignature);
	}

	__declspec(noinline) void ArgSeen(Recording& r, UINT i, D3D12_ROOT_PARAMETER_TYPE type, uint64_t value)
	{
		r.args.Slot(i) = { type, value };
	}

	void STDMETHODCALLTYPE HookSetTable(ID3D12GraphicsCommandList* list, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE handle)
	{
		if (auto r = On(list))
			ArgSeen(*r, i, D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, handle.ptr);
		return setTable(list, i, handle);
	}

	__declspec(noinline) void ConstantsSeen(Recording& r, UINT i, UINT count, const void* values, UINT offset)
	{
		auto& a = r.args.Slot(i);
		a.type = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		if (a.constants.size() < offset + count)
			a.constants.resize(offset + count);
		memcpy(a.constants.data() + offset, values, count * 4);
	}

	__declspec(noinline) void ConstantSeen(Recording& r, UINT i, UINT value, UINT offset)
	{
		auto& a = r.args.Slot(i);
		a.type = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		if (a.constants.size() <= offset)
			a.constants.resize(offset + 1);
		a.constants[offset] = value;
	}

	void STDMETHODCALLTYPE HookSetConstant(ID3D12GraphicsCommandList* list, UINT i, UINT value, UINT offset)
	{
		if (auto r = On(list))
			ConstantSeen(*r, i, value, offset);
		return setConstant(list, i, value, offset);
	}

	void STDMETHODCALLTYPE HookSetConstants(ID3D12GraphicsCommandList* list, UINT i, UINT count, const void* values,
		UINT offset)
	{
		if (auto r = On(list))
			ConstantsSeen(*r, i, count, values, offset);
		return setConstants(list, i, count, values, offset);
	}

	void STDMETHODCALLTYPE HookSetCbv(ID3D12GraphicsCommandList* list, UINT i, D3D12_GPU_VIRTUAL_ADDRESS address)
	{
		if (auto r = On(list))
			ArgSeen(*r, i, D3D12_ROOT_PARAMETER_TYPE_CBV, address);
		return setCbv(list, i, address);
	}

	void STDMETHODCALLTYPE HookSetSrv(ID3D12GraphicsCommandList* list, UINT i, D3D12_GPU_VIRTUAL_ADDRESS address)
	{
		if (auto r = On(list))
			ArgSeen(*r, i, D3D12_ROOT_PARAMETER_TYPE_SRV, address);
		return setSrv(list, i, address);
	}

	void STDMETHODCALLTYPE HookSetUav(ID3D12GraphicsCommandList* list, UINT i, D3D12_GPU_VIRTUAL_ADDRESS address)
	{
		if (auto r = On(list))
			ArgSeen(*r, i, D3D12_ROOT_PARAMETER_TYPE_UAV, address);
		return setUav(list, i, address);
	}

#ifdef XEFG_NATIVE_ACO
	// D3D12 owns these private interfaces until the resource or heap is destroyed.
	// A weak entry never keeps the output alive. Reuse only after its owner is gone,
	// independent of the number of evaluations or command lists in flight.
	template<typename T>
	struct OutputData final : Microsoft::WRL::RuntimeClass<
		Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IUnknown>
	{
		T value{};
	};

	template<typename T>
	ComPtr<OutputData<T>> OutputPrivateData(ID3D12Object* owner, REFGUID key)
	{
		ComPtr<OutputData<T>> data;
		UINT bytes = sizeof(IUnknown*);
		const auto hr = owner->GetPrivateData(key, &bytes, data.GetAddressOf());
		if (hr == DXGI_ERROR_NOT_FOUND)
		{
			data = Microsoft::WRL::Make<OutputData<T>>();
			if (!data || FAILED(owner->SetPrivateDataInterface(key, data.Get())))
				return {};
		}
		else if (FAILED(hr) || bytes != sizeof(IUnknown*))
			return {};
		return data;
	}

	D3D12_GPU_DESCRIPTOR_HANDLE OutputView(Recording& r, ID3D12Resource* target)
	{
		// Immutable descriptors in the reserved tail cannot change underneath an in-flight command list.
		static constexpr GUID targetKey = {0xd08dc171,0xc699,0x4495,{0xaa,0x9d,0xf1,0x15,0xdd,0xc0,0x97,0xff}};
		static constexpr GUID slotsKey = {0xca67b66e,0xb7ca,0x4acf,{0x94,0x62,0x60,0xa1,0x75,0xe7,0xa7,0x24}};
		auto* heap = r.activeHeap;
		UINT count = 0, bytes = sizeof(count);
		if (!heap || FAILED(heap->GetPrivateData(DirectOutput::LogicalHeapSize, &bytes, &count))) return {};
		auto& port = CurrentPort();
		const auto start = heap->GetGPUDescriptorHandleForHeapStart();
		const auto sdk = Descriptor(r, Uav, 0);
		if (r.args.size() <= 2 || r.args[2].value != sdk.ptr || sdk.ptr < start.ptr ||
			sdk.ptr - start.ptr >= UINT64(count) * port.increment) return {};
		// NativeImagePass holds the port lock throughout lookup and descriptor creation.
		using Slots = std::array<std::weak_ptr<char>, DirectOutput::Slots>;
		auto heapData = OutputPrivateData<Slots>(heap, slotsKey);
		auto resourceData = OutputPrivateData<std::shared_ptr<char>>(target, targetKey);
		if (!heapData || !resourceData) return {};
		auto& identity = resourceData->value;
		if (!identity)
		{
			try { identity = std::make_shared<char>(); }
			catch (const std::bad_alloc&) { return {}; }
		}
		auto& slots = heapData->value;
		UINT available = DirectOutput::Slots;
		for (UINT i = 0; i < slots.size(); ++i)
		{
			const auto held = slots[i].lock();
			if (held == identity)
				return {start.ptr + UINT64(count + i) * port.increment};
			// Never reassign a Navi 31 descriptor, even after the target dies.
			// An expired weak_ptr still has an owner until the SDK heap is retired.
			if (!held && available == DirectOutput::Slots)
			{
				const std::weak_ptr<char> empty;
				if (!NativeAco::ReducedSet() || (!slots[i].owner_before(empty) && !empty.owner_before(slots[i])))
					available = i;
			}
		}
		if (available == DirectOutput::Slots) return {};
		const UINT64 offset = UINT64(count + available) * port.increment;
		auto cpu = heap->GetCPUDescriptorHandleForHeapStart();
		cpu.ptr += static_cast<SIZE_T>(offset);
		D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
		view.Format = target->GetDesc().Format;
		view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		port.device->CreateUnorderedAccessView(target, nullptr, &view, cpu);
		slots[available] = identity;
		return {start.ptr + offset};
	}

	bool CachedLuma(Recording& r, UINT x, UINT y, UINT z)
	{
		auto* scope = DirectOutput::Scope::current;
		if (!scope || !scope->currentLuma || !scope->previousLuma || x != 120 || y != 68 || z != 1 ||
			r.args.size() != 4 || r.args[3].type != D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS)
			return false;

		// XeFG 1.3.1 consumes the previous and current private R10 textures at these full-frame bounds.
		static constexpr std::array<UINT, 10> full = { 0, 0, 3840, 2160, 0, 0, 3840, 2160, 0, 0 };
		if (!std::ranges::equal(r.args[3].constants, full))
			return false;
		for (UINT i = 0; i < 3; ++i)
			if (r.args[i].type != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || !r.args[i].value)
				return false;

		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))) || !Prepare(device.Get()))
			return false;
		auto& port = CurrentPort();
		const bool reuse = scope->previousLuma->ready;
		auto& kernel = reuse ? port.lumaReuse : port.lumaSeed;
		if (!kernel.pso)
			kernel = NativeAco::Import(device.Get(), ID_ACO_LUMA_CACHE_ROOT,
				reuse ? ID_ACO_LUMA_REUSE : ID_ACO_LUMA_SEED, 8, 8);
		if (!kernel.pso)
			return false;

		// Fine luma is quantized by the SDK. Preserve the unrounded sum for the coarser level as well.
		constexpr UINT64 bytes = 960ull * 544 * sizeof(float);
		D3D12_RESOURCE_BARRIER barriers[2]{};
		UINT64 addresses[2]{};
		DirectOutput::LumaCache* slots[] = { scope->previousLuma, scope->currentLuma };
		for (UINT i = 0; i < 2; ++i)
		{
			if (!slots[i]->sums)
				slots[i]->sums = CreateBuffer(bytes);
			if (!slots[i]->sums)
				return false;
			addresses[i] = slots[i]->sums->GetGPUVirtualAddress();
			barriers[i].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
			barriers[i].UAV.pResource = slots[i]->sums.Get();
		}
		barrier(r.list, 2, barriers);
		setRootSignature(r.list, kernel.root.Get());
		setPipelineState(r.list, kernel.pso.Get());
		setConstants(r.list, 0, UINT(full.size()), full.data(), 0);
		setConstants(r.list, 0, 4, addresses, UINT(full.size()));
		setTable(r.list, 1, { r.args[0].value });
		setTable(r.list, 2, { r.args[1].value });
		setTable(r.list, 3, { r.args[2].value });
		setTable(r.list, 4, { r.args[2].value + port.increment });
		dispatch(r.list, x, y, z);
		scope->currentLuma->ready = true;
		Apply(r.list, r.rootSignature, r.pso, r.args);
		return true;
	}

	bool DispatchTailCompose(Recording& r, D3D12_GPU_DESCRIPTOR_HANDLE output)
	{
		auto& t = r.tail;
		if (t.pso) r.diagTailReason = !t.transition.Transition.pResource ? "no-tail-transition" :
            t.heap != r.activeHeap ? "different-heap" : r.args.size()<9 ? "compose-arguments" : "checking-scales";
        if (!t.pso || !t.transition.Transition.pResource || t.heap != r.activeHeap || r.args.size() < 9)
			return false;
		const auto scales = Descriptor(r, Srv, 6);
        r.diagTailReason = !scales.ptr ? "missing-scales" : "loading-ELF";
		if (!scales.ptr) return false;

		const bool qhd = t.words[0] == 1280;
#ifdef XEFG_LAYER_PROBE
		// Exercise the real fallback and preserve its tail as an independent reference.
		if ((qhd || t.cell) && GetEnvironmentVariableW(L"XEFG_REFERENCE_TAIL", nullptr, 0)) return false;
		const UINT keepTail = LayerProbe::AuditTail();
#else
		constexpr UINT keepTail = 0;
#endif
		auto& pipe = t.cell ? CurrentPort().cellCompose[t.cell - cellTails] :
			r.pairProjection ? CurrentPort().pairTail :
			qhd ? CurrentPort().tailCompose1440 : CurrentPort().tailCompose;
		if (r.pairProjection && (!pipe.pso || qhd)) return false;
		if (!pipe.pso)
		{
			ComPtr<ID3D12Device> device;
			if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device)))) return false;
			pipe = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT,
				t.cell ? t.cell->resource : qhd ? ID_ACO_TAIL_COMPOSE_1440 : ID_ACO_TAIL_COMPOSE, 128, 1);
			if (!pipe.pso) return false;
		}
		setRootSignature(r.list, pipe.root.Get());
		setPipelineState(r.list, pipe.pso.Get());
		setTable(r.list, 0, {r.args[0].value});
		setTable(r.list, 1, {r.args[1].value});
		setTable(r.list, 2, output);
		setTable(r.list, 3, t.skip);
		setTable(r.list, 4, t.output);
		setTable(r.list, 5, scales);
		setTable(r.list, 6, {r.args[6].value});
		setTable(r.list, 7, {r.args[7].value});
		setConstants(r.list, 8, 6, t.addresses.data(), 0);
		const UINT layout[] = {t.words[2], keepTail};
		setConstants(r.list, 8, 2, layout, 6);
		r.diagTailReason = t.cell ? t.cell->reason : r.pairProjection ? "fused-785-pair" :
			qhd ? "fused-759-plain" : r.plainTailWidth ? "fused-758-plain" : "fused-758";
		// Edge workgroups clip all image stores to the exact half-resolution extent.
		dispatch(r.list, (t.words[0] + 15) / 16, (t.words[1] + 7) / 8, 1);
#ifdef XEFG_LAYER_PROBE
		LayerProbe::CaptureTail(r.list, t.transition.Transition.pResource, barrier);
#endif
		r.fused = true;
		barrier(r.list, 1, &t.transition);
		t = {};
		Apply(r.list, r.rootSignature, r.pso, r.args);
		if (!std::exchange(pipe.logged, true))
			Log::Info("{} ACO dispatch fused U-Net tail and full-frame composition", NativeAco::TargetName(WaveMatrix::Layout()));
		return true;
	}

	void NativeImagePass(Recording& r, WORD id, UINT x, UINT y, UINT z)
	{
		std::scoped_lock guard(lock);
		// The SDK rounds the motion-selection threshold the same way at every frame index.
		switch (id)
		{
		case ID_ACO_FEATURE: id = ID_ACO_FEATURE_HUDLESS_SDK_ROUNDING; break;
		case ID_ACO_FEATURE_FORWARD: id = ID_ACO_FEATURE_FORWARD_SDK_ROUNDING; break;
		case ID_ACO_FEATURE_JITTER: id = ID_ACO_FEATURE_JITTER_SDK_ROUNDING; break;
		}
		if (NativeAco::ReducedSet())
		{
			if (id == ID_ACO_COMPOSE || id == ID_ACO_COMPOSE_8BIT) r.diagCompose = id;
			if (id == ID_ACO_FEATURE_8BIT || (id >= ID_ACO_FEATURE_FORWARD_SDK_ROUNDING &&
				id <= ID_ACO_FEATURE_HUDLESS_SDK_ROUNDING)) r.diagFeature = id;
		}
		if (id == ID_ACO_LUMA && CachedLuma(r, x, y, z))
			return;
		auto& port = CurrentPort();
		const bool plain = id == ID_ACO_COMPOSE && r.plainTailWidth && r.tail.pso;
		const bool compose = id == ID_ACO_COMPOSE_CAMERA || id == ID_ACO_COMPOSE || id == ID_ACO_COMPOSE_8BIT;
		const auto* words = compose ? Constants(r) : nullptr;
		// This SDK variant uses the same composition for modes 0 and 1. Other modes read HUD textures.
		const auto* fusionScope = DirectOutput::Scope::current;
		const UINT fullWidth = plain ? r.plainTailWidth : 3840;
		const UINT fullHeight = plain && r.tail.cell ? r.tail.cell->height : fullWidth == 2560 ? 1440 : 2160;
		const bool full = (id == ID_ACO_COMPOSE_CAMERA || plain) && words && words->size() == 18 &&
			x == fullWidth / 8 && y == fullHeight / 8 && z == 1 &&
			(*words)[12] == fullWidth && (*words)[13] == fullHeight && (*words)[14] <= 1 && (*words)[15] == 0 &&
			((!NativeAco::ReducedSet() && fullWidth == 3840) || ((*words)[10] == fullWidth / 2 && (*words)[11] == fullHeight / 2 &&
				(*words)[17] == fullWidth / 2 && fusionScope && (*words)[16] == fusionScope->outputIndex)) &&
			std::all_of(words->begin(), words->begin() + 10, [](UINT offset) { return offset == 0; });
		if (!full && r.tail.pso) FinishTail(r, "different-compose");
		// Each adjacent pair of native 16x8 groups covers a 16x16 tile.
        const bool wide = !NativeAco::ReducedSet() && r.nativeImages && id == ID_ACO_FEATURE_HUDLESS_SDK_ROUNDING && x == 240 && y == 68 && z == 1;
        const auto* featureConstants = wide ? Constants(r, 6) : nullptr;
        const bool fullFrame = featureConstants && featureConstants->size() == 51 && (*featureConstants)[8] == 3840 &&
            (*featureConstants)[9] == 2160 && (*featureConstants)[28] == 1920 && (*featureConstants)[29] == 1080;
		// 784 specializes only zero offsets, half-resolution extent and SDR.
		// In this SDK the plain feature pass always feeds the plain 736 compose.
		// C.a == 1 means D is exactly C. Import both decoders before omitting
		// any writes, since a later barrier can still force the split path.
		if (fullFrame && fusionScope && fusionScope->pairProjection && r.plainTailWidth == 3840 &&
			r.shader->sdkElf == ID_ACO_FEATURE && (*featureConstants)[48] == 0 &&
			!(*featureConstants)[0] && !(*featureConstants)[1] && !(*featureConstants)[4] && !(*featureConstants)[5] &&
			!(*featureConstants)[34] && !(*featureConstants)[35] &&
			(*featureConstants)[12] == 2560 && (*featureConstants)[13] == 1440 &&
			(*featureConstants)[16] == 2560 && (*featureConstants)[17] == 1440)
		{
			if (!std::exchange(port.triedPair, true))
			{
				ComPtr<ID3D12Device> device;
				if (SUCCEEDED(r.list->GetDevice(IID_PPV_ARGS(&device))) && Prepare(device.Get()))
				{
					port.pairCompose = NativeAco::Import(device.Get(), 0, ID_ACO_COMPOSE_PAIR, 8, 8);
					port.pairTail = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_PAIR, 128, 1);
					port.pairFeature = NativeAco::Import(device.Get(), 0, ID_ACO_FEATURE_PAIR, 16, 8);
				}
			}
			r.pairProjection = port.pairCompose.pso && port.pairTail.pso && port.pairTail.root && port.pairFeature.pso;
		}
		auto& pipeline = r.pairProjection && fullFrame ? port.pairFeature.pso :
			r.pairProjection && id == ID_ACO_COMPOSE ? port.pairCompose.pso :
			fullFrame ? port.fullFrameFeature : wide ? port.wideFeature : full && !plain ? port.fullCameraCompose : port.sdkImages[id - ID_ACO_LUMA];
		const bool tallFeature = id == ID_ACO_FEATURE_8BIT || id == ID_ACO_FEATURE_FORWARD_SDK_ROUNDING ||
			id == ID_ACO_FEATURE_JITTER_SDK_ROUNDING || id == ID_ACO_FEATURE_HUDLESS_SDK_ROUNDING;
		if (!pipeline)
		{
			ComPtr<ID3D12Device> device;
			// Prepare can reset both caches on first use. Do it before retaining the imported PSO.
			if (SUCCEEDED(r.list->GetDevice(IID_PPV_ARGS(&device))) && Prepare(device.Get()))
				pipeline = NativeAco::Import(device.Get(), 0, fullFrame ? ID_ACO_FEATURE_WIDE_FULLFRAME : wide ? ID_ACO_FEATURE_WIDE_4K : full && !plain ? ID_ACO_COMPOSE_FULL_CAMERA : id,
					wide || id == ID_ACO_FEATURE_CAMERA ? 16 : 8, !wide && tallFeature ? 16 : 8).pso;
			if (!pipeline)
			{
				r.failed = true;
				Log::Error("Could not import SDK image kernel {}", id);
				return;
			}
		}
		auto scope = DirectOutput::Scope::current;
		auto target = scope ? scope->target : nullptr;
		// A full, unoffset final UAV can be redirected independently of tail fusion.
		const auto output = target && compose ? target->GetDesc() : D3D12_RESOURCE_DESC{};
		const bool finalPass = target && words && words->size() == 18 && !(*words)[8] && !(*words)[9] &&
			(!NativeAco::ReducedSet() || (!scope->written && (*words)[14] <= 1 && !(*words)[15])) &&
			(*words)[12] == output.Width && (*words)[13] == output.Height &&
			((*words)[14] <= 1 || (*words)[14] == 4) && x == (output.Width + 7) / 8 &&
			y == (output.Height + 7) / 8 && z == 1;
		const auto view = finalPass ? OutputView(r, target) : D3D12_GPU_DESCRIPTOR_HANDLE{};
		D3D12_RESOURCE_BARRIER order{D3D12_RESOURCE_BARRIER_TYPE_UAV};
		order.UAV.pResource = target;
		if (view.ptr)
			barrier(r.list, 1, &order);
		if (!full || !DispatchTailCompose(r, view.ptr ? view : D3D12_GPU_DESCRIPTOR_HANDLE{r.args[2].value}))
		{
			if (r.tail.pso) FinishTail(r, "combined-dispatch-declined");
			if (view.ptr) setTable(r.list, 2, view);
			setPipelineState(r.list, pipeline.Get());
			dispatch(r.list, x, y, z);
		}
#ifdef XEFG_LAYER_PROBE
		if (fullFrame && LayerProbe::active) ProjectionAudit::Begin();
#endif
		r.recordedFeature |= tallFeature || id == ID_ACO_FEATURE_CAMERA;
		r.recordedCompose |= compose;
		if (view.ptr) {
			setTable(r.list, 2, {r.args[2].value});
			barrier(r.list, 1, &order);
			scope->written = true;
			static std::once_flag once;
			std::call_once(once, []{ Log::Info("Direct final UAV active"); });
		}
		setPipelineState(r.list, r.pso);
	}

	// The producer marks four identical RGB samples in the spare alpha of u3.
	// The matching ACO consumer also decodes a one-third mark when both camera samples match t3/t4.
	void ImagePass(Recording& r, UINT x, UINT y, UINT z)
	{
		const bool sdkMotionFeature = r.shader->sdkElf == ID_ACO_FEATURE_FORWARD || r.shader->sdkElf == ID_ACO_FEATURE_JITTER;
        const bool feature = r.shader->layer == Layer::FeaturePack || sdkMotionFeature;
		if (feature)
		{
			r.pairProjection = false;
			r.markedWidth = 0;
			r.plainTailWidth = 0;
			r.camera[0] = r.camera[1] = {};
		}
		if (!r.strict || !NativeAco::Dedicated(NativeAco::current))
			return dispatch(r.list, x, y, z);

		// Navi 31 keeps the generic feature shader even when fusion is enabled.
		// Its projected colors have no camera markers. Verify the complete frame
		// before deferring 680, then check the actual consumer independently.
		if (NativeAco::ReducedSet())
		{
			if (!r.nativeImages) return dispatch(r.list, x, y, z);
			const auto* scope = DirectOutput::Scope::current;
			if (feature && scope && scope->fuseTail && r.shader->sdkElf == ID_ACO_FEATURE &&
				r.colorMark == NetworkPort::ColorMark::WithCamera && z == 1)
			{
				if (const auto* words = Constants(r, 6); words && words->size() == 51)
				{
					const auto& c = *words;
					const UINT w = c[38], h = c[39];
					if (((w == 2560 && h == 1440) || (w == 3840 && h == 2160)) &&
						x == w / 16 && y == (h + 31) / 32 && c[8] == w && c[9] == h &&
						!c[0] && !c[1] && !c[4] && !c[5] && !c[34] && !c[35] &&
						c[28] == w / 2 && c[29] == h / 2 && c[30] >= c[28] && c[31] >= c[29] &&
						c[36] == w / 4 && c[37] == h / 4 && c[46] >= w / 4 && c[48] <= 1)
						r.plainTailWidth = w;
				}
			}
			return NativeImagePass(r, r.shader->sdkElf, x, y, z);
		}
		auto& port = CurrentPort();
		const auto* words = Constants(r, feature ? 6u : 0u);
        if (r.nativeImages)
        {
            static thread_local std::array<std::vector<std::vector<UINT>>, 2> seenInputs;
            auto& seen = seenInputs[feature ? 0 : 1];
            if (seen.size() < 12)
            {
                std::vector<UINT> key{ x, y, z, UINT(r.colorMark), UINT(words ? words->size() : 0) };
                const UINT indexes[] = {0,1,4,5,10,11,12,13,16,17,22,23,28,29,30,31,34,35,36,37,38,39,46,48};
                if (words && feature)
                    for (UINT i : indexes) if (i < words->size()) key.push_back((*words)[i]);
                if (words && !feature)
                    key.insert(key.end(), words->begin(), words->end());
                if (std::find(seen.begin(), seen.end(), key) == seen.end())
                {
                    seen.push_back(std::move(key));
                    std::string raw, mismatches;
                    if (words)
                        for (UINT value : *words)
                            raw += std::format("{}{:08X}", raw.empty() ? "" : ",", value);
                    if (feature)
                    {
                        auto mismatch = [&](const char* field, UINT real, UINT expected)
                        {
                            if (real != expected) mismatches += std::format("{}{}={}/{}", mismatches.empty() ? "" : ",", field, real, expected);
                        };
                        mismatch("gridX", x, 240); mismatch("gridY", y, 68); mismatch("gridZ", z, 1);
                        if (words && words->size() >= 49)
                        {
                            const auto& c = *words;
                            for (const auto& [index, expected] : std::initializer_list<std::pair<UINT, UINT>>{
                                {10,965249161}, {11,972208598}, {12,2560}, {13,1440}, {16,2560}, {17,1440},
                                {22,0}, {23,0}, {28,1920}, {29,1080}, {34,0}, {35,0},
                                {36,960}, {37,540}, {38,3840}, {39,2160} })
                                mismatch(std::format("w{}", index).c_str(), c[index], expected);
                            if (c[46] < 960) mismatches += " w46<960";
                            if (c[30] < c[28] || c[31] < c[29]) mismatches += " maskExtents";
                            if (c[0] != c[4] || c[1] != c[5]) mismatches += " cameraBases";
                            if (c[48] == 1) mismatches += " pq";
                            if (r.colorMark != NetworkPort::ColorMark::WithCamera) mismatches += " cameraMark";
                        }
                        else mismatches += " shortConstants";
                    }
                    Log::Info("YYSLS-GATE {} grid={}x{}x{} sdkElf={} words={} vs4k1440Camera={} rawHex={}",
                        feature ? "feature" : "compose", x, y, z, UINT(r.shader->sdkElf), words ? words->size() : 0,
                        !feature ? "n/a" : mismatches.empty() ? "match" : mismatches, raw);
                }
            }
        }

		UINT groupsX = x, groupsY = y, width = 0;
		bool masked = false;
		WORD id = ID_FEATURE_PACK;
		if (feature && words && words->size()>48) r.diagPQ = int((*words)[48]);
		if (feature && words && words->size() >= 40)
		{
			const auto& c = *words;
			// The cached scatter tile uses these exact render extents, offsets and reciprocals.
			const bool zeroJitter = c[22] == 0 && c[23] == 0;
            const bool alignedBase = c[34] == 0 && c[35] == 0 && z == 1;
            const bool aligned = alignedBase && zeroJitter;
			const bool wide = aligned && x == 160 && y == 45 && c[38] == 2560 && c[39] == 1440 &&
				c[10] == 969723085u && c[11] == 976620385u && c[12] == 1706 && c[13] == 960 &&
				c[16] == 1706 && c[17] == 960;
			const bool fullOutput = alignedBase && x == 240 && y == 68 && c[38] == 3840 && c[39] == 2160 &&
				c[10] == 965249161u && c[11] == 972208598u && c[36] == 960 && c[37] == 540 &&
				c[28] == 1920 && c[29] == 1080 && c.size() >= 47 && c[46] >= 960;
			// Generic 735 uses unmarked projections. Check the producer geometry
			// independently of the frame gate and the subsequent compose arguments.
			if (r.nativeImages && r.shader->sdkElf == ID_ACO_FEATURE &&
				r.colorMark == NetworkPort::ColorMark::WithCamera && c.size() == 51 &&
				alignedBase && x == 160 && y == 45 && c[8] == 2560 && c[9] == 1440 &&
				!c[0] && !c[1] && !c[4] && !c[5] &&
				c[12] == 1706 && c[13] == 960 && c[16] == 1706 && c[17] == 960 &&
				c[28] == 1280 && c[29] == 720 && c[30] >= 1280 && c[31] >= 720 &&
				c[36] == 640 && c[37] == 360 && c[38] == 2560 && c[39] == 1440 &&
				c[46] >= 640 && c[48] == 0)
				r.plainTailWidth = 2560;
			const auto* activeScope = DirectOutput::Scope::current;
			if (activeScope && activeScope->cellTailWidth && r.nativeImages && r.shader->sdkElf == ID_ACO_FEATURE &&
				r.colorMark == NetworkPort::ColorMark::WithCamera && c.size() == 51 && alignedBase &&
				!c[0] && !c[1] && !c[4] && !c[5] && !c[48])
			{
				for (const auto& spec : cellTails)
				{
					const UINT w = spec.width, h = spec.height;
					if (activeScope->cellTailWidth == w && x == (w + 15) / 16 && y == (h + 31) / 32 &&
						c[8] == w && c[9] == h && c[12] == spec.renderWidth && c[13] == spec.renderHeight &&
						c[16] == spec.renderWidth && c[17] == spec.renderHeight &&
						c[28] == w / 2 && c[29] == h / 2 && c[30] >= w / 2 && c[31] >= h / 2 &&
						c[36] == w / 4 && c[37] == ((h / 4 + 3) & ~3u) && c[38] == w && c[39] == h && c[46] >= w / 4)
						r.plainTailWidth = w;
				}
			}
			const bool fullGeometry = fullOutput && c[12] == 2560 && c[13] == 1440 && c[16] == 2560 && c[17] == 1440;
			const bool tiled = fullGeometry && zeroJitter;
			// PQ conversion belongs to the generic feature kernel. Its projected colors
			// have zero alpha, so the fused tail reads all six inputs without SDR markers.
			const bool pq = c.size() > 48 && c[48] == 1;
			if ((!tiled || sdkMotionFeature || pq) && fullOutput && r.nativeImages &&
				(r.shader->sdkElf == ID_ACO_FEATURE || sdkMotionFeature) && r.colorMark == NetworkPort::ColorMark::WithCamera &&
				c.size() > 48 && c[48] <= 1 && c[30] >= c[28] && c[31] >= c[29] &&
				c[0] == 0 && c[1] == 0 && c[4] == 0 && c[5] == 0)
				r.plainTailWidth = 3840;
            if (!sdkMotionFeature && (wide || tiled))
			{
				width = c[38];
				masked = r.colorMark != NetworkPort::ColorMark::None && c[28] == width/2 && c[29] == c[39]/2 &&
					c[30] >= c[28] && c[31] >= c[29];
				const bool camera = masked && r.colorMark == NetworkPort::ColorMark::WithCamera &&
					c[0] == c[4] && c[1] == c[5];
				if (wide)
				{
					groupsX = x / 4;
					groupsY = y * 4;
					id = masked ? ID_FEATURE_MASK_1440 : ID_FEATURE_1440;
					if (camera)
						id = c[36] == width/4 && c[37] == c[39]/4 ?
							ID_FEATURE_CAMERA_NEIGHBORHOOD_1440 : ID_FEATURE_CAMERA_1440;
				}
				else
				{
					groupsX = x / 2;
					groupsY = y * 2;
					id = masked ? ID_FEATURE_MASK_2160 : ID_FEATURE_2160;
					// Word 48 selects the SDK's PQ transfer function when it equals one.
					if (masked && c.size() > 48 && c[48] == 0)
						id = camera ? ID_FEATURE_CAMERA_SDR_2160 : ID_FEATURE_MASK_SDR_2160;
				}
			}
		}
		if (!feature)
		{
			if (!words || words->size() < 14 || z != 1)
				return r.nativeImages ? NativeImagePass(r, r.shader->sdkElf, x, y, z) : dispatch(r.list, x, y, z);
			width = (*words)[12];
			const UINT height = (*words)[13];
			if (!((width == 2560 && height == 1440) || (width == 3840 && height == 2160)) ||
				x != width/8 || y != height/8)
				return r.nativeImages ? NativeImagePass(r, r.shader->sdkElf, x, y, z) : dispatch(r.list, x, y, z);
			masked = r.markedWidth == width;
			if (width == 2560)
				id = masked ? ID_COMPOSE_MASK_1440 : ID_COMPOSE_1440;
			else
				id = masked ? ID_COMPOSE_MASK_2160 : ID_COMPOSE_2160;
			// A fractional alpha certifies six equal RGBs only for the producer's two camera views and texels.
			if (masked && r.camera[0].ptr && r.camera[1].ptr &&
				(*words)[6] == r.cameraX && (*words)[7] == r.cameraY &&
				Descriptor(r, Srv, 11).ptr == r.camera[0].ptr && Descriptor(r, Srv, 12).ptr == r.camera[1].ptr)
				id = ID_COMPOSE_CAMERA;
		}

        if (feature) r.diagFeature = id;
        else r.diagCompose = id;
        if (r.nativeImages)
        {
            if (id == ID_FEATURE_CAMERA_SDR_2160)
			{
				NativeImagePass(r, ID_ACO_FEATURE_CAMERA, groupsX, groupsY, z);
				r.markedWidth = width;
				r.camera[0] = Descriptor(r, Srv, 2);
				r.camera[1] = Descriptor(r, Srv, 3);
				r.cameraX = (*words)[0];
				r.cameraY = (*words)[1];
			}
			else
				NativeImagePass(r, id == ID_COMPOSE_CAMERA ? ID_ACO_COMPOSE_CAMERA : r.shader->sdkElf, x, y, z);
			return;
		}

		std::scoped_lock guard(lock);
		auto& pso = port.imagePasses[id - ID_FEATURE_PACK];
		auto root = r.rootSignature;
		if (!pso)
		{
			HMODULE module{};
			if (!port.device || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
				GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&ImagePass), &module))
				return dispatch(r.list, x, y, z);
			D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
			desc.pRootSignature = root;
			desc.CS = NativeAco::Resource(module, id);
			if (!desc.CS.pShaderBytecode || FAILED(port.device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso))))
				return dispatch(r.list, x, y, z);
			if (!feature && masked)
				Log::Info("SDK reprojection alpha marker active, width = {}", width);
			if (id == ID_FEATURE_MASK_SDR_2160 || id == ID_FEATURE_CAMERA_SDR_2160)
				Log::Info("SDK 4K feature preparation active without PQ conversion");
			if (id == ID_FEATURE_CAMERA_NEIGHBORHOOD_1440)
				Log::Info("SDK 1440 four-pixel flow neighborhood active");
			if (id == ID_COMPOSE_CAMERA)
				Log::Info("SDK camera color reuse active, width = {}", width);
		}
		setPipelineState(r.list, pso.Get());
		dispatch(r.list, groupsX, groupsY, z);
		setPipelineState(r.list, r.pso);
		if (feature && masked)
			r.markedWidth = width;
		if (id == ID_FEATURE_CAMERA_1440 || id == ID_FEATURE_CAMERA_NEIGHBORHOOD_1440 || id == ID_FEATURE_CAMERA_SDR_2160)
		{
			r.camera[0] = Descriptor(r, Srv, 2);
			r.camera[1] = Descriptor(r, Srv, 3);
			r.cameraX = (*words)[0];
			r.cameraY = (*words)[1];
		}
	}
#endif

	__declspec(noinline) void DispatchSeen(ID3D12GraphicsCommandList* list, Recording* r, UINT x, UINT y, UINT z)
	{
		auto& port = CurrentPort();
		if (!r->diagCalls)
		{
			r->diagFirstX = x;
			r->diagFirstY = y;
		}
		++r->diagCalls;
		if (r->shader)
			r->diagLayers |= 1u << unsigned(r->shader->layer);
		else
			++r->diagUnknown;
		if (r->tail.pso && (!r->shader || r->shader->layer != Layer::Compose))
			FinishTail(*r, "other-dispatch");
		if (Shared(*r, x, y, z))
			return;
		Retime(*r);

		if (r->path == Path::None)
			return dispatch(list, x, y, z);

		// A dispatch that isn't of the part being captured: the part is incomplete and must run before it
		if (!r->captured.empty() &&
			(!r->shader || PartOf(r->shader->layer) != PartOf(r->captured.front().shader->layer)))
			Fail(*r, PartOf(r->captured.front().shader->layer));

#ifdef XEFG_NATIVE_ACO
		if (r->nativeImages)
		{
			if (!r->shader)
			{
				// XeFG's forward-depth scatter and our padded replacement share its original root signature.
				WORD scatter = 0;
				{
					std::scoped_lock guard(splatLock);
					for (const auto& splat : splats)
						if (splat.xefg.Get() == r->pso) {
							scatter = padSplat && splat.padded ? ID_ACO_FORWARD_PADDED : ID_ACO_FORWARD_SCATTER;
							break;
						}
				}
				if (scatter)
				{
					// Classified by the SDK scatter PSO registry, not the layer registry.
					--r->diagUnknown;
					return NativeImagePass(*r, scatter, x, y, z);
				}
				r->failed = true;
				Log::Error("Unidentified compute dispatch on the native image path");
				return;
			}
			if (r->shader->sdkElf == ID_ACO_FEATURE_FORWARD || r->shader->sdkElf == ID_ACO_FEATURE_JITTER)
                return ImagePass(*r, x, y, z);
            if (r->shader->layer == Layer::SdkImage)
                return NativeImagePass(*r, r->shader->sdkElf, x, y, z);
		}
		if (r->shader && r->shader->layer == Layer::SdkImage)
			return dispatch(list, x, y, z);
#endif
		if (r->shader && (r->shader->layer == Layer::FeaturePack || r->shader->layer == Layer::Compose))
		{
#ifdef XEFG_NATIVE_ACO
			return ImagePass(*r, x, y, z);
#else
			return dispatch(list, x, y, z);
#endif
		}
		if (r->shader && r->shader->layer == Layer::FlowUp)
		{
#ifdef XEFG_NATIVE_ACO
			if (r->path == Path::AmdIntrinsics && (NativeAco::Allows(NativeAco::current,434) || NativeAco::Allows(NativeAco::current,540)))
			{
				std::scoped_lock guard(lock);
				ComPtr<ID3D12Device> device;
				if (SUCCEEDED(list->GetDevice(IID_PPV_ARGS(&device))) && Prepare(device.Get()))
				{
					if (!std::exchange(port.triedFlow, true))
					{
						if (NativeAco::Needed(434)) port.flow=NativeAco::Import(device.Get(),501,434,8,8);
						if (NativeAco::Needed(540)) port.flowCells=NativeAco::Import(device.Get(),501,540,128,1);
					}
					const auto* c = Constants(*r);
					const auto residual = Descriptor(*r, Srv, 0), coarse = Descriptor(*r, Srv, 1),
						out = Descriptor(*r, Uav, 0);
					const bool cells = port.flowCells.Active() && port.flowCells.pso;
					auto& pipeline = cells ? port.flowCells : port.flow;
					if (pipeline.Active() && c && c->size() == 13 && residual.ptr && coarse.ptr && out.ptr)
					{
						setRootSignature(list, pipeline.root.Get());
						setPipelineState(list, pipeline.pso.Get());
						setConstants(list, 0, 13, c->data(), 0);
						setTable(list, 1, residual);
						setTable(list, 2, coarse);
						setTable(list, 4, out);
						PROBE_BEGIN(list, "flowup", 0);
						PROBE_COUNT_BEGIN(list, cells ? 540 : 400);
						if (cells) dispatch(list, ((*c)[6]+31)/32, ((*c)[7]+15)/16, 1);
						else dispatch(list, x, y, z);
						PROBE_COUNT_END(list);
						PROBE_END(list);
						AUDIT_SDK(list,"flow-up",out,2*(*c)[6],2*(*c)[4],(*c)[7]);
						r->nativeParts |= 8;
						Apply(list, r->rootSignature, r->pso, r->args);
						return;
					}
				}
			}
#endif
			if (r->strict)
			{
				r->failed = true;
				Log::Error("Full ACO flow upsample missing pipeline or captured bindings");
				return;
			}
			PROBE_BEGIN(list, "flowup", 0);
			dispatch(list, x, y, z);
			PROBE_END(list);
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
			if (TensorAudit::EdgesEnabled())
			{
				const auto* c=Constants(*r);
				if (!c || c->size()!=13) throw std::runtime_error("missing flow audit dimensions");
				AUDIT_SDK(list,"flow-up",Descriptor(*r,Uav,0),2*(*c)[6],2*(*c)[4],(*c)[7]);
				Apply(list,r->rootSignature,r->pso,r->args);
			}
#endif
			return;
		}
		if (!r->shader || (!r->strict && partOff[PartOf(r->shader->layer)]) ||
			!Ports(r->path, PartOf(r->shader->layer)))
			return dispatch(list, x, y, z);

		r->captured.push_back({ r->shader, r->rootSignature, r->pso, r->args, { x, y, z } });
		// The last dispatch of a part: a head, or the U-Net's second 35852
		const Layer layer = r->shader->layer;
		const bool unet = layer == Layer::UNet9 && r->captured.size() == UNetLayers;
		if (layer != Layer::CoarseHead && layer != Layer::RefineHead && !unet)
			return;

		auto result = Result::Failed;
		{
			std::scoped_lock guard(lock);
			try
			{
				if (!port.failed)
					result = layer == Layer::CoarseHead ? IsPart(r->captured, Layer::CoarseIn) ? RecordCoarse(*r) : Result::Failed :
					layer == Layer::RefineHead ? IsPart(r->captured, Layer::RefineIn) ? RecordRefine(*r) : Result::Failed :
					IsUNet(r->captured) ? RecordUNet(*r) : Result::Failed;
			}
			catch (const MissingNativeKernel&)
			{
				result = Result::Failed;
			}
		}
		if (r->strict && result == Result::NotReady) result = Result::Failed;

		partPorted[PartOf(layer)] = result == Result::Done;
		if (result == Result::NotReady)
		{
			// The kernels are being created, XeFG's own shaders run meanwhile
			Replay(*r);
		}
		else if (result == Result::Failed)
		{
			Fail(*r, PartOf(layer));
			return;
		}

		if (r->strict) r->nativeParts |= layer == Layer::CoarseHead ? 1 : layer == Layer::RefineHead ? 2 : 4;
		r->captured.clear();
		// XeFG's state as it left it
		Apply(list, r->rootSignature, r->pso, r->args);
	}

	void STDMETHODCALLTYPE HookDispatch(ID3D12GraphicsCommandList* list, UINT x, UINT y, UINT z)
	{
		if (auto r = On(list))
			return DispatchSeen(list, r, x, y, z);
		return dispatch(list, x, y, z);
	}

	void Hook(ID3D12GraphicsCommandList* list)
	{
		// ponytail: patches the shared vtable of each command list class XeFG records into for good, other lists pass
		// through
		static std::mutex hookLock;
		std::scoped_lock guard(hookLock);
		auto vtable = *reinterpret_cast<void***>(list);
		const size_t count = classCount;
		for (size_t i = 0; i < count; i++)
			if (listClasses[i].vtable == vtable)
				return;
		if (count == MaxListClasses)
		{
			Log::Warn("Network port: XeFG records into more than {} command list classes, not ported", MaxListClasses);
			off = true;
			return;
		}

		static constexpr std::pair<std::string_view, void*> hooks[Methods]{
			{ "SetPipelineState", &HookSetPipelineState }, { "SetComputeRootSignature", &HookSetRootSignature },
			{ "SetComputeRootDescriptorTable", &HookSetTable }, { "SetComputeRoot32BitConstant", &HookSetConstant },
			{ "SetComputeRoot32BitConstants", &HookSetConstants }, { "SetComputeRootConstantBufferView", &HookSetCbv },
			{ "SetComputeRootShaderResourceView", &HookSetSrv }, { "SetComputeRootUnorderedAccessView", &HookSetUav },
			{ "Dispatch", &HookDispatch }, { "ResourceBarrier", &HookResourceBarrier }, { "SetDescriptorHeaps", &HookSetHeaps },
			{ "ClearUnorderedAccessViewUint", &HookClearUint },
            { "CopyResource", &ObserveFullCopy }, { "ExecuteIndirect", &ObserveIndirect }, { "ExecuteBundle", &ObserveBundle },
		};
		size_t slots[Methods];
		ListClass& entry = listClasses[count];
		entry.vtable = vtable;
		for (size_t m = 0; m < Methods; m++)
		{
			slots[m] = 0;
			while (D3D12Vtables::GraphicsCommandListMethods[slots[m]] != hooks[m].first)
				slots[m]++;
			entry.original[m] = vtable[slots[m]];
		}
		// The originals are in place before any hook of this class can run
		classCount = count + 1;
		PinThisModule();
		for (size_t m = 0; m < Methods; m++)
		{
			if (!hooks[m].second)
				continue;
			DWORD protection;
			VirtualProtect(&vtable[slots[m]], sizeof(void*), PAGE_READWRITE, &protection);
			vtable[slots[m]] = hooks[m].second;
			VirtualProtect(&vtable[slots[m]], sizeof(void*), protection, &protection);
		}
		if (count > 0)
			Log::Info("Network port: XeFG records into another command list class ({} so far)", count + 1);
	}
} // namespace

void NetworkPort::OnPipeline(ID3D12PipelineState* pso, const void* blob, size_t size)
{
	if (!pso || !blob || creatingKernel)
		return;

	const uint64_t hash = Fnv(blob, size);

	if (size == SplatSize && hash == SplatHash)
	{
		// XeFG's shaders carry their root signature
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12RootSignature> rootSignature;
		Splat splat{ pso };
		D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
		desc.CS = { XeFGSplatPadded, sizeof(XeFGSplatPadded) };
		creatingKernel = true;
		const bool created = SUCCEEDED(pso->GetDevice(IID_PPV_ARGS(&device))) &&
			SUCCEEDED(device->CreateRootSignature(0, blob, size, IID_PPV_ARGS(&rootSignature))) &&
			(desc.pRootSignature = rootSignature.Get(), true) &&
			SUCCEEDED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&splat.padded)));
		creatingKernel = false;

		if (!created)
			Log::Warn("Padded motion vector splat: the pipeline couldn't be created, XeFG's own is used");
		{
			std::scoped_lock guard(splatLock);
			splats.push_back(std::move(splat));
		}

		return;
	}

	if (off)
		return;
	const Known* known = nullptr;
	for (const auto& k : KnownShaders)
		if (k.size == size && !known && hash == k.hash)
			known = &k;

	{
		std::scoped_lock guard(lock);
		if (seen.size() < MaxSeen && !std::ranges::any_of(seen, [&](const Seen& s) { return s.size == size && s.hash == hash; }))
			seen.push_back({ size, hash, known != nullptr });
	}

	if (!known)
		return;

	Shader shader{ known->layer, known->clamp, known->sdkElf, {}, pso };
	ComPtr<ID3D12VersionedRootSignatureDeserializer> deserializer;
	const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* desc = nullptr;
	if (FAILED(D3D12CreateVersionedRootSignatureDeserializer(blob, size, IID_PPV_ARGS(&deserializer))) ||
		FAILED(deserializer->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &desc)))
		return;

	for (UINT i = 0; i < desc->Desc_1_1.NumParameters; i++)
	{
		const auto& rp = desc->Desc_1_1.pParameters[i];
		Param param{ rp.ParameterType };
		if (rp.ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)
		{
			UINT offset = 0;
			for (UINT k = 0; k < rp.DescriptorTable.NumDescriptorRanges; k++)
			{
				const auto& range = rp.DescriptorTable.pDescriptorRanges[k];
				if (range.OffsetInDescriptorsFromTableStart != D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND)
					offset = range.OffsetInDescriptorsFromTableStart;
				param.ranges.push_back({ range.RangeType, range.BaseShaderRegister, range.NumDescriptors,
					range.RegisterSpace, offset });
				offset += range.NumDescriptors;
			}
		}
		else if (rp.ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS)
			param.reg = rp.Constants.ShaderRegister, param.space = rp.Constants.RegisterSpace;
		else
			param.reg = rp.Descriptor.ShaderRegister, param.space = rp.Descriptor.RegisterSpace;
		shader.params.push_back(std::move(param));
	}

	std::scoped_lock guard(lock);
	shaders[pso] = std::move(shader);
}

void NetworkPort::Release(ID3D12Device* device)
{
	{
		// Their Vulkan objects can't outlive the device, whatever else keeps the pipelines alive. Not only when the port
		// ran on it: the splats are kept without it too
		std::scoped_lock guard(splatLock);
		std::erase_if(splats, [device](const Splat& s)
			{
				ComPtr<ID3D12Device> owner;
				return SUCCEEDED(s.xefg->GetDevice(IID_PPV_ARGS(&owner))) && owner.Get() == device;
			});
	}

	{
		std::scoped_lock guard(lock);
		if (portDevice != device)
			return;

		ResetPorts(nullptr);
		generation++;
		shaders.clear();
	}

	// The kernels still queued are that device's, and so is the one the worker may be creating
	std::unique_lock guard(queue.mutex);
	queue.jobs.clear();
	queue.pending.clear();
	queue.total = queue.done = 0;
	queue.idle.wait(guard, [] { return !queue.busy; });
}

uint32_t NetworkPort::SubgroupSize(const void* blob)
{
	for (const auto& table : PortDotConvs)
		for (const auto& kind : table)
			for (const auto& conv : kind)
				if (conv.blob == blob)
					return conv.LANES;
	for (const auto& table : PortUNetDotLayers)
		for (const auto& sizeClass : table)
			for (const auto& layer : sizeClass)
				if (layer.blob == blob)
					return layer.LANES;
	return 32;
}

bool NetworkPort::MatricesFailed()
{
	std::scoped_lock guard(lock);
	return defaultPort.matrixTest == MatrixTest::Failed;
}

uint32_t NetworkPort::PortedParts()
{
	uint32_t count = 0;
	for (const auto& ported : partPorted)
		count += ported;
	return count;
}

NetworkPort::KernelProgress NetworkPort::Progress()
{
	const uint32_t total = queue.total, done = (std::min)(uint32_t(queue.done), total);
	return { done, total };
}

std::span<const uint8_t> NetworkPort::Replacement(const void* blob, size_t size)
{
	if (!blob || flowUnscaled)
		return {};

	for (const auto& k : KnownShaders)
		if (k.layer == Layer::FlowUp && k.size == size && Fnv(blob, size) == k.hash)
			return XeFGFlowUp;

	return {};
}

void NetworkPort::ReplacementFailed()
{
	flowUnscaled = true;
}

NetworkPort::AcoDeviceInfo NetworkPort::AcoDevice(ID3D12Device* device)
{
#ifdef XEFG_NATIVE_ACO
	return NativeAco::Driver(device, true);
#else
	(void)device;
	return {};
#endif
}

NetworkPort::AcoSupport NetworkPort::TestAcoDevice(ID3D12Device* device)
{
#ifdef XEFG_NATIVE_ACO
	return NativeAco::TestDriver(device);
#else
	(void)device;
	return AcoSupport::Unsupported;
#endif
}

const char* NetworkPort::AcoBlockReason(AcoSupport support)
{
	switch (support)
	{
	case AcoSupport::ReplayOnly: return "P0 is restricted to the standalone replay.";
	case AcoSupport::MatrixReadbackFailed: return "ACO matrix or workgroup coordinate readback failed.";
#ifdef XEFG_ACO_NAVI31
	case AcoSupport::Unsupported: return "Requires native DX12, Navi 31 PCI 1002:744C and a readable driver version.";
	case AcoSupport::MatrixFailed: return "RDNA3 WMMA self-test failed or was skipped.";
#elif defined(XEFG_ACO_P0)
	case AcoSupport::Unsupported: return "Requires native DX12, PCI 1002:7550 and a readable driver version.";
	case AcoSupport::MatrixFailed: return "RDNA4 WMMA self-test failed or was skipped.";
#else
	case AcoSupport::Unsupported: return "Requires native DX12, AMD PCI 744C or 7550 and a readable driver version.";
	case AcoSupport::MatrixFailed: return "WMMA layout self-test failed, mismatched the GPU or was skipped.";
#endif
	case AcoSupport::ImportFailed: return "AMD PAL ELF support or ACO test pipeline import failed.";
	case AcoSupport::DispatchFailed: return "ACO GPU self-test failed during dispatch or readback.";
	case AcoSupport::CacheFailed: return "Could not save the ACO self-test result on this device.";
	default: return nullptr;
	}
}

NetworkPort::BackendOverride NetworkPort::EnvironmentBackend()
{
#ifdef XEFG_NATIVE_ACO
	const auto& env = NativeAco::EnvironmentSelection();
	if (NativeAco::EnvironmentOverridesMenu())
		return !env.paired && env.test == NativeAco::Mode::Optimized ? BackendOverride::Dedicated : BackendOverride::Other;
#endif
	return BackendOverride::None;
}

bool NetworkPort::DisabledByEnvironment()
{
	static const bool disabled = []
		{
			char setting[8]{};
			const bool zero = GetEnvironmentVariableA("DLSSG_TO_XEFG_PORT", setting, sizeof(setting)) && setting[0] == '0';
			if (zero)
				Log::Info("Network port: off (DLSSG_TO_XEFG_PORT=0)");
			return zero;
		}();
	return disabled;
}

bool NetworkPort::Begin(ID3D12GraphicsCommandList* list, Path path, float time, bool dedicatedAco,
	Pair pair, bool paddedSplat, ColorMark colorMark, bool nativeImages, ID3D12Resource* cutSource, ID3D12Resource* cutTarget)
{
	static const bool ownSplat = []
		{
			char setting[8]{};
			const bool zero = GetEnvironmentVariableA("DLSSG_TO_XEFG_PADDED_SPLAT", setting, sizeof(setting)) && setting[0] == '0';
			if (zero)
				Log::Info("Half-res motion vectors: XeFG's own splat (DLSSG_TO_XEFG_PADDED_SPLAT=0)");
			return zero;
		}();

	for (uint32_t part = 0; part < Parts; part++)
		if (!Ports(path, part))
			partPorted[part] = false;

	if (paddedSplat && !ownSplat && list)
	{
		Hook(list);
		padSplat = true;

		// Pairs XeFG released its pipeline of (only this list holds it): XeFG's previous contexts'
		std::scoped_lock guard(splatLock);
		std::erase_if(splats, [](const Splat& s) { s.xefg->AddRef(); return s.xefg->Release() == 1; });
	}

	{
		// Whatever this evaluation turns out to record, a pair's first one ends the flows of the pair before
		std::scoped_lock guard(lock);
		if (pair.first || !pair.key)
			pairFlows = {};
	}

	static const bool ownTime = []
		{
			char setting[8]{};
			const bool zero = GetEnvironmentVariableA("DLSSG_TO_XEFG_FLOW_TIME", setting, sizeof(setting)) && setting[0] == '0';
			if (zero)
				Log::Info("Interpolation time: XeFG's flow nets get the frame's time (DLSSG_TO_XEFG_FLOW_TIME=0)");
			return zero;
		}();

	if (DisabledByEnvironment())
		path = Path::None;
	if (ownTime)
		time = 0.0f;

#ifdef XEFG_NATIVE_ACO
	NativeAco::SelectArm(dedicatedAco && path == Path::AmdIntrinsics);
	// The player backend must respect the device and port gates even when forced at startup.
	// Keep explicitly selected experimental and paired modes strict.
	if (DisabledByEnvironment())
		NativeAco::current = NativeAco::Mode::Individual;
	const bool strict=NativeAco::Strict();
#else
	const bool strict = false;
#endif
	if (strict && path != Path::AmdIntrinsics)
	{
		Log::Error("Full ACO requires the native AMD Network port");
		padSplat = false;
		return false;
	}
	if (off || (path == Path::None && time <= 0.0f) || !list)
	{
		if (strict) padSplat = false;
		return !strict;
	}

	Hook(list);
	if (off)
	{
		if (strict) padSplat = false;
		return !strict;
	}

	// Before XeFG sets anything on the list: the self-test leaves its own pipeline and root signature there
	if (path == Path::CooperativeMatrix && !MatricesTested(list))
		path = Path::None;
	if (path == Path::None && time <= 0.0f)
	{
		if (strict) padSplat = false;
		return !strict;
	}

	static thread_local Recording r;
	r = Recording{ list, path, time };
	r.strict = strict;
	r.colorMark = colorMark;
    r.cutSource=cutSource; r.cutTarget=cutTarget;
#ifdef XEFG_NATIVE_ACO
	r.nativeImages = nativeImages && strict && NativeAco::Dedicated(NativeAco::current);
#endif
	recording = &r;
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
	if (LayerProbe::Physical()) { auditList = list; auditPipeline = nullptr; ++auditPhase; }
#endif

	std::scoped_lock guard(lock);
	if (time > 0.0f && !shareOff)
	{
		r.pair = pair.key;
		// The buffers hold flows of nets that ran at 0.5, which is what the flow upsample scales
		if (!pair.first && pair.key && pairFlows.key == pair.key && pairFlows.dispatches && pairFlows.strict == strict)
			r.reuse = true, r.retimed = 2, r.span = pairFlows.dispatches;
	}
	// Pipelines XeFG released (only the map holds them): XeFG's previous contexts'
	for (auto it = shaders.begin(); it != shaders.end();)
	{
		it->second.pso->AddRef();
		it = it->second.pso->Release() == 1 ? shaders.erase(it) : std::next(it);
	}
	// Tensors of other sizes are surely done after a while
	auto& port = CurrentPort();
	if (port.retired.size() > 64)
		port.retired.erase(port.retired.begin(), port.retired.begin() + 32);
	return true;
}

NetworkPort::AcoStatus NetworkPort::End(bool generated, UINT frameIndex, UINT frameCount, PhaseInfo& info)
{
	info = {};
	if (recording && recording->tail.pso) FinishTail(*recording, "end-of-execute");
	padSplat = false;

    if (recording && recording->strict) {
        auto& r = *recording;
        const bool shared = r.reuse && r.left && !r.between && r.scaled;
        auto summary = std::format("phase={}/{} SDKcalls={} psoBinds={} unclassified={} layers=0x{:X} firstGrid={}x{} mask={} expected={} nativeImages={} reuse={} left={} between={} scaled={} feature={} pqWord={} tail={} heap={} markedWidth={} compose={} path={} replay={} featureRecorded={} composeRecorded={} indirect={} directWritten={} fused={} flowReused={}",
            frameIndex,frameCount,r.diagCalls,r.diagPsoBinds,r.diagUnknown,r.diagLayers,r.diagFirstX,r.diagFirstY,r.nativeParts,shared?12:15,r.nativeImages,
            r.reuse,r.left,r.between,r.scaled,r.diagFeature,r.diagPQ,r.diagTail,r.diagHeap,r.diagMark,r.diagCompose,
            r.diagTailReason,r.diagReplay?r.diagReplay:"none",r.recordedFeature,r.recordedCompose,r.indirectWork,
			DirectOutput::Scope::current && DirectOutput::Scope::current->written,r.fused,shared);
        static thread_local std::vector<std::string> seen;
        if ((generated && r.nativeParts!=(shared?12u:15u)) ||
            (seen.size()<64 && std::find(seen.begin(),seen.end(),summary)==seen.end())) {
            if (seen.size()<64) seen.push_back(summary);
            Log::Info("YYSLS-DIAG dispatch {}",summary);
        }
    }
    if (recording && recording->strict && generated)
    {
		const bool shared = recording->reuse && recording->left && !recording->between && recording->scaled;
		const bool copied = recording->copiedFrame && recording->copies==1 && !recording->diagPsoBinds && !recording->diagCalls && !recording->indirectWork && recording->captured.empty() && recording->nativeParts==0;
        if (copied) Log::Info("YYSLS-TEST verified SDK current-frame copy");
        if (!copied && recording->nativeParts != (shared ? 12u : 15u))
		{
			Log::Error("Full ACO phase missing native network stages (mask {})", recording->nativeParts);
			recording->failed = true;
		}
#ifdef XEFG_LAYER_PROBE
		if (TensorAudit::InitAudit())
		{
			std::printf("strict-phase,%u\n", recording->nativeParts);
			std::fflush(stdout);
		}
#endif
	}
	if (recording && recording->strict && !recording->captured.empty())
		Fail(*recording, PartOf(recording->captured.front().shader->layer));
	if (recording && recording->pair)
	{
		auto& r = *recording;
		// XeFG never got to the flow upsample
		if (r.reuse && r.between)
			Unshare(r);

		std::scoped_lock guard(lock);
		if (generated && !r.failed && !r.reuse && !r.between && r.span && r.retimed == 2 && r.scaled && !shareOff)
			pairFlows = { r.pair, r.span, r.strict };
		else if (!r.left || r.failed || !generated)
			pairFlows = {};
	}

	if (recording && !recording->captured.empty())
	{
		// XeFG stopped in the middle of a ported part: that part is XeFG's from here on, the others stay
		Log::Error("Network port: {} of XeFG's dispatches left over, recording them", recording->captured.size());
		partOff[PartOf(recording->captured.front().shader->layer)] = true;
		Replay(*recording);
		Apply(recording->list, recording->rootSignature, recording->pso, recording->args);
	}
	auto phase = std::exchange(recording, nullptr);
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
	auditList = nullptr;
#endif
	if (phase && phase->failed)
		return AcoStatus::Failed;
	if (!generated)
		return AcoStatus::Waiting;
#ifdef XEFG_NATIVE_ACO
	if (phase && phase->strict)
	{
		info.fused = phase->fused;
		info.reused = phase->reuse && phase->left && !phase->between && phase->scaled;
		if (phase->copiedFrame && !phase->nativeParts)
			return AcoStatus::Copied;
		if (!NativeAco::Dedicated(NativeAco::current))
			return AcoStatus::LegacyFull;
		return phase->nativeImages && phase->recordedFeature && phase->recordedCompose && !phase->indirectWork
			? AcoStatus::Dedicated : AcoStatus::NetworkOnly;
	}
#endif
	return AcoStatus::Off;
}
