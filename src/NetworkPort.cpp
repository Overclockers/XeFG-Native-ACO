#include "NativeAcoImageIds.h"
#include "DirectOutput.h"
#include <dxcore.h>
#include "NetworkPort.h"
#include "Plugin.h"
#include "BarrierHook.h"
#include "D3D12OnVk.h"
#include "D3D12Vtables.h"
#ifdef XEFG_NATIVE_ACO
#include "NativeAcoTest.h"
#endif
#include "Log.h"
#include "NvCuda.h"
#include "Products.h"
#include "RealVendor.h"
#include "Settings.h"
#include "Timing.h"
#include "Util.h"
#include "VtableHooks.h"
#include "shaders/PortCoarse.h"
#include "shaders/PortCoop.h"
#include "shaders/PortCoopRdna3.h"
#include "shaders/PortConvAgs.h"
#include "shaders/PortConvAgsEarly.h"
#include "shaders/PortConvRdna3.h"
#include "shaders/PortCudaCopy.h"
#include "shaders/PortCudaLayout.h"
#include "shaders/PortDot.h"
#include "shaders/PortDotDxil.h"
#include "shaders/PortDotRdna2.h"
#include "shaders/PortRefine.h"
#include "shaders/PortRefineDot.h"
#include "shaders/PortRefineRdna3.h"
#include "shaders/PortTensorHash.h"
#include "shaders/PortUNetAgs.h"
#include "shaders/PortUNetAgsEarly.h"
#include "shaders/PortUNetProducts.h"
#include "shaders/PortUNetRdna3.h"
#ifdef WMMA_EMULATION
#include "shaders/PortCoopRdna3Emu.h"
#include "shaders/PortConvRdna3Emu.h"
#include "shaders/PortRefineRdna3Emu.h"
#include "shaders/PortUNetRdna3Emu.h"
#endif
#include "shaders/PortUNetUp.h"
#include "shaders/SharpBlend.h"
#include "shaders/SharpBlendCm.h"
#include "shaders/XeFGFlowScale.h"
#include "shaders/XeFGFlowUp.h"
#include "shaders/XeFGLastLayer.h"
#include "shaders/XeFGSplatPadded.h"
#include "shaders/XeFGSplatPaddedCm.h"
#include "shaders/XeFGSplatPaddedInverted.h"
#include "shaders/XeFGSplatPaddedQuarters.h"
#include "shaders/XeFGMotionMap.h"
#include "shaders/XeFGStemMap.h"
#include "shaders/XeFGStemMapCm.h"
#include "shaders/XeFGCentre.h"
#include "shaders/XeFGPanels.h"
#include "shaders/XeFGStillUi.h"

#include <Windows.h>
#include <wrl/client.h>
#ifdef XEFG_NATIVE_ACO
#include <wrl/implements.h>
#include <memory>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <format>
#include <initializer_list>
#include <list>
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
		FlowUp,      // 3892, not ported: replaced by XeFGFlowUp.hlsl, which scales the flows
		Compose,     // 6108
		FeaturePack, // 42068
		SdkImage,
		Stem,        // 38704. The sharp blend needs what it was bound to (SharpBlend.hlsl)
		StemLow,     // 41888, the same for depth and motion vectors smaller than the output (two, by the depth's direction)
		Blend,       // 6032, replaced by SharpBlend.hlsl while that is on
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
		{ 41888, 0x34de9edabd9d6241ULL, Layer::SdkImage, 0, ID_ACO_FEATURE_FORWARD_8BIT },
		{ 6032, 0xd18d9634b80ffd65ULL, Layer::SdkImage, 0, ID_ACO_COMPOSE_8BIT },
		{ 7296, 0x8b8d4e8a62c9a4c5ULL, Layer::SdkImage, 0, ID_ACO_LUMA },
		{ 3916, 0xcaeef87fbb7e0959ULL, Layer::SdkImage, 0, ID_ACO_SDK_7424 },
		{ 3832, 0x651fedbd5c1b1bdbULL, Layer::SdkImage, 0, ID_ACO_SDK_7481 },
		{ 3216, 0x282eb50221c695ebULL, Layer::SdkImage, 0, ID_ACO_SDK_7467 },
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
		{ 38704, 0x3a472f124f694e8a, Layer::Stem, 0 },
		{ 41888, 0x34de9edabd9d6241, Layer::StemLow, 0 },
		{ 41888, 0x0e500914f10bb805, Layer::StemLow, 0 },
		{ 6032, 0xd18d9634b80ffd65, Layer::Blend, 0 },
		// The same for 10-bit outputs
		{ 38888, 0x237a19e6b6f21bfc, Layer::Stem, 0 },
		{ 42068, 0xeb22e9f2b50412ad, Layer::StemLow, 0 },
		{ 42068, 0x650b97d5a03a5927, Layer::StemLow, 0 },
		{ 6108, 0x1213971ea7ad8726, Layer::Blend, 0 },
		// Model 17's: the same but for the buffer its CM kernels take the features in
		{ 38704, 0xe5cfb545ab35dd80, Layer::Stem, 0 },
		{ 38884, 0x0d7fde1edd9732f1, Layer::Stem, 0 },
		{ 41884, 0xc4b8a68d0f8a0cec, Layer::StemLow, 0 },
		{ 41884, 0xe839142b5f2bafeb, Layer::StemLow, 0 },
		{ 42068, 0xc13490f3679c79c9, Layer::StemLow, 0 },
		{ 42068, 0x05c7b908bda8f49d, Layer::StemLow, 0 },
	};

	// XeFG's stems that can go by the motion map (RecordStem): the ones for depth and motion vectors smaller than the
	// output
	struct StemShader
	{
		size_t size;
		uint64_t hash;
		bool inverted;   // depth 1 is near
		bool cm = false; // model 17's, which write the features to a buffer
	};

	constexpr StemShader StemShaders[] = {
		{ 41888, 0x34de9edabd9d6241, false },
		{ 41888, 0x0e500914f10bb805, true },
		// for 10-bit outputs
		{ 42068, 0xeb22e9f2b50412ad, false },
		{ 42068, 0x650b97d5a03a5927, true },
		{ 41884, 0xc4b8a68d0f8a0cec, false, true },
		{ 41884, 0xe839142b5f2bafeb, true, true },
		{ 42068, 0xc13490f3679c79c9, false, true },
		{ 42068, 0x05c7b908bda8f49d, true, true },
	};

	// Unspoofed PCI IDs via DXCore on native Windows D3D12 (immune to DXGI/D3DKMT adapter spoofing),
	// falling back to RealVendor::PciIds when DLSSG_TO_XEFG_PCI is explicitly set or on D3D12OnVk.
	uint32_t HardwarePciIds(ID3D12Device* device)
	{
		if (Settings::Variable("PCI"))
			return RealVendor::PciIds(device);
		if (device && !D3D12OnVk::IsDevice(device))
		{
			if (HMODULE library = LoadLibraryExW(L"dxcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
			{
				using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
				auto makeFactory = reinterpret_cast<CreateFactory>(GetProcAddress(library, "DXCoreCreateAdapterFactory"));
				ComPtr<IDXCoreAdapterFactory> factory;
				ComPtr<IDXCoreAdapter> adapter;
				DXCoreHardwareID hw{};
				const bool ok = makeFactory && SUCCEEDED(makeFactory(IID_PPV_ARGS(&factory))) &&
					SUCCEEDED(factory->GetAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) &&
					SUCCEEDED(adapter->GetProperty(DXCoreAdapterProperty::HardwareID, &hw)) && hw.vendorID != 0;
				FreeLibrary(library);
				if (ok)
					return (hw.vendorID << 16) | (hw.deviceID & 0xFFFF);
			}
		}
		return RealVendor::PciIds(device);
	}

	bool IsRdna4Id(uint32_t ids)
	{
		// Navi 48 and 44
		const uint32_t id = ids & 0xFFFF;
		return ids >> 16 == RealVendor::Amd && ((id >= 0x7550 && id <= 0x755F) || (id >= 0x7590 && id <= 0x759F));
	}

	// Where PortUNetUp's QUAD kernels run. They take about a third less time than the others on RDNA4 (RX 9070 XT), but 40% more
	// on RDNA2 (RX 6700M). On RDNA3 (RX 7900 XTX) they were only timed together with a stem that is gone, 11% more for a whole
	// fake frame. Other GPUs keep the old ones until somebody measures them there
	bool IsRdna4(ID3D12Device* device)
	{
		return IsRdna4Id(HardwarePciIds(device)) || WaveMatrix::Layout() == WaveMatrix::AmdLayout::Rdna4;
	}

	// By PCI device: Navi 31 to 33, then the APUs: Phoenix and Hawk Point, Strix Point, Strix Halo, Krackan Point
	bool IsRdna3(uint32_t id)
	{
		return (id >= 0x7440 && id <= 0x749F) || id == 0x73F0 || id == 0x15BF || id == 0x15C8 || id == 0x1900 || id == 0x1901 || id == 0x150E ||
			id == 0x1586 || id == 0x1114 || id == 0x1902;
	}

	// By PCI device: NVIDIA's GB202, GB203, GB206 and GB207, then GB205, with their laptop and workstation cards. Not GB20B, which
	// shares the CPU's memory
	bool IsRtx50(uint32_t id) { return (id >= 0x2B80 && id <= 0x2DFF) || (id >= 0x2F00 && id <= 0x2F7F); }

	// DLSSG_TO_XEFG_QUAD_UPS, 0 or 1, decides for any GPU, to compare
	bool QuadUps(bool byDefault)
	{
		return Settings::Switch("QUAD_UPS").value_or(byDefault);
	}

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
		bool separate = false; // Blend and Stem: the one for 10-bit outputs
		// Held so that no other pipeline gets its address while it's known (XeFG recreates its pipelines with its
		// context)
		ComPtr<ID3D12PipelineState> pso;
		bool map = false, inverted = false; // Stem: it can go by the motion map (RecordStem), depth 1 is near
		mutable bool blended = false;       // and the sharp blend ran after it the last time
		// FlowUp: its pso is the dll's, which scales the flows. If that couldn't be created it's XeFG's
		bool scales = false;
		// and what XeFG's own is created from once it's asked for (OwnUpsample)
		std::vector<uint8_t> code;
		ComPtr<ID3D12RootSignature> rootSignature;
		ComPtr<ID3D12PipelineState> own;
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
	using NetworkPort::PathName;

	// The layers by part: coarse flow net, refinement flow net, fusion U-Net
	constexpr uint32_t PartOf(Layer layer)
	{
		return layer <= Layer::CoarseHead ? 0 : layer <= Layer::RefineHead ? 1 : 2;
	}
	// The parts the port's kernels run on a path: every part on every path but None
	constexpr bool Ports(Path path, uint32_t)
	{
		return path != Path::None;
	}
	constexpr const char* PartNames[Parts] = { "coarse flow net", "refinement flow net", "fusion U-Net" };
	constexpr const char* LayerNames[] = { "CoarseIn", "CoarseDown", "CoarseConv", "CoarseHead", "RefineIn", "RefineDown",
		"RefineConv", "RefineHead", "UNet0", "UNet1", "UNet2", "UNet3", "UNet4", "UNet5", "UNet6", "UNet7", "UNet8", "UNet9",
		"UNet10", "FlowUp", "Compose", "FeaturePack", "SdkImage", "Stem", "StemLow", "Blend" };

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

	// XeFG's motion vector splats and the dll's padded ones for the same root signatures, which take their place on a
	// list while padSplat is set (shaders/XeFGSplatPadded.hlsl). splatLock is its own lock: the hook that reads the
	// pairs also runs for pipelines the port sets while it holds lock
	struct SplatShader
	{
		size_t size;
		uint64_t hash;
		std::span<const uint8_t> padded;
		bool cmFlows; // of the network whose flows BeginCm scales
		std::span<const uint8_t> quarters = {}; // padded, for depth that says which quarters of a cell its pixels cover
		WORD nativeElf = 0;
		WORD nativePaddedElf = 0;
		WORD nativeQuartersElf = 0;
	};

	constexpr SplatShader SplatShaders[] = {
#ifdef XEFG_NATIVE_ACO
		{ 4000, 0xde5e3e4d72bb12dc, XeFGSplatPadded, false, XeFGSplatPaddedQuarters, ID_ACO_FORWARD_SCATTER, ID_ACO_FORWARD_PADDED, ID_ACO_FORWARD_PADDED_QUARTERS }, // model 18
		{ 4004, 0x93ba36c35641a467, XeFGSplatPaddedInverted, false, XeFGSplatPaddedQuartersInverted, ID_ACO_SDK_7456, ID_ACO_INVERTED_PADDED, ID_ACO_INVERTED_PADDED_QUARTERS }, // and with inverted depth
#else
		{ 4000, 0xde5e3e4d72bb12dc, XeFGSplatPadded, false, XeFGSplatPaddedQuarters }, // model 18
		{ 4004, 0x93ba36c35641a467, XeFGSplatPaddedInverted, false, XeFGSplatPaddedQuartersInverted }, // and with inverted depth
#endif
		{ 4016, 0x038bee45bfe0ecb3, XeFGSplatPadded17, true },
		{ 4020, 0xda46b1d8e75e9201, XeFGSplatPadded17Inverted, true },
	};

	struct Splat
	{
		ComPtr<ID3D12PipelineState> xefg, padded; // no padded one: it couldn't be created
		ComPtr<ID3D12PipelineState> quarters;     // nor this one
		// XeFGFlowScale.hlsl, only with a splat of the network BeginCm is for
		ComPtr<ID3D12RootSignature> scaleRootSignature;
		ComPtr<ID3D12PipelineState> scale;
		WORD nativeElf = 0;
		WORD nativePaddedElf = 0;
		WORD nativeQuartersElf = 0;
	};
	auto& splats = *new std::list<Splat>; // the entries stay where they are, a recording points to its own
	std::mutex splatLock;
	thread_local bool padSplat = false, quarterSplat = false; // and the one for quarters
	std::atomic_bool quartersUsable = false; // see QuartersUsable
	thread_local bool ownUpsample = false;
	thread_local uint32_t ran = 0; // NetworkPort::Ran, from Begin to End

	// What went wrong on a device and stays off there. It outlives the port, which only knows the device it is on: XeFG can
	// move between vkd3d-proton's D3D12 and its Vulkan device, and must not come back to what failed there. The device's
	// end clears it (DeviceEnd, Release), a new device starts with nothing
	struct Failures
	{
		std::atomic_bool matrices = false; // the cooperative matrix self-test
		std::atomic_bool cuda = false;     // anything of the CUDA kernels: one's creation, a launch, their self-test
		std::atomic_bool upsample = false; // the dll's flow upsample couldn't be created
		// XeFG didn't record the flow nets the same way in a later evaluation of a pair: every evaluation runs them
		std::atomic_bool share = false;
		// Model 17: its flows can't be scaled, or not be shared
		std::atomic_bool cm = false, cmShare = false;
		std::atomic_bool cmSharp = false; // and neither its stem nor its blend be the dll's
		// Bit by part. mismatched: XeFG recorded it in another way than the port knows, its shaders run for good. refused:
		// one of the kernels it takes couldn't be created. Another size or variant can take others, so XeFG's next
		// context asks again
		std::atomic_uint32_t mismatched = 0, refused = 0;

		std::set<const uint8_t*> kernels; // that couldn't be created, by blob. With lock held
		std::map<const uint8_t*, uint32_t> starvedKernels; // how often one had no memory. With lock held
		std::set<std::string> said;       // what goes without one, in the log already. With lock held
		std::set<std::string> lost;       // what those kernels were for, see NotCreated. With lock held
		std::string cmFailure;            // the last one, with failuresLock held
		std::string cmSharpFailure;       // and that of cmSharp, the same way
	};

	std::mutex failuresLock; // no other lock is taken while it's held
	// Never destroyed, as the port below
	auto& failures = *new std::map<ID3D12Device*, std::shared_ptr<Failures>>;

	void ForgetFailures(ID3D12Device* device)
	{
		std::scoped_lock guard(failuresLock);
		failures.erase(device);
	}

	// Held by a device, which releases it as it's destroyed: the next one can get its address
	struct DeviceEnd final : IUnknown
	{
		explicit DeviceEnd(ID3D12Device* device) : device(device) {}

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
		{
			if (!object)
				return E_POINTER;
			*object = riid == __uuidof(IUnknown) ? this : nullptr;
			if (!*object)
				return E_NOINTERFACE;
			AddRef();
			return S_OK;
		}

		ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }

		ULONG STDMETHODCALLTYPE Release() override
		{
			const ULONG left = --refs;
			if (!left)
			{
				ForgetFailures(device);
				delete this;
			}
			return left;
		}

		ID3D12Device* device; // not a reference, only its address
		std::atomic<ULONG> refs = 1;
	};

	std::shared_ptr<Failures> FailuresOf(ID3D12Device* device)
	{
		{
			std::scoped_lock guard(failuresLock);
			auto& known = failures[device];
			if (known)
				return known;
			known = std::make_shared<Failures>();
		}

		// D3D12OnVk's devices keep no private data, their owner calls Release
		if (!D3D12OnVk::IsDevice(device))
		{
			ComPtr<DeviceEnd> end;
			end.Attach(new DeviceEnd(device));
			// Not taken: it forgets the entry right here, before anything failed
			device->SetPrivateDataInterface(PrivateDataId(1), end.Get());
		}

		std::scoped_lock guard(failuresLock);
		auto& known = failures[device];
		if (!known)
			known = std::make_shared<Failures>();
		return known;
	}

	// Without a new entry
	std::shared_ptr<Failures> KnownFailures(ID3D12Device* device)
	{
		std::scoped_lock guard(failuresLock);
		const auto it = failures.find(device);
		return it == failures.end() ? nullptr : it->second;
	}

	// DLSSG_TO_XEFG_FAIL, for development: what is made to fail, as words. coarse, refine, unet, map, blend, clean, grouped: the
	// first kernel created for it, once in the process. memory: the first large buffer. upsample: the dll's flow upsample, once.
	// matrices: the cooperative matrix self-test's answer, always. Of the other kernel sets, tuned and products: a kernel of
	// KernelSet::Tuned and Fewer, weights: one layer's don't fit in Fewer's, check: the comparison finds another value, compare: it
	// can't be made
	bool FailOnPurpose(std::string_view word)
	{
		static const std::string setting = Settings::Variable("FAIL").value_or("");
		return !setting.empty() && setting.find(word) != std::string::npos;
	}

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

	// Of each command list class XeFG has recorded into
	enum Method { SetPipelineState, SetRootSignature, SetTable, SetConstant, SetConstants, SetCbv, SetSrv, SetUav,
		Dispatch, SetHeaps, ClearUint, CopyFull, IndirectCall, BundleCall, Methods };
	VtableHooks::Classes<Methods> listClasses;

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
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
			if (LayerProbe::Physical())
			{
				if constexpr (M == SetPipelineState) ((auditPipeline = args), ...);
				if constexpr (M == Dispatch) AuditDispatch(list, args...);
			}
#endif
			reinterpret_cast<F>(listClasses.Original(list, M))(list, args...);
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
	constexpr auto barrier = BarrierHook::Record;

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

	using NetworkPort::BufferView;
	using NetworkPort::KernelSet;
	using NetworkPort::KernelSets;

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
		UINT plainTailHeight = 0;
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

		std::shared_ptr<Failures> failures; // the list's device's
		uint32_t without = 0;               // bit by part: XeFG's own shaders run it in this evaluation, not captured

		bool sharp = false; // the blend is SharpBlend.hlsl's
		bool blended = false; // XeFG's blend was one the sharp one can replace
		Capture stem;       // XeFG's stem: the sharp blend needs what it was bound to
		bool motionMap = true;
		KernelSet kernels = KernelSet::Present; // that run, choice.kernels is what was asked for
		NetworkPort::StillUi stillUi; // Cleaner UI's
		bool still = false;     // port.stillUi is this pair's, and the blend's kernel that takes it is there
		bool stillWait = false; // still-ui-grown ran in this recording; defer UAV barrier to DispatchTailCompose
		NetworkPort::Choice choice;
		bool grouped = false;   // the map and the stem ran with choice.newPasses, the blend's kernel for it is there
		bool mapped = false; // it went by the motion map (RecordStem) and stored no warps
		bool canQuarter = false; // the splat is a padded one that has a twin for quarters
		bool quarters = false;   // which ran
		bool sharperEdge = false; // the map and the stem ran with Plugin::Options::sharperEdge, the blend has to as well

		// BeginCm's, see CmPairFlows
		bool cm = false;
		bool first = false;                         // the pair's first evaluation, with the features' pass
		const Splat* splat = nullptr;               // the pipeline set is XeFG's splat
		std::vector<ID3D12PipelineState*> before;   // of the dispatches before the splat
		ID3D12Resource* written = nullptr;          // the buffer that last went from a UAV to being read
		const Splat* passed = nullptr;              // XeFG has set up its splat
		bool pending = false;                       // which waits for the stem, with the barriers since
		Capture splatPass;
		std::vector<D3D12_RESOURCE_BARRIER> held;
		bool shareable = false;                     // the pair's other evaluations can go by this one
		bool flows = false;                         // the flow nets run at 0.5, else XeFG's passes have the times it gave them
		NetworkPort::CmBlend blend;                 // where the blend is the dll's, see RecordCmBlend
	};

	thread_local Recording current;
	thread_local Recording* recording = nullptr; // it, between Begin and End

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
		NvCuda::Kernel cuda; // instead of the two: a kernel of shaders/PortCuda.cu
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
		uint32_t idle[UNetLayers]{}; // evaluations in a row that had no use for one of the ups
		bool repacked = false, logged = false;

		// The CUDA kernels' (Path::Cuda): the convs' weights and params repacked once more for them, and their tensors,
		// which have another layout (shaders/PortCudaLayout.h). pm: the convs' outputs by layer, and after them a
		// flow net's first tensor or the copy of the U-Net's input texture; pmUps: the up layers' inputs
		ComPtr<ID3D12Resource> cudaWeights[UNetLayers], cudaParams[UNetLayers];
		Tensor pm[UNetLayers + 1], pmUps[UNetLayers];
		bool cudaRepacked = false;
		uint32_t cudaWaited = 0; // recordings since the port's own repack, which the CUDA kernels' reads the output of
	};

	// The 3x3 convs (PortConv*.h)
	enum class ConvKind
	{
		In224,        // 12068
		Stride2In112, // 11764
		In64,         // 20832
		Stride2In32,  // 20336
	};

	// A kernel of shaders/PortCuda.cu, created with blocks of warps * 32 threads
	struct CudaSpec
	{
		const char* name;
		uint32_t warps;
	};

	// A kernel to create: a DXIL or SPIR-V blob, or (cuda, size 0) a CUDA kernel, whose data is its CudaSpec's address
	struct Blob
	{
		const uint8_t* data;
		size_t size;
		const CudaSpec* cuda = nullptr;
		std::span<const uint8_t> rootSignature{}; // of a SPIR-V kernel that isn't in a table: ProductKernels'
	};

	template <size_t N> constexpr Blob B(const uint8_t (&blob)[N]) { return { blob, N }; }
	const uint8_t* Key(const CudaSpec& spec) { return reinterpret_cast<const uint8_t*>(&spec); }
	Blob C(const CudaSpec& spec) { return { Key(spec), 0, &spec }; }

	// The convs a CUDA kernel runs, and which one: per family of GPUs and size class, see shaders/PortCudaTuning.inc
	enum class CudaLayer : uint8_t
	{
		CoarseDown, CoarseConv, RefineDown, RefineConv, UNet0, UNet1, UNet2, UNet3, UNet4, UNet5, UNet6, UNet7, UNet8, UNet9,
		UNet10, UNet11,
	};
	enum class CudaFamily : uint8_t { Blackwell, Ampere, Turing };

	struct CudaPick
	{
		CudaFamily family;
		CudaLayer layer;
		int sizeClass;
		CudaSpec spec;
		uint32_t pl; // units a warp makes one after another
		const PortCuda::Variant* variant;
	};

	constexpr CudaPick CudaPicks[] = {
#define PICK(family, layer, size, kernel, warps, pl) \
		{ CudaFamily::family, CudaLayer::layer, size, { #kernel, warps }, pl, PortCuda::Find(#kernel) },
#include "shaders/PortCudaTuning.inc"
#undef PICK
	};
	static_assert(std::all_of(std::begin(CudaPicks), std::end(CudaPicks), [](const CudaPick& p) { return p.variant != nullptr; }),
		"PortCudaTuning.inc names a kernel PortCudaVariants.inc doesn't have");

	// The kernels around the convs
	constexpr CudaSpec CudaUp{ "up", 4 }, CudaToPm{ "to_pm", 4 }, CudaFromPm{ "from_pm", 4 }, CudaRepackW{ "repack_w", 4 },
		CudaRepackP{ "repack_p", 1 }, CudaTestFill{ "selftest_fill", 1 }, CudaTestRun{ "selftest", 1 };

	// The CUDA kernels' self-test: its launches recorded, its answer copied to where the CPU reads it, read
	enum class CudaTest { NotRun, Recorded, Copied, Passed, Failed };

	// Whether the GPU's cooperative matrices have the layout the Vulkan kernels are written for, AMD's of RDNA4
	// (PortMatrixSelfTest.comp): asked once per device, in the game's command buffer, answered some frames later
	enum class MatrixTest { NotRun, Recorded, Passed, Failed };

	// Which of the two layouts the Vulkan kernels are built for the self-test found: an invocation's accumulator
	// elements in consecutive rows (RDNA4) or in every other row (RDNA3), see shaders/PortMatrix.glsl. Rdna3Emulated:
	// the RDNA3 kernels on a GPU with the other layout, which shuffles them the elements (dev builds,
	// DLSSG_TO_XEFG_COOP_RDNA3_EMU=1)
	enum class MatrixLayout { Rdna4, Rdna3, Rdna3Emulated };

	// KernelSet::Fewer's kernels of the U-Net's layers with fewer products (Products.h), made from XeFG's weights
	struct ProductKernels
	{
		struct Layer
		{
			std::vector<std::vector<uint32_t>> code; // for every 16 output channels, empty: the weights don't fit
			uint64_t params = 0;                     // where the layer's start in params
		} layers[std::size(PortUNetProducts)];
		std::vector<uint32_t> params;
	};

	constexpr uint32_t Bit(KernelSet set) { return 1u << uint32_t(set); }

	// The kernel sets beside the present one (NetworkPort::KernelSet)
	struct Sets
	{
		uint32_t asked = 0;      // Bit by set: made and compared, or on their way
		uint32_t kept = 0;       // the ones that not only a trial asked for, which FreeTrials leaves
		bool off = false;        // given up, for as long as the port has its device
		bool ready = false;      // compared, they can run
		uint32_t settled = 0;    // bit by part: its kernels are created or given up
		uint32_t sizes[Parts]{}; // bit by size class: a part's that settled
		std::vector<std::string> notes; // see KernelSetsCheck
		uint32_t layers = 0;            // whose outputs were compared
		uint64_t ran[KernelSets]{};     // evaluations

		// Not to run: [Tuned's kernel, Fewer's][part][layer, or 0 for a flow net's first conv and 1 for the others]
		bool banned[2][Parts][UNetLayers]{};

		// The comparison: hashes of what every set's layers wrote for the same inputs
		uint32_t checking = 0, pending = 0; // the sets it's of, in the evaluation being recorded and in one the GPU may not be through
		uint32_t compared = 0, waited = 0;  // times they were all alike, evaluations since the last one
		uint32_t tries = 0;
		uint32_t unsettled = 0;             // evaluations in a row without all kernels, since
		ULONGLONG since = 0;
		ComPtr<ID3D12Resource> hashes;
		uint32_t* words = nullptr; // theirs, mapped: SetHash
		std::function<bool()> done;

		// Fewer's: XeFG's weights copied to where the CPU reads them, the kernels made from them, their parameters
		struct Products
		{
			ComPtr<ID3D12Resource> weights, upload, params;
			std::function<bool()> copied;
			uint32_t waited = 0;
			bool making = false, off = false, ready = false;
			std::shared_ptr<const ProductKernels> kernels;
		} products;
	};

	struct Port
	{
		ID3D12Device* device = nullptr;
		UINT increment = 0;
		std::map<const uint8_t*, Kernel> kernels; // the created ones, by blob
		std::set<const uint8_t*> wanted;          // the ones that not only a trial (Choice::trial) asked for
		ComPtr<ID3D12Resource> magic;             // the AMD intrinsics' UAV
		int rdna4 = -1;                           // IsRdna4, -1: not asked yet
		ComPtr<ID3D12Resource> matrixTestOut;     // the self-test's answer, mapped
		MatrixTest matrixTest = MatrixTest::NotRun;
		MatrixLayout matrixLayout = MatrixLayout::Rdna4;
		uint32_t matrixTestFrames = 0;            // recordings since the test's
		uint32_t dotTable = 0;                    // PortDotConvs' for the device's subgroup size: 0 for 32, 1 for 64
		bool dxilDots = false;                    // the dot product kernels are DXIL (PortDotDxil.h), not SPIR-V
		CudaTest cudaTest = CudaTest::NotRun;
		ComPtr<ID3D12Resource> cudaTestData, cudaTestOut, cudaTestReadback;
		uint32_t cudaTestFrames = 0;              // recordings since the test's last step
		uint32_t cudaSm = 0;                      // what the CUDA kernels the driver picked are built for: 75, 86, 89, 120
		// The last launches' arguments: NVAPI is said to copy them when a launch is recorded, these outlive the command
		// list in case it doesn't
		std::deque<std::array<uint64_t, 9>> cudaArguments;
		Part coarse, refine, unet;
#ifdef XEFG_NATIVE_ACO
		// Each physical layout keeps its own zero halo across mixed-arm submissions.
		Tensor refineRowTensors[8], refineTileTensors[8];
		Tensor coarsePitchTensors[3][4];
		static_assert(ID_ACO_INVERTED_PADDED_QUARTERS >= ID_ACO_COMPOSE_8BIT);
		std::array<ComPtr<ID3D12PipelineState>, ID_ACO_INVERTED_PADDED_QUARTERS - ID_ACO_LUMA + 1> sdkImages;
		ComPtr<ID3D12PipelineState> fullCameraCompose;
		ComPtr<ID3D12PipelineState> wideFeature, fullFrameFeature;
		NativeAco::Pipeline tailCompose, tailCompose1440;
		NativeAco::Pipeline pairFeature, pairTail, pairCompose, mapTail, mapTailHudless, mapTailScrgb, mapTailHudlessScrgb;
		NativeAco::Pipeline mapTailStill, mapTailStillScrgb, acoCentreBlend, acoStillUiGrown;
		NativeAco::Pipeline acoStillUiDetect, acoPanelsDetect, acoStillUiKnown, acoPanelsFound;
		uint32_t stillBitmapAt = 0;
		NativeAco::Pipeline acoMotionMap, acoMotionMapForward, acoMotionMapJitter;
		NativeAco::Pipeline acoStemMap, acoStemMapPq, acoStemMapJitter, acoStemMapPqJitter;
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
		Sets sets;
		ComPtr<ID3D12Resource> motionMap; // XeFGMotionMap.hlsl's
		ComPtr<ID3D12Resource> lastLayer; // XeFGLastLayer.hlsl's
		ComPtr<ID3D12Resource> stillUi; // XeFGStillUi.hlsl's, of the pair being recorded once stillMade
		uint32_t stillSize[2]{}; // the output it's laid out for
		bool stillMade = false;
		bool centreMade = false; // and has XeFGCentre.hlsl's square
		uint32_t stillTurn = 0; // which of its two states is the last pair's
		std::shared_ptr<Failures> failures; // the device's
		std::function<bool()> done;         // whether the GPU is through the last evaluation that used the port
		bool tracked = false;               // and whether that is more than a guess (DeferredDestroy::Entry)
		uint64_t memoryAt = 0;  // after a failed allocation the tick (GetTickCount64) from which on the next one is tried
		uint32_t starved = 0;   // bit by part: it had no memory then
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

	// What the GPU may still use of the port's: kept by DeferredDestroy until it's done with it. The list is for Release,
	// after which nothing of its device may be left
	struct Retired
	{
		ID3D12Device* device;
		ComPtr<ID3D12Resource> buffer;
		std::unique_ptr<Port> port;
	};
	auto& retired = *new std::vector<std::weak_ptr<Retired>>; // with lock held

	void Retire(std::shared_ptr<Retired> what, std::function<bool()> done, bool tracked)
	{
		std::erase_if(retired, [](const auto& r) { return r.expired(); });
		retired.push_back(what);
		DeferredDestroy::Add(std::move(what), std::move(done), tracked);
	}

	// A buffer that others take the place of, in the evaluation being recorded
	void Retire(ComPtr<ID3D12Resource>& buffer)
	{
		if (buffer)
			Retire(std::make_shared<Retired>(Retired{ CurrentPort().device, std::move(buffer), nullptr }), DeferredDestroy::currentDone,
				DeferredDestroy::currentTracked);
		buffer.Reset();
	}

	uint64_t Fnv(const void* data, size_t size)
	{
		uint64_t hash = 0xCBF29CE484222325;
		for (size_t i = 0; i < size; i++)
			hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001B3;
		return hash;
	}

	// Full video memory is a matter of moments. What needs a buffer goes without until the next try, not for good
	bool WaitsForMemory() { return GetTickCount64() < CurrentPort().memoryAt; }

	void NoMemory(const char* what, uint64_t size, HRESULT hr)
	{
		auto& port = CurrentPort();
		constexpr uint64_t RetryMs = 2000;
		// A small buffer can still fit between two tries of a large one: this and the line below take turns then, for as long
		// as it lasts
		if (!port.memoryAt)
			Log::Counted("warn", std::format("Network port: creating {} of {} KB failed ({:08X}), what needs it runs XeFG's shaders "
				"until it works. It's tried again every {} s", what, (size + 1023) / 1024, uint32_t(hr), RetryMs / 1000));
		port.memoryAt = GetTickCount64() + RetryMs;
	}

	ComPtr<ID3D12Resource> CreateBuffer(uint64_t size, D3D12_HEAP_TYPE type = D3D12_HEAP_TYPE_DEFAULT,
		D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON,
		D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)
	{
		auto& port = CurrentPort();
		if (WaitsForMemory())
			return nullptr;

		D3D12_HEAP_PROPERTIES heap{ type };
		D3D12_RESOURCE_DESC desc{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 },
			D3D12_TEXTURE_LAYOUT_ROW_MAJOR, flags };
		ComPtr<ID3D12Resource> buffer;

		static bool failedOnce = false;
		const bool fail = size > 1 << 20 && !failedOnce && FailOnPurpose("memory") && (failedOnce = true);
		// Committed resources start zeroed: the tensors' halos stay zero, the kernels never write them
		if (const HRESULT hr = fail ? E_OUTOFMEMORY : port.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			state, nullptr, IID_PPV_ARGS(&buffer)); FAILED(hr))
		{
			NoMemory("a buffer", size, hr);
			return nullptr;
		}
		if (std::exchange(port.memoryAt, 0))
			Log::Counted("info", "Network port: there is memory again");
		buffer->SetName(L"dlssg-to-xefg network port");
		return buffer;
	}

	// The kernels a part needs are created on a worker thread; until they're all there the part runs XeFG's own shaders
	struct Job
	{
		uint64_t generation;
		ComPtr<ID3D12Device> device;
		Blob blob;
		const char* what; // it's for
		uint64_t trial = 0;               // for one, which FreeTrials ends: trials then
		std::shared_ptr<const void> keep; // what the blob is in, where that isn't the dll
		std::function<void()> make;       // to do instead of creating a kernel, the blob is only its name
		Port* port = nullptr;
	};

	std::tuple<uint64_t, uint64_t, const uint8_t*> Name(const Job& job) { return { job.generation, job.trial, job.blob.data }; }

	struct Queue
	{
		std::mutex mutex; // never held together with lock the other way round: lock, then this
		std::condition_variable wake, idle;
		std::deque<Job> jobs;
		std::set<std::tuple<uint64_t, uint64_t, const uint8_t*>> pending; // queued or being created: Name
		std::atomic_uint32_t total = 0, done = 0;              // of the work since the queue was last empty
		bool started = false;
		ID3D12Device* busy = nullptr; // the device of the job the worker holds
	};

	// Never destroyed, the worker waits on it for the life of the process
	Queue& queue = *new Queue;
	// Counts the port's devices: a job of an older one is dropped instead of written into the port
	std::atomic_uint64_t generation = 0;
	// and how often what trials asked for was freed, the same way
	std::atomic_uint64_t trials = 1;

	// NetworkPort::EndTrials was called. The next evaluation frees, not the caller: one that is being recorded may be between two
	// passes that need each other
	std::atomic_bool trialsEnded = false;

	bool Stale(const Job& job) { return job.generation != generation || (job.trial && job.trial != trials); }

	// Set while this thread creates one of the port's own pipelines, which OnPipeline then leaves alone
	thread_local bool creatingKernel = false;

#ifdef XEFG_NATIVE_ACO
	Blob ConvBlob(Path path, ConvKind kind, int sizeClass, bool early = false);
	Blob RefineInBlob();
#endif
	// What some kernels are for, in the log and in the test's line (NotCreated)
	constexpr const char *TunedName = "RDNA2 kernels", *ProductsName = "fewer products", *HashName = "kernel check",
		*GroupedName = "new passes";

	HRESULT CreateKernel(const Job& job, Kernel& kernel)
	{
		// See FailOnPurpose, by the names Ready gets
		constexpr std::pair<const char*, const char*> Words[] = { { "coarse", "coarse flow net" }, { "refine", "refinement flow net" },
			{ "unet", "fusion U-Net" }, { "tuned", TunedName }, { "products", ProductsName }, { "map", "motion map" },
			{ "compare", HashName }, { "blend", "sharp blend" }, { "clean", "Cleaner UI" }, { "grouped", GroupedName } };
		static bool failedOnce[std::size(Words)]{};
		for (size_t i = 0; i < std::size(Words); i++)
			if (!failedOnce[i] && !strcmp(Words[i].second, job.what) && FailOnPurpose(Words[i].first))
			{
				failedOnce[i] = true;
				return E_FAIL;
			}

		if (job.blob.cuda)
		{
			kernel.cuda = NvCuda::Create(job.device.Get(), job.blob.cuda->name, job.blob.cuda->warps * 32);
			return kernel.cuda ? S_OK : E_FAIL;
		}

		const auto data = job.blob.data;
		const auto size = job.blob.size;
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
		find(PortDotRdna2Kernels);
		find(PortTensorHashKernels);
		if (!job.blob.rootSignature.empty())
			rootSignature = { job.blob.rootSignature.data(), job.blob.rootSignature.size() };
#ifdef WMMA_EMULATION
		find(PortCoopRdna3EmuKernels);
#endif

		if (const HRESULT hr = job.device->CreateRootSignature(0, rootSignature.data, rootSignature.size,
			IID_PPV_ARGS(&kernel.rootSignature)); FAILED(hr))
			return hr;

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
		return result;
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
				queue.busy = job.device.Get();
			}

			const bool stale = Stale(job);
			Kernel kernel;
			HRESULT result = S_OK;
			if (!stale && job.make)
				job.make();
			else if (!stale)
			{
				if (!created)
					started = std::chrono::steady_clock::now();
				result = CreateKernel(job, kernel);
				created++;
			}

			// A driver can say so of a kernel it never creates, which mustn't be tried for the rest of the session
			constexpr uint32_t MemoryTries = 30;
			bool again = false;
			{
				std::scoped_lock guard(lock);
				if (!Stale(job) && !job.make)
				{
					auto& port = *job.port;
					again = result == E_OUTOFMEMORY && !job.blob.cuda && ++port.failures->starvedKernels[job.blob.data] < MemoryTries;
					// It's there already where a trial and the settings asked for it at once
					if (SUCCEEDED(result))
						port.kernels.try_emplace(job.blob.data, std::move(kernel));
					// The CUDA path goes as a whole
					else if (job.blob.cuda)
						port.failures->cuda = true;
					else if (again)
						NoMemory("a kernel", job.blob.size, result);
					// Only what needs this one goes without, see Ready
					else
						port.failures->kernels.insert(job.blob.data), port.failures->lost.insert(job.what);
				}
			}

			if (FAILED(result) && job.blob.cuda)
				Log::Error("Network port: creating the CUDA kernel {} failed, the CUDA kernels stay off on this device", job.blob.cuda->name);
			else if (FAILED(result) && !again)
				Log::Error("Network port: {}: creating a kernel failed ({:08X}, {} bytes, {:016x})", job.what, uint32_t(result),
					job.blob.size, Fnv(job.blob.data, job.blob.size));

			// Nothing of the job's device is held once the worker is idle (Release waits for that)
			job.device.Reset();
			job.keep.reset();
			kernel = {};

			bool drained;
			{
				std::scoped_lock guard(queue.mutex);
				queue.pending.erase(Name(job));
				queue.done++;
				if (drained = queue.jobs.empty())
					queue.total = queue.done = 0;
				queue.busy = nullptr;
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
	bool Enqueue(std::vector<Job> jobs)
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

		for (auto& job : jobs)
			if (queue.pending.insert(Name(job)).second)
			{
				if (!job.port)
					job.port = &CurrentPort();
				queue.jobs.push_back(std::move(job));
				queue.total++;
			}
		queue.wake.notify_one();
		return true;
	}

	// Takes the jobs which says back that no worker has begun, with queue.mutex held
	void Unqueue(const std::function<bool(const Job&)>& which)
	{
		std::erase_if(queue.jobs, [&](const Job& job)
			{
				if (!which(job))
					return false;
				queue.pending.erase(Name(job));
				queue.total--;
				return true;
			});
		if (queue.jobs.empty() && !queue.busy)
			queue.total = queue.done = 0;
	}

	// What recording a part or a pass gave. All but Done: nothing recorded that matters, XeFG's dispatches run. For Mismatch
	// it isn't what the port knows, so they do for good
	enum class Result
	{
		Mismatch,
		NotReady, // for this frame only, kernels are still being created
		NoMemory, // for a moment
		Refused,  // one of its kernels couldn't be created on this device
		Done
	};

	// Done: the kernels are all created. The ones that aren't are queued, with lock held. what goes by them, for the log
	Result Ready(ID3D12Device* device, const std::vector<Blob>& blobs, const char* what)
	{
		auto& port = CurrentPort();
		const bool trial = recording && recording->choice.trial;
		std::vector<Job> missing;
		for (const auto& blob : blobs)
		{
			if (!trial)
				port.wanted.insert(blob.data);
			if (port.kernels.contains(blob.data))
				continue;
			if (port.failures->kernels.contains(blob.data))
			{
				if (port.failures->said.insert(what).second)
					Log::Error("Network port: {}: off on this device, one of its kernels couldn't be created", what);
				return Result::Refused;
			}
			missing.push_back({ generation, device, blob, what, trial ? trials.load() : 0, {}, {}, &port });
		}

		if (missing.empty())
			return Result::Done;

#ifdef XEFG_NATIVE_ACO
		if (NativeAco::Configuration().test != NativeAco::Mode::Individual)
		{
			for (const auto& job : missing)
			{
				Kernel kernel;
				if (FAILED(CreateKernel(job, kernel)))
					return Result::Refused;
				port.kernels.emplace(job.blob.data, std::move(kernel));
			}
			return Result::Done;
		}
#endif
		if (!WaitsForMemory() && !Enqueue(std::move(missing)))
		{
			static const bool logged = (Log::Error("Network port: its worker thread doesn't start, XeFG's shaders run until it does"), true);
			(void)logged;
		}
		return Result::NotReady;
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

	// The set of kernels being recorded, while one of these is alive
	KernelSet recorded = KernelSet::Present; // with lock held
	struct Kernels
	{
		explicit Kernels(KernelSet set) { recorded = set; }
		~Kernels() { recorded = KernelSet::Present; }
	};

	// blob, the tuned kernel of a layer (Sets::banned's), is to run in the present one's place
	bool Tuned(uint32_t part, uint32_t layer, const uint8_t* blob)
	{
		const auto& port = CurrentPort();
		return recorded != KernelSet::Present && !port.sets.banned[0][part][layer] && port.kernels.contains(blob);
	}

	// blob was recorded, for NetworkPort::Ran
	void RanKernel(const uint8_t* blob)
	{
		if (recorded != KernelSet::Present && std::ranges::any_of(PortDotRdna2Kernels, [blob](const auto& k) { return k.blob == blob; }))
			ran |= NetworkPort::RanTuned;
	}

	const PortDotConv& DotConv(ConvKind kind, int sizeClass)
	{
		const auto& port = CurrentPort();
		if (recorded != KernelSet::Present)
		{
			const bool down = kind == ConvKind::Stride2In112 || kind == ConvKind::Stride2In32;
			const auto& tuned = PortDotRdna2Convs[int(kind)][sizeClass];
			if (Tuned(kind == ConvKind::In224 || kind == ConvKind::Stride2In112 ? 0 : 1, down ? 0 : 1, tuned.blob))
				return tuned;
		}
		return (port.dxilDots ? PortDotDxilConvs : PortDotConvs)[port.dotTable][int(kind)][sizeClass];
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

		if (kind == ConvKind::In224 || kind == ConvKind::Stride2In112)
		{
			constexpr ConvConfig configs[3] = { { 2, 2, 6, 3 }, { 1, 2, 4, 1 }, { 2, 2, 8, 1 } };
			return configs[sizeClass];
		}
		constexpr ConvConfig stride2In32[3] = { { 2, 1, 2, 1 }, { 2, 2, 2, 1 }, { 1, 4, 2, 1 } };
		constexpr ConvConfig in64[3] = { { 2, 1, 2, 1 }, { 2, 2, 2, 1 }, { 2, 2, 2, 1 } };
		return (kind == ConvKind::In64 ? in64 : stride2In32)[sizeClass];
	}

	// early: see Early
	Blob ConvBlob(Path path, ConvKind kind, int sizeClass, bool early)
	{
#define PORT_CONV(prefix, layer) \
	{ { prefix##layer##Small, sizeof(prefix##layer##Small) }, { prefix##layer##Medium, sizeof(prefix##layer##Medium) }, \
	  { prefix##layer##Large, sizeof(prefix##layer##Large) } }
		static constexpr Blob ags[4][3] = { PORT_CONV(PortConvAgs, In224), PORT_CONV(PortConvAgs, Stride2In112),
			PORT_CONV(PortConvAgs, In64), PORT_CONV(PortConvAgs, Stride2In32) };
		static constexpr Blob agsEarly[4][3] = { PORT_CONV(PortConvAgsEarly, In224), PORT_CONV(PortConvAgsEarly, Stride2In112),
			PORT_CONV(PortConvAgsEarly, In64), PORT_CONV(PortConvAgsEarly, Stride2In32) };
		static constexpr Blob rdna3[4][3] = { PORT_CONV(PortConvRdna3, In224), PORT_CONV(PortConvRdna3, Stride2In112),
			PORT_CONV(PortConvRdna3, In64), PORT_CONV(PortConvRdna3, Stride2In32) };
#ifdef WMMA_EMULATION
		static constexpr Blob rdna3Emu[4][3] = { PORT_CONV(PortConvRdna3Emu, In224),
			PORT_CONV(PortConvRdna3Emu, Stride2In112), PORT_CONV(PortConvRdna3Emu, In64),
			PORT_CONV(PortConvRdna3Emu, Stride2In32) };
#endif
#undef PORT_CONV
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
			return (early ? agsEarly : ags)[int(kind)][sizeClass];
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
	const PortUNetVariant (*UNetVariants(Path path, bool early))[12]
	{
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
			return early ? PortUNetAgsEarlyLayers : PortUNetAgsLayers;
		}
	}

	// A kernel that only this one of the AMD intrinsics' two sets for RDNA4 has couldn't be created. With lock held
	bool SetFailed(bool early)
	{
		const auto& failed = CurrentPort().failures->kernels;
		if (failed.empty())
			return false;
		const auto lost = [&failed](const uint8_t* blob, const uint8_t* other) { return blob != other && failed.contains(blob); };
		for (int size = 0; size < 3; size++)
		{
			for (const auto kind : { ConvKind::In224, ConvKind::Stride2In112, ConvKind::In64, ConvKind::Stride2In32 })
				if (lost(ConvBlob(Path::AmdIntrinsics, kind, size, early).data, ConvBlob(Path::AmdIntrinsics, kind, size, !early).data))
					return true;
			for (int layer = 0; layer < 12; layer++)
				if (lost(UNetVariants(Path::AmdIntrinsics, early)[size][layer].blob, UNetVariants(Path::AmdIntrinsics, !early)[size][layer].blob))
					return true;
		}
		return false;
	}

	// The AMD intrinsics' kernels are the second set's (ags_early in shaders/build.py), which wait less for memory: always but
	// for a test or DLSSG_TO_XEFG_EARLY_LOADS=0. RDNA4's layout has one, the others run what they always do. Where one of a
	// set's kernels couldn't be created it's the other set, also in a test, which else turned the part off for good
	bool Early(const Recording& r)
	{
		if (r.strict || r.path != Path::AmdIntrinsics || WaveMatrix::Layout() != WaveMatrix::AmdLayout::Rdna4)
			return false;
		return r.choice.earlyLoads != SetFailed(r.choice.earlyLoads);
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

	void LogSets(const Port& port)
	{
		if (const auto& ran = port.sets.ran; ran[1] || ran[2])
			Log::Info("Network port: kernel sets: {} generated frames on the present kernels, {} on the ones tuned for RDNA2, {} with fewer "
				"products too", ran[0], ran[1], ran[2]);
	}

	// Lists that use what the port has on its device may still run
	void LeaveDevice()
	{
		auto retirePort = [](Port& p)
			{
				if (p.device)
				{
					LogSets(p);
					auto done = std::move(p.done);
					const bool tracked = p.tracked;
					ID3D12Device* const old = p.device;
					Retire(std::make_shared<Retired>(Retired{ old, nullptr, std::make_unique<Port>(std::move(p)) }),
						std::move(done), tracked);
				}
				p = Port{};
			};
		retirePort(defaultPort);
#ifdef XEFG_NATIVE_ACO
		retirePort(dedicatedPort);
#endif
		portDevice = nullptr;
		generation++;
	}

	// Moves the port to a device. Its kernels come from the worker as they're needed (Ready)
	bool Prepare(ID3D12Device* device)
	{
		auto& port = CurrentPort();
		if (port.device == device)
		{
			port.done = DeferredDestroy::currentDone;
			port.tracked = DeferredDestroy::currentTracked;
			return true;
		}

		if (portDevice != device)
		{
			LeaveDevice();
			portDevice = device;
		}
		port.device = device;
		port.failures = FailuresOf(device);
		port.done = DeferredDestroy::currentDone;
		port.tracked = DeferredDestroy::currentTracked;
		port.increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		// The dot product kernels: SPIR-V on D3D12OnVk, DXIL on the others, of the device's subgroup or wave size
		port.dxilDots = !D3D12OnVk::IsDevice(device);
		port.dotTable = (port.dxilDots ? WaveMatrix::DotWaveSize() : D3D12OnVk::DotSubgroupSize(device)) == 64;
		return true;
	}

	// The buffer the kernels of every part can take
	bool EnsureMagic()
	{
		auto& port = CurrentPort();
		return port.magic || (port.magic = CreateBuffer(4096));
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

	// XeFG's root constants (b0, or another register) of the captured dispatch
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
	void UsePass(ID3D12GraphicsCommandList* list, const Kernel& kernel)
	{
		setRootSignature(list, kernel.rootSignature.Get());
		setPipelineState(list, kernel.pso.Get());
	}

	void Use(ID3D12GraphicsCommandList* list, const Kernel& kernel)
	{
		if (recording && recording->strict) throw MissingNativeKernel{};
		UsePass(list, kernel);
	}

	// The cooperative matrices of list's device have the kernels' layout. Until the self-test has answered they don't:
	// it's recorded into list once its kernel is there, and read on a later recording, when the GPU has run it
	bool MatricesTested(ID3D12GraphicsCommandList* list)
	{
		auto& port = CurrentPort();
		std::scoped_lock guard(lock);
		ComPtr<ID3D12Device> device;
		if (FAILED(list->GetDevice(IID_PPV_ARGS(&device))))
			return false;
		Prepare(device.Get());
		if (port.failures->matrices)
			return false;

		constexpr uint32_t Words = 33, Sentinel = 0xD0E5 | 32 << 16, WaitFrames = 240;
		if (port.matrixTest == MatrixTest::NotRun)
		{
			const Result ready = Ready(device.Get(), { B(PortMatrixSelfTest) }, "cooperative matrix path");
			port.failures->matrices = ready == Result::Refused;
			// Only D3D12OnVk takes a shader's writes into mapped memory, and only it has cooperative matrices
			if (ready != Result::Done || !(port.matrixTestOut = CreateBuffer(4096, D3D12_HEAP_TYPE_READBACK)))
				return false;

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
				const bool rdna4 = all(0x600D), rdna3 = all(0x600E), ok = (rdna4 || rdna3) && !FailOnPurpose("matrices");
				port.matrixTest = ok ? MatrixTest::Passed : MatrixTest::Failed;
				port.matrixLayout = rdna3 ? MatrixLayout::Rdna3 : MatrixLayout::Rdna4;
#ifdef WMMA_EMULATION
				if (rdna4 && Settings::Number("COOP_RDNA3_EMU") == 1)
					port.matrixLayout = MatrixLayout::Rdna3Emulated;
#endif
				if (ok)
					Log::Info("Network port: cooperative matrices have the kernels' {} layout",
						port.matrixLayout == MatrixLayout::Rdna4 ? "RDNA4" :
						port.matrixLayout == MatrixLayout::Rdna3 ? "RDNA3" : "RDNA3 (emulated by shuffles)");
				else
					Log::Warn("Network port: cooperative matrices have another layout ({:08X} {:08X} .. {:08X}), they stay off on "
						"this device", words[0], words[1], words[31]);
			}
			else if (!words || ++port.matrixTestFrames > WaitFrames)
			{
				port.matrixTest = MatrixTest::Failed;
				Log::Warn("Network port: the cooperative matrix self-test never answered, they stay off on this device");
			}
			if (port.matrixTest == MatrixTest::Failed)
				port.failures->matrices = true;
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
		Retire(t.buffer);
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

	struct PassBufferView { UINT slot; bool write; ID3D12Resource* resource; };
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
		std::initializer_list<PassBufferView> buffers, std::initializer_list<TableView> tables, UINT magicSlot = 0)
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

	// One repacking dispatch (PortCoarse.hlsl KIND 10..17): count threads, XeFG's buffers t0 / t1 -> out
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

	// A layer's buffers; the ones it had may still be in flight
	bool CreateLayer(Part& part, uint32_t i, uint64_t weightBytes, uint64_t paramBytes)
	{
		Retire(part.weights[i]);
		Retire(part.params[i]);
		part.weights[i] = CreateBuffer(weightBytes);
		part.params[i] = CreateBuffer(paramBytes);
		return part.weights[i] && part.params[i];
	}

	// The repacked buffers are read-only from here on: after each ExecuteCommandLists they decay to common and get
	// promoted on reads
	void ToRead(ID3D12GraphicsCommandList* list, Part& part)
	{
		// The CUDA kernels' weights are made from these
		part.cudaRepacked = false;
		part.cudaWaited = 0;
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
			const bool refineGrid=(dst.width==160 && dst.height==90) || (dst.width==240 && dst.height==135) ||
				(NativeAco::V2AnyRes() && NativeAco::UsesSelectedKernels(NativeAco::current));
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

	// ---- The kernel sets beside the present one (NetworkPort::KernelSet) ----

	constexpr uint32_t HashWords = KernelSets * Parts * UNetLayers * 4;
	// PortTensorHash.comp's sums for what a layer of a set wrote, the third counts the pixels
	uint32_t* SetHash(KernelSet set, uint32_t part, uint32_t layer)
	{
		return CurrentPort().sets.words + ((uint32_t(set) * Parts + part) * UNetLayers + layer) * 4;
	}

	void SetNote(std::string text)
	{
		auto& notes = CurrentPort().sets.notes;
		if (std::ranges::find(notes, text) != notes.end())
			return;
		Log::Warn("Network port: kernel sets: {}, the present one runs there", text);
		notes.push_back(std::move(text));
	}

	void GiveSetsUp(const char* why)
	{
		auto& s = CurrentPort().sets;
		s.off = true;
		s.ready = false;
		s.checking = 0;
		s.notes = { std::format("all kernels: {}", why) };
		Log::Warn("Network port: kernel sets: given up ({}), the present one runs", why);
	}

	// What only trials asked for (NetworkPort::EndTrials), which the lists before may still use
	void FreeTrials()
	{
		auto& port = CurrentPort();
		trials++;
		{
			std::scoped_lock guard(queue.mutex);
			Unqueue([](const Job& job) { return job.trial != 0; });
		}

		auto& s = port.sets;
		auto old = std::make_unique<Port>();
		for (auto it = port.kernels.begin(); it != port.kernels.end();)
			if (const auto kernel = it++; !port.wanted.contains(kernel->first))
				old->kernels.insert(port.kernels.extract(kernel));
		if (!(s.kept & Bit(KernelSet::Fewer)))
		{
			for (size_t n = 0; s.products.kernels && n < std::size(PortUNetProducts); n++)
				for (const auto& code : s.products.kernels->layers[n].code)
				{
					// Something else can get its address
					const auto blob = reinterpret_cast<const uint8_t*>(code.data());
					port.failures->kernels.erase(blob);
					port.failures->starvedKernels.erase(blob);
				}
			old->sets.products = std::exchange(s.products, {});
		}
		if (!s.kept)
		{
			LogSets(port);
			old->sets.hashes = std::move(s.hashes);
			s = {};
		}
		s.asked = s.kept;
		if (const size_t count = old->kernels.size())
			Log::Info("Network port: {} kernels that only the test ran are freed", count);
		Retire(std::make_shared<Retired>(Retired{ port.device, nullptr, std::move(old) }), port.done, port.tracked);
	}

	enum class Made { Yes, No, NotYet };

	// A kernel of the sets: there, given up, or on its way from now on. kept: one of them stays after a trial
	Made MakeKernel(ID3D12Device* device, const Blob& blob, const char* what, bool kept, std::shared_ptr<const void> keep = nullptr)
	{
		auto& port = CurrentPort();
		if (kept)
			port.wanted.insert(blob.data);
		if (port.kernels.contains(blob.data))
			return Made::Yes;
		if (port.failures->kernels.contains(blob.data))
			return Made::No;
		if (!WaitsForMemory())
			Enqueue({ { generation, device, blob, what, kept ? 0 : trials.load(), std::move(keep), {}, &port } });
		return Made::NotYet;
	}

	// A tuned kernel, of a layer or a flow net's convs (what). sets: a Bit for each it's for
	struct SetKernel
	{
		Blob blob;
		uint32_t sets;
		const char* what;
		int layer = -1;
	};

	// Gets a part's kernels made, each by itself: the present one stands in for one that can't be. more: something of the part's
	// is still to come
	void SettlePart(ID3D12Device* device, uint32_t part, int sizeClass, const std::vector<SetKernel>& kernels, bool more = false)
	{
		auto& s = CurrentPort().sets;
		bool settled = !more;
		for (const auto& blob : { B(PortTensorHash), B(PortTextureHash) })
		{
			const Made made = MakeKernel(device, blob, HashName, s.kept != 0);
			if (made == Made::No)
				return GiveSetsUp("they can't be compared");
			settled &= made == Made::Yes;
		}
		for (const auto& kernel : kernels)
		{
			if (!(kernel.sets & s.asked))
				continue;
			const Made made = MakeKernel(device, kernel.blob, TunedName, (kernel.sets & s.kept) != 0);
			if (made == Made::No)
				SetNote(std::format("tuned, {} {}{}: its kernel couldn't be created", PartNames[part], kernel.what,
					kernel.layer < 0 ? "" : std::format(" {}", kernel.layer)));
			settled &= made != Made::NotYet;
		}

		// Another size can take other kernels. One that was compared before counts, two contexts could take turns
		if (settled && !(s.sizes[part] & 1u << sizeClass))
			s.compared = s.tries = 0;
		s.sizes[part] |= settled ? 1u << sizeClass : 0;
		s.settled = settled ? s.settled | 1u << part : s.settled & ~(1u << part);
	}

	// Hashes a layer's output for the comparison. texture: the U-Net's, of the tensor's size
	void HashTensor(ID3D12GraphicsCommandList* list, uint32_t part, uint32_t layer, const Tensor& t, D3D12_GPU_DESCRIPTOR_HANDLE texture = {})
	{
		auto& port = CurrentPort();
		Use(list, K(texture.ptr ? PortTextureHash : PortTensorHash));
		const uint32_t blocks = texture.ptr ? 1 : t.channels / 16;
		const uint32_t k[12] = { t.width, t.height, t.padded, t.rows, blocks, uint32_t(SetHash(recorded, part, layer) - port.sets.words) };
		setConstants(list, 0, 12, k, 0);
		if (texture.ptr)
			setTable(list, 6, texture);
		else
			setUav(list, 1, t.buffer->GetGPUVirtualAddress());
		setUav(list, texture.ptr ? 5 : 3, port.sets.hashes->GetGPUVirtualAddress());
		dispatch(list, (t.width * t.height + 63) / 64, blocks, 1);
		UavBarrier(list);
	}

	const ProductKernels::Layer* ProductLayer(uint32_t layer)
	{
		const auto& s = CurrentPort().sets;
		for (size_t n = 0; s.products.ready && !s.banned[1][2][layer] && n < std::size(PortUNetProducts); n++)
			if (PortUNetProducts[n].layer == layer && !s.products.kernels->layers[n].code.empty())
				return &s.products.kernels->layers[n];
		return nullptr;
	}

	constexpr uint32_t Comparisons = 3; // evaluations whose layers have to be alike

	// What the comparison found, once the GPU is through it
	void CompareSets()
	{
		constexpr uint32_t Tensors[Parts] = { 8, 8, UNetLayers };
		auto& s = CurrentPort().sets;
		const uint32_t sets = std::exchange(s.pending, 0);
		// One was asked for or freed since: another time
		if (sets != s.asked)
			return;
		// The first of them, whose flow nets are the others' too
		const KernelSet flows = sets & Bit(KernelSet::Tuned) ? KernelSet::Tuned : KernelSet::Fewer;

		static bool failedOnce = false;
		if (FailOnPurpose("check") && !std::exchange(failedOnce, true))
			SetHash(KernelSet::Fewer, 2, 1)[0]++;

		uint32_t tensors = 0;
		bool same = true;
		for (const KernelSet set : { KernelSet::Tuned, KernelSet::Fewer })
			for (uint32_t part = 0; part < Parts && (sets & Bit(set)); part++)
				// A flow net's first tensor is its input layer's, the same kernel's
				for (uint32_t i = part == 2 ? 0 : 1; i < Tensors[part] && (part == 2 || set == flows); i++)
				{
					const uint32_t* const present = SetHash(KernelSet::Present, part, i);
					const uint32_t* const other = SetHash(set, part, i);
					// Not all of it was recorded, or run: another time
					if (!present[2] || !other[2])
						return;
					tensors++;
					if (std::equal(present, present + 3, other))
						continue;
					same = false;
					const uint32_t layer = part == 2 ? i : i == 1 ? 0 : 1;
					const bool products = part == 2 && set == KernelSet::Fewer && ProductLayer(i);
					s.banned[products][part][layer] = true;
					SetNote(std::format("{}, {} layer {}: IT GIVES OTHER VALUES THAN THE PRESENT ONE", products ? "fewer products" : "tuned",
						PartNames[part], i));
					// The layers after it had other inputs
					break;
				}

		// Every ban takes a kernel out, so this ends
		s.compared = same ? s.compared + 1 : 0;
		s.layers = tensors;
		if (s.compared == Comparisons)
			Log::Info("Network port: kernel sets: ready, {} layers' outputs are the present kernels' to the bit in {} generated frames",
				tensors, Comparisons);
	}

	// For an evaluation about to be recorded on dot products, first: of a pair. Returns the set it runs with, choice's once that is
	// ready, and has it compare the sets where that is due
	KernelSet BeginSets(const NetworkPort::Choice& choice, bool first)
	{
		constexpr uint32_t Wait = 48;
		// Far more than a comparison takes that finds something: each time it can also find nothing in the hashes
		constexpr uint32_t MostTries = 100;
		auto& port = CurrentPort();
		auto& s = port.sets;
		s.checking = 0;
		if (choice.kernels != KernelSet::Present && !s.off)
		{
			const uint32_t bit = Bit(choice.kernels);
			if (!(s.asked & bit))
			{
				if (!NetworkPort::HasKernelSets(port.device, Path::DotProduct))
					return KernelSet::Present;
				// All are compared together, so the ones that ran wait for the new one
				s.asked |= bit;
				s.settled = s.compared = s.tries = 0;
				Log::Info("Network port: kernel sets: making the {}", choice.kernels == KernelSet::Fewer ? ProductsName : TunedName);
			}
			s.kept |= choice.trial ? 0 : bit;
		}
		if (!s.asked || s.off)
			return KernelSet::Present;

		s.waited++;
		if (s.pending && s.waited >= Wait && (!s.done || s.done()))
			CompareSets();
		const bool settled = s.settled == (1u << Parts) - 1;
		s.ready = settled && s.compared >= Comparisons;
		if (s.ready)
			return choice.kernels;
		// A part whose present kernels can't be created never gets to these. Both limits: the game can also have been paused
		if (settled)
			s.unsettled = 0;
		else if (!s.unsettled++)
			s.since = GetTickCount64();
		else if (s.unsettled > 2000 && GetTickCount64() - s.since > 90000)
		{
			GiveSetsUp("some of the network's kernels are missing");
			return KernelSet::Present;
		}
		if (!settled || s.pending || s.waited < Wait || !first)
			return KernelSet::Present;

		if (!s.hashes)
		{
			// D3D12OnVk's kernels write into mapped memory
			if (!(s.hashes = CreateBuffer(HashWords * 4, D3D12_HEAP_TYPE_READBACK)))
				return KernelSet::Present;
			if (FAILED(s.hashes->Map(0, nullptr, reinterpret_cast<void**>(&s.words))) || !s.words)
			{
				GiveSetsUp("they can't be compared");
				return KernelSet::Present;
			}
		}
		if (++s.tries > MostTries)
		{
			GiveSetsUp("the comparison doesn't come to an end");
			return KernelSet::Present;
		}
		std::fill_n(s.words, HashWords, 0);
		s.waited = 0;
		s.checking = s.asked;
		return KernelSet::Present;
	}

	// The seven 3x3 convs of a flow net (part) on wave matrices or dot products
	void RecordConvs(Recording& r, uint32_t index, Part& part, const FlowTensors& t, uint32_t count,
		ConvKind down, ConvKind conv, int sizeClass, const std::vector<uint32_t>* (&k)[Layers], const char* stage)
	{
		auto& port = CurrentPort();
		const auto run = [&](KernelSet set)
			{
				const Kernels with(set);
				for (uint32_t i = 1; i < count; i++)
				{
					const ConvKind kind = i == 1 ? down : conv;
					const Blob blob = ConvBlob(r.path, kind, sizeClass, Early(r));
					RecordConv(r.list, r.path, K(blob.data), Config(r.path, kind, sizeClass), t[i - 1], t[i],
						part.weights[i].Get(), part.params[i].Get(), (*k[i])[9], (*k[i])[10], r.captured[i].shader->clamp, stage, i);
					RanKernel(blob.data);
				}
				for (uint32_t i = 1; i < count && port.sets.checking; i++)
					HashTensor(r.list, index, i, t[i]);
			};
		if (const uint32_t sets = port.sets.checking)
		{
			// The flow nets are the same in both
			const uint32_t before = ran;
			run(sets & Bit(KernelSet::Tuned) ? KernelSet::Tuned : KernelSet::Fewer);
			ran = before;
		}
		run(r.kernels);
	}

	void SettleConvs(ID3D12Device* device, uint32_t index, ConvKind down, ConvKind conv, int sizeClass)
	{
		auto& port = CurrentPort();
		if (!port.sets.asked || port.sets.off)
			return;
		const auto& first = PortDotRdna2Convs[int(down)][sizeClass];
		const auto& others = PortDotRdna2Convs[int(conv)][sizeClass];
		SettlePart(device, index, sizeClass, { { { first.blob, first.size }, ~0u, "first conv" }, { { others.blob, others.size }, ~0u, "six convs" } });
	}

	// ---- The convs on CUDA kernels (Path::Cuda, NvCuda.h): shaders/PortCuda.cu's, with tensors and weights in layouts
	// of their own (shaders/PortCudaLayout.h). A part's other kernels stay the DXIL ones the dot product path has, so
	// a flow net's first tensor is converted for its convs and their outputs the head reads converted back, and the
	// U-Net's ends copy XeFG's textures (shaders/PortCudaCopy.hlsl) ----

	// Where a CUDA kernel reaches a buffer, for its arguments. A D3D12OnVk device's root descriptors take another
	// address, GetGPUVirtualAddress's
	uint64_t Address(const ComPtr<ID3D12Resource>& buffer) { return NvCuda::Address(buffer.Get()); }
	uint64_t Address(const Tensor& t) { return Address(t.buffer); }

	const CudaPick& Pick(CudaLayer layer, int sizeClass)
	{
		auto& port = CurrentPort();
		// By what the kernels the driver picked are built for: Ada's (sm_89) take Ampere's picks
		const CudaFamily family = port.cudaSm < 80 ? CudaFamily::Turing : port.cudaSm < 100 ? CudaFamily::Ampere
			: CudaFamily::Blackwell;
		for (const auto& pick : CudaPicks)
			if (pick.family == family && pick.layer == layer && pick.sizeClass == sizeClass)
				return pick;
		return CudaPicks[0];
	}

	// A tensor of the CUDA kernels: rows x padded pixels of channels bytes, the image at (1, 1), zeros around it
	bool EnsurePm(Tensor& t, uint32_t width, uint32_t height, uint32_t channels)
	{
		auto& port = CurrentPort();
		if (t.buffer && t.width == width && t.height == height && t.channels == channels)
			return true;
		Retire(t.buffer);
		t = { nullptr, width, height, channels, (width + 15) / 16 * 16 + 18, height + 4 };
		t.buffer = CreateBuffer(PortCuda::TensorBytes(t.padded, t.rows, channels));
		return t.buffer != nullptr;
	}

	// A launch of a created kernel, UAV barrier after it. NVAPI gets the list without the port looking on: what it
	// calls on it isn't XeFG's. D3D12OnVk records its launch with barriers of its own around it
	bool Launch(ID3D12GraphicsCommandList* list, const CudaSpec& spec, const PortCuda::Launch& launch)
	{
		auto& port = CurrentPort();
		auto& arguments = port.cudaArguments.emplace_back();
		std::copy_n(launch.args, launch.count, arguments.begin());
		if (port.cudaArguments.size() > 4096)
			port.cudaArguments.pop_front();

		Recording* const suspended = std::exchange(recording, nullptr);
		const bool ok = NvCuda::Launch(list, K(Key(spec)).cuda, launch.gridX, launch.gridY, { arguments.data(), launch.count });
		recording = suspended;
		UavBarrier(list);
		if (!ok && !port.failures->cuda.exchange(true))
		{
			Log::Error("Network port: the driver refused the launch of the CUDA kernel {}, the CUDA kernels stay off "
				"on this device", spec.name);
		}
		return ok;
	}

	// The CUDA kernels run on list's device and give the right answer (shaders/PortCuda.cu selftest: buffers reached
	// by their addresses, the matrix multiply's registers where the kernels expect them). Until that is known they
	// don't: the test is recorded into list once its kernels are there, its answer copied and read on later
	// recordings, when the GPU has run it
	bool CudaTested(ID3D12GraphicsCommandList* list)
	{
		std::scoped_lock guard(lock);
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		if (FAILED(list->GetDevice(IID_PPV_ARGS(&device))))
			return false;
		Prepare(device.Get());
		if (port.failures->cuda)
			return false;

		// Recordings between the steps: several go into one command list, which the GPU runs after the last of them
		constexpr uint32_t Between = 8, WaitFrames = 240;
		if (port.cudaTest == CudaTest::NotRun &&
			Ready(device.Get(), { C(CudaTestFill), C(CudaTestRun) }, "CUDA kernels") == Result::Done)
		{
			port.cudaTestData = CreateBuffer(4096);
			port.cudaTestOut = CreateBuffer(4096);
			port.cudaTestReadback = CreateBuffer(4096, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE);
			if (!port.cudaTestData || !port.cudaTestOut || !port.cudaTestReadback)
				return false;

			PortCuda::Launch fill{ 1, 1, 1 }, test{ 1, 1, 2 };
			fill.args[0] = test.args[0] = Address(port.cudaTestData);
			test.args[1] = Address(port.cudaTestOut);
			if (!test.args[0] || !test.args[1])
			{
				port.cudaTest = CudaTest::Failed;
				port.failures->cuda = true;
				Log::Error("Network port: the device gives no addresses of buffers for CUDA kernels, they stay off on it");
				return false;
			}

			const bool recorded = Launch(list, CudaTestFill, fill) && Launch(list, CudaTestRun, test);
			port.cudaTest = recorded ? CudaTest::Recorded : CudaTest::Failed;
			port.cudaTestFrames = 0;
		}
		else if (port.cudaTest == CudaTest::Recorded && ++port.cudaTestFrames >= Between)
		{
			list->CopyBufferRegion(port.cudaTestReadback.Get(), 0, port.cudaTestOut.Get(), 0, PortCuda::SelfTestWords * 4);
			port.cudaTest = CudaTest::Copied;
			port.cudaTestFrames = 0;
		}
		else if (port.cudaTest == CudaTest::Copied && ++port.cudaTestFrames >= Between)
		{
			const uint32_t* words = nullptr;
			const D3D12_RANGE range{ 0, PortCuda::SelfTestWords * 4 };
			if (FAILED(port.cudaTestReadback->Map(0, &range, reinterpret_cast<void**>(const_cast<uint32_t**>(&words)))))
				words = nullptr;

			if (words && words[128] >> 16 == 0xC0DA)
			{
				uint32_t sm = 0;
				const bool ok = PortCuda::SelfTestPasses(words, sm);
				port.cudaTest = ok ? CudaTest::Passed : CudaTest::Failed;
				port.cudaSm = sm;
				if (ok)
					Log::Info("Network port: the CUDA kernels (built for sm_{}) give the right answer", sm);
				else
					Log::Warn("Network port: the CUDA kernels (sm_{}) give another answer than expected ({:08X} {:08X} .. "
						"{:08X}), they stay off on this device", sm, words[0], words[1], words[127]);
			}
			else if (!words || port.cudaTestFrames > WaitFrames)
			{
				port.cudaTest = CudaTest::Failed;
				Log::Warn("Network port: the CUDA self-test never answered, they stay off on this device");
			}

			if (words)
			{
				const D3D12_RANGE none{};
				port.cudaTestReadback->Unmap(0, &none);
			}
		}

		if (port.cudaTest == CudaTest::Failed)
			port.failures->cuda = true;

		return port.cudaTest == CudaTest::Passed;
	}

	// A launch was refused, which turned the CUDA kernels off (Launch), or a buffer couldn't be created. The part at hand
	// runs XeFG's own shaders, whatever of it was recorded so far only wrote the port's own buffers
	Result CudaStopped() { return CurrentPort().failures->cuda ? Result::NotReady : Result::NoMemory; }

	// Whether the port's own repack of part, which the CUDA kernels' repack reads the output of, ran long enough ago
	// for the GPU to have surely run it: the two are recorded several recordings apart, so that weights made once
	// don't hang on how a Dispatch and a launch are ordered within one command list
	bool CudaRepackDue(Part& part)
	{
		constexpr uint32_t Recordings = 8;
		return part.cudaRepacked || part.cudaWaited++ >= Recordings;
	}

	// A conv's weights and params for the CUDA kernels, from the port's own (RepackCoarse, RepackRefine, RepackUNet).
	// ordered: its input tensor is one a CUDA kernel wrote; split: the params are the U-Net's
	struct CudaLayerShape
	{
		uint32_t i, cin, cout;
		bool ordered, split;
	};

	bool RepackCuda(ID3D12GraphicsCommandList* list, Part& part, std::span<const CudaLayerShape> layers)
	{
		auto& port = CurrentPort();
		UavBarrier(list);
		for (const auto& l : layers)
		{
			// The ones it had may still be in flight
			Retire(part.cudaWeights[l.i]);
			Retire(part.cudaParams[l.i]);
			part.cudaWeights[l.i] = CreateBuffer(PortCuda::WeightBytes(l.cin, l.cout, port.cudaSm));
			part.cudaParams[l.i] = CreateBuffer(l.cout * 8);
			if (!part.cudaWeights[l.i] || !part.cudaParams[l.i])
				return false;
			if (!Launch(list, CudaRepackW, PortCuda::RepackWeights(l.cin, l.cout, l.ordered, port.cudaSm,
					Address(part.weights[l.i]), Address(part.cudaWeights[l.i]), CudaRepackW.warps)) ||
				!Launch(list, CudaRepackP, PortCuda::RepackParams(l.cout, l.split, Address(part.params[l.i]),
					Address(part.cudaParams[l.i]), CudaRepackP.warps)))
				return false;
		}
		part.cudaRepacked = true;
		return true;
	}

	// A flow net's seven convs (its layers 1 to 7, the first of them strided, cin -> cout channels, then cout -> cout)
	// on CUDA kernels: tensors[0] -> pm[0] -> the convs through pm[1 .. 7] -> tensors[1] and tensors[7], which the
	// head reads. k, c: XeFG's constants and captured dispatches of the layers
	bool EnsureFlowPm(Part& part, uint32_t cin, uint32_t cout)
	{
		const auto& t = part.tensors;
		if (!EnsurePm(part.pm[0], t[0].width, t[0].height, cin))
			return false;
		for (uint32_t i = 1; i < 8; i++)
			if (!EnsurePm(part.pm[i], t[1].width, t[1].height, cout))
				return false;
		return true;
	}

	bool RepackCudaFlow(ID3D12GraphicsCommandList* list, Part& part, uint32_t cin, uint32_t cout)
	{
		CudaLayerShape layers[7];
		for (uint32_t i = 1; i < 8; i++)
			layers[i - 1] = { i, i == 1 ? cin : cout, cout, i != 1, false };
		return RepackCuda(list, part, layers);
	}

	// False: a launch was refused
	bool RecordCudaFlow(ID3D12GraphicsCommandList* list, Part& part, const CudaPick& down, const CudaPick& same, uint32_t cin,
		const std::vector<uint32_t>* const k[Layers], const std::vector<Capture>& c)
	{
		const auto& t = part.tensors;
		const auto& pm = part.pm;
		const uint32_t w = t[1].width, h = t[1].height, cout = t[1].channels;
		if (!Launch(list, CudaToPm, PortCuda::Convert(false, t[0].width, t[0].height, cin, t[0].padded, t[0].rows, pm[0].padded,
			Address(t[0]), Address(pm[0]), CudaToPm.warps)))
			return false;
		for (uint32_t i = 1; i < 8; i++)
		{
			const CudaPick& pick = i == 1 ? down : same;
			if (!Launch(list, pick.spec, PortCuda::Conv(*pick.variant, w, h, pm[i - 1].padded, pm[i].padded, Address(pm[i - 1]),
				Address(part.cudaWeights[i]), Address(part.cudaParams[i]), Address(pm[i]),
				pick.spec.warps, pick.pl, { (*k[i])[9], (*k[i])[10], int32_t(c[i].shader->clamp), 0 })))
				return false;
		}
		for (const uint32_t i : { 1u, 7u })
			if (!Launch(list, CudaFromPm, PortCuda::Convert(true, w, h, cout, t[i].padded, t[i].rows, pm[i].padded, Address(pm[i]),
				Address(t[i]), CudaFromPm.warps)))
				return false;
		return true;
	}

	// XeFG's weights of the coarse net -> the port's layouts, on the GPU, once, in the game's list ahead of the chain
	Result RepackCoarse(ID3D12GraphicsCommandList* list, const std::vector<Capture>& c)
	{
		auto& part = CurrentPort().coarse;
		for (uint32_t i = 0; i < Layers; i++)
		{
			const auto& l = c[i];
			const auto w = Descriptor(l, Srv, i == 8 ? 2 : 1);
			const auto bias = Descriptor(l, Srv, i == 8 ? 3 : 2);
			const auto neg = Descriptor(l, Srv, 3);
			if (!w.ptr || !bias.ptr || (i < 8 && !neg.ptr))
				return Result::Mismatch;

			const uint32_t cout = i == 0 ? 128 : i == 8 ? 20 : 224, chunks = i == 1 ? 7 : 14;
			// The 3x3 convs' tiles: 9 taps of 16 bytes per chunk and output channel
			const uint64_t weightBytes = i == 0 ? 128 * 9 * 4 : i == 8 ? 20 * 56 * 4 : uint64_t(cout) * chunks * 9 * 16;
			if (!CreateLayer(part, i, weightBytes, i == 8 ? 20 * 4 : cout * 8))
				return Result::NoMemory;

			const uint32_t dwords = uint32_t(weightBytes / 4);
			if (i == 0)
				Repack(list, K(PortRepack6468), part.weights[i].Get(), dwords, cout, 0, 0, w);
			else if (i == 8)
				Repack(list, K(PortRepackHead), part.weights[i].Get(), dwords, cout, 0, 0, w);
			else
				Repack(list, K(PortRepackConv), part.weights[i].Get(), dwords, cout, chunks, 8, w);

			if (i == 8)
				Repack(list, K(PortRepackHeadBias), part.params[i].Get(), 20, 20, 0, 0, bias);
			else
				Repack(list, K(PortRepackParams), part.params[i].Get(), cout, cout, 0, 0, bias, neg);
		}
		ToRead(list, part);
		return Result::Done;
	}

	// The captured coarse net, the port's way. Mismatch: nothing recorded
	Result RecordCoarse(Recording& r)
	{
		auto& port = CurrentPort();
		// Before any descriptor offset: it sets the descriptor size
		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))))
			return Result::Mismatch;
		Prepare(device.Get());

		const auto& c = r.captured;
		const std::vector<uint32_t>* k[Layers];
		const auto features = Descriptor(c[0], Srv, 0);
		const auto flow = Descriptor(c[8], Uav, 0);
		if (!AllConstants(c, k, { 12, 11, 11, 11, 11, 11, 11, 11, 9 }) || !features.ptr || !flow.ptr)
			return Result::Mismatch;

		const auto& k0 = *k[0];
		const uint32_t w0 = k0[4], h0 = k0[5], w1 = (*k[1])[4], h1 = (*k[1])[5];
#ifdef XEFG_NATIVE_ACO
		const NativeAco::ScopedGridRoute gridRoute(NativeAco::Stage::Coarse,w1,h1);
#endif
		const int sizeClass = CoarseSizeClass(w1);
		const bool early = Early(r);
		const bool cuda = r.path == Path::Cuda;
		const CudaPick* const pickDown = cuda ? &Pick(CudaLayer::CoarseDown, sizeClass) : nullptr;
		const CudaPick* const pickConv = cuda ? &Pick(CudaLayer::CoarseConv, sizeClass) : nullptr;
		const Blob convDown = cuda ? C(pickDown->spec) : ConvBlob(r.path, ConvKind::Stride2In112, sizeClass, early);
		const Blob conv = cuda ? C(pickConv->spec) : ConvBlob(r.path, ConvKind::In224, sizeClass, early);
		std::vector<Blob> wanted = { B(PortCoarseIn), B(PortCoarseHead), B(PortRepack6468), B(PortRepackConv),
			B(PortRepackParams), B(PortRepackHead), B(PortRepackHeadBias), convDown, conv };
		if (cuda)
			wanted.insert(wanted.end(), { C(CudaToPm), C(CudaFromPm), C(CudaRepackW), C(CudaRepackP) });
		if (const Result ready = Ready(device.Get(), wanted, PartNames[0]); ready != Result::Done)
			return ready;
		if (!EnsureMagic())
			return Result::NoMemory;

		auto& part = port.coarse;
		FlowTensors t{part.tensors};
		UINT inputPitch=0, hiddenPitch=0;
#ifdef XEFG_NATIVE_ACO
		const bool measuredShape=(w1==40 && h1==23) || (w1==60 && h1==34);
		t.reuse=((measuredShape || NativeAco::V2AnyRes()) && NativeAco::UsesSelectedKernels(NativeAco::current)) ||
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
			return Result::NoMemory;
		for (uint32_t i = 1; i < (t.reuse ? 4u : 8u); i++)
			if (!EnsureTensor(t[i], w1, h1, 224, 2, TensorOrder::Planar, hiddenPitch))
				return Result::NoMemory;
		// The stride 2 conv reads 112 of the first tensor's 128 channels
		if (cuda && (port.failures->cuda || !EnsureFlowPm(part, 112, 224)))
			return CudaStopped();

		auto list = r.list;
		if (!part.repacked)
			if (const Result repacked = RepackCoarse(list, c); repacked != Result::Done)
				return repacked;
		if (cuda && !CudaRepackDue(part))
			return Result::NotReady;
		if (cuda && !part.cudaRepacked && !RepackCudaFlow(list, part, 112, 224))
			return CudaStopped();

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): coarse flow net {}x{} -> {}x{} -> {}x{} on the port's kernels",
				PathName(r.path), k0[2], k0[3], w0, h0, w1, h1);
		}

		SettleConvs(device.Get(), 0, ConvKind::Stride2In112, ConvKind::In224, sizeClass);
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

		// 11764 and 12068 x6: 3x3 convs on wave matrices, dot products or CUDA kernels
		if (cuda && !RecordCudaFlow(list, part, *pickDown, *pickConv, 112, k, c))
			return CudaStopped();
		if (!cuda)
			RecordConvs(r, 0, part, t, 8, ConvKind::Stride2In112, ConvKind::In224, sizeClass, k, "coarse");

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
	Result RepackRefine(ID3D12GraphicsCommandList* list, const std::vector<Capture>& c)
	{
		auto& part = CurrentPort().refine;
		for (uint32_t i = 0; i < 8; i++)
		{
			const auto w = Descriptor(c[i], Srv, 1), bias = Descriptor(c[i], Srv, 2), neg = Descriptor(c[i], Srv, 3);
			if (!w.ptr || !bias.ptr || !neg.ptr)
				return Result::Mismatch;

			const uint32_t cout = i == 0 ? 32 : 64, chunks = i == 1 ? 2 : 4;
			const uint64_t weightBytes = i == 0 ? cout * 10 * 8 : uint64_t(cout) * chunks * 9 * 16;
			if (!CreateLayer(part, i, weightBytes, cout * 8))
				return Result::NoMemory;

			if (i == 0)
				Repack(list, K(PortRepack16432), part.weights[i].Get(), uint32_t(weightBytes / 4), cout, 0, 0, w);
			else
				Repack(list, K(PortRepackConv), part.weights[i].Get(), uint32_t(weightBytes / 4), cout, chunks, 16, w);
			Repack(list, K(PortRepackParams), part.params[i].Get(), cout, cout, 0, 0, bias, neg);
		}
		ToRead(list, part);
		return Result::Done;
	}

	// The captured refinement net, the port's way. Mismatch: nothing recorded
	Result RecordRefine(Recording& r)
	{
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))))
			return Result::Mismatch;
		Prepare(device.Get());

		const auto& c = r.captured;
		const std::vector<uint32_t>* k[Layers];
		const auto flow = Descriptor(c[0], Srv, 0), features = Descriptor(c[0], Srv, 4);
		const auto headWeights = Descriptor(c[8], Srv, 2), headBias = Descriptor(c[8], Srv, 3);
		const auto out = Descriptor(c[8], Uav, 0);
		if (!AllConstants(c, k, { 12, 11, 11, 11, 11, 11, 11, 11, 9 }) || !flow.ptr || !features.ptr ||
			!headWeights.ptr || !headBias.ptr || !out.ptr)
			return Result::Mismatch;

		const auto& k0 = *k[0];
		const uint32_t w0 = k0[4], h0 = k0[5], w1 = (*k[1])[4], h1 = (*k[1])[5];
		for (uint32_t i = 2; i < 8; i++)
			if ((*k[i])[4] != w1 || (*k[i])[5] != h1)
				return Result::Mismatch;

#ifdef XEFG_NATIVE_ACO
		const NativeAco::ScopedGridRoute gridRoute(NativeAco::Stage::Refine,w1,h1);
#endif
		const int sizeClass = RefineSizeClass(w1);
		const bool early = Early(r);
		// The CUDA path's input layer is the dot product one
		const bool cuda = r.path == Path::Cuda, dotIn = r.path == Path::DotProduct || cuda;
		const Blob in = r.path == Path::CooperativeMatrix ? CoopRefineIn() : dotIn ? B(PortRefineInDot) : RefineInBlob();
		const CudaPick* const pickDown = cuda ? &Pick(CudaLayer::RefineDown, sizeClass) : nullptr;
		const CudaPick* const pickConv = cuda ? &Pick(CudaLayer::RefineConv, sizeClass) : nullptr;
		const Blob convDown = cuda ? C(pickDown->spec) : ConvBlob(r.path, ConvKind::Stride2In32, sizeClass, early);
		const Blob conv = cuda ? C(pickConv->spec) : ConvBlob(r.path, ConvKind::In64, sizeClass, early);
		std::vector<Blob> wanted = { B(PortRefineHead), B(PortRepack16432), B(PortRepackConv),
			B(PortRepackParams), in, convDown, conv };
		if (cuda)
			wanted.insert(wanted.end(), { C(CudaToPm), C(CudaFromPm), C(CudaRepackW), C(CudaRepackP) });
		if (const Result ready = Ready(device.Get(), wanted, PartNames[1]); ready != Result::Done)
			return ready;
		if (!EnsureMagic())
			return Result::NoMemory;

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
		t.reuse=(((measuredShape || NativeAco::V2AnyRes()) && NativeAco::UsesSelectedKernels(NativeAco::current)) ||
			(measuredShape && NativeAco::ReducedSet() && NativeAco::current==NativeAco::Mode::RowHalf)) ||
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
			return Result::NoMemory;
		for (uint32_t i = 1; i < (t.reuse ? 4u : fuse && !writeIntermediate ? 7u : 8u); i++)
			if (!EnsureTensor(t[i], w1, h1, 64, 2, order))
				return Result::NoMemory;
		if (cuda && (port.failures->cuda || !EnsureFlowPm(part, 32, 64)))
			return CudaStopped();

		auto list = r.list;
		if (!part.repacked)
			if (const Result repacked = RepackRefine(list, c); repacked != Result::Done)
				return repacked;
		if (cuda && !CudaRepackDue(part))
			return Result::NotReady;
		if (cuda && !part.cudaRepacked && !RepackCudaFlow(list, part, 32, 64))
			return CudaStopped();

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): refinement flow net {}x{} -> {}x{} on the port's kernels",
				PathName(r.path), w0, h0, w1, h1);
		}

		SettleConvs(device.Get(), 1, ConvKind::Stride2In32, ConvKind::In64, sizeClass);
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
		if (order != TensorOrder::Planar && !inputPipe.Active()) return Result::Refused;
		if (!EdgePass(list,inputPipe,c0,{part.weights[0].Get(),part.params[0].Get(),t[0].buffer.Get()},{{0,1,flow},{0,2,features}},
			"refine",0,order == TensorOrder::ChannelRow ? 820 : order == TensorOrder::ChannelTile ? 830 : 543,(w0+7)/8,(h0+3)/4,1))
#endif
		{
			const bool native0 = BindPass(list, K(in.data), c0, {{3,false,part.weights[0].Get()},
				{4,false,part.params[0].Get()},{5,true,t[0].buffer.Get()}}, {{1,1,flow},{2,2,features}},
				r.path == Path::AmdIntrinsics ? 6 : 0);
			if (native0) { PROBE_COUNT_BEGIN(list, 200); }
			PROBE_BEGIN(list, "refine", 0);
			if (dotIn)
				dispatch(list, (w0 * h0 + 63) / 64, 32 / 16, 1);
			else
				dispatch(list, (c0[13] * h0 + 3) / 4, 1, 1);
			if (native0) { PROBE_COUNT_END(list); }
			PROBE_END(list);
		}
		PROBE_TENSOR(list, "refine", t[0]);
		UavBarrier(list);

		// 20336 and 20832 x6
		if (cuda && !RecordCudaFlow(list, part, *pickDown, *pickConv, 32, k, c))
			return CudaStopped();
		if (!cuda)
			RecordConvs(r, 1, part, t, fuse ? 7u : 8u, ConvKind::Stride2In32, ConvKind::In64, sizeClass, k, "refine");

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
		if (order != TensorOrder::Planar && !pipeline.Active()) return Result::Refused;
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
	Result RepackUNet(ID3D12GraphicsCommandList* list, const std::vector<Capture>& c)
	{
		auto& part = CurrentPort().unet;
		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto w = Descriptor(c[i], Srv, 1), scale = Descriptor(c[i], Srv, 2), bias = Descriptor(c[i], Srv, 3);
			if (!w.ptr || !scale.ptr || !bias.ptr)
				return Result::Mismatch;

			const auto& d = UNetDefs[i];
			const uint32_t dwords = d.cout * d.cin * 9 / 4;
			if (!CreateLayer(part, i, uint64_t(dwords) * 4, d.cout * 8))
				return Result::NoMemory;

			Repack(list, K(PortRepackUNet), part.weights[i].Get(), dwords, d.cout, d.cin, 0, w);
			Repack(list, K(PortRepackUNetParams), part.params[i].Get(), 2 * d.cout, d.cout, 0, 0, scale, bias);
		}
		ToRead(list, part);
		return Result::Done;
	}

	// For the worker: Fewer's kernels from XeFG's weights and scales as PrepareProducts copied them
	ProductKernels MakeProducts(std::vector<int8_t> weights)
	{
		// A sum that three weights can't make, in layer 1
		if (FailOnPurpose("weights"))
		{
			const size_t at = PortUNetProducts[0].cin * PortUNetProducts[0].cout * 9 + PortUNetProducts[0].cout * 8;
			weights[at] = weights[at + 512] = 127, weights[at + 256] = -128;
		}

		ProductKernels made;
		const int8_t* data = weights.data();
		for (size_t n = 0; n < std::size(PortUNetProducts); n++)
		{
			const auto& l = PortUNetProducts[n];
			auto& layer = made.layers[n];
			const auto lists = Products::MakeLists(data, l.cin, l.cout, l.layer == 0);
			data += l.cin * l.cout * 9;
			std::vector<float> scales(l.cout * 2); // then the biases
			std::memcpy(scales.data(), data, scales.size() * 4);
			data += scales.size() * 4;

			const size_t slices = l.cout / 16, count = lists.products.size() / slices;
			for (uint32_t slice = 0; slice < slices && count; slice++)
			{
				auto code = Products::Fill(l.code, slice, std::span(lists.products).subspan(slice * count, count));
				if (code.empty())
				{
					layer.code.clear();
					break;
				}
				layer.code.push_back(std::move(code));
			}
			if (layer.code.empty())
				continue;

			// The shader's sums are twice the conv's
			layer.params = made.params.size() * 4;
			for (uint32_t i = 0; i < l.cout; i++)
				for (const float value : { scales[i] * 0.5f, scales[l.cout + i] })
					made.params.push_back(std::bit_cast<uint32_t>(value));
			for (const int32_t value : lists.start)
				made.params.push_back(uint32_t(value));
		}
		return made;
	}

	// Gets Fewer's layers ready to run. They have XeFG's weights in their code, which only the GPU has: copied once, read some
	// evaluations later. False: not there yet
	bool PrepareProducts(ID3D12GraphicsCommandList* list, ID3D12Device* device)
	{
		constexpr uint32_t WaitEvaluations = 30, MostEvaluations = 600;
		auto& port = CurrentPort();
		auto& p = port.sets.products;
		const auto& part = port.unet;
		if (p.off || p.ready)
			return true;

		const bool kept = port.sets.kept & Bit(KernelSet::Fewer);
		const auto off = [&p](const char* what)
			{
				p.off = true;
				SetNote(std::format("fewer products, all layers: {}", what));
				return true;
			};

		size_t bytes = 0;
		for (const auto& l : PortUNetProducts)
			bytes += l.cin * l.cout * 9 + l.cout * 8;

		if (!p.weights && !p.making)
		{
			if (!(p.weights = CreateBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE)))
				return false;
			UavBarrier(list);
			uint64_t at = 0;
			for (const auto& l : PortUNetProducts)
				for (const auto& [from, size] : { std::pair{ part.weights[l.layer].Get(), l.cin * l.cout * 9 },
					std::pair{ part.params[l.layer].Get(), l.cout * 8 } })
				{
					list->CopyBufferRegion(p.weights.Get(), at, from, 0, size);
					at += size;
				}
			p.copied = DeferredDestroy::currentDone;
			return false;
		}

		if (!p.making)
		{
			if (++p.waited > MostEvaluations)
				return off("their weights never came");
			if (p.waited % WaitEvaluations || (p.copied && !p.copied()))
				return false;
			const int8_t* data = nullptr;
			if (FAILED(p.weights->Map(0, nullptr, reinterpret_cast<void**>(const_cast<int8_t**>(&data)))) || !data)
				return off("their weights can't be read");
			// Still zero: the list with the copy never ran, or not yet
			const auto& first = PortUNetProducts[0];
			if (std::all_of(data, data + first.cin * first.cout * 9, [](int8_t w) { return !w; }))
				return false;

			Job job{ generation, device, { reinterpret_cast<const uint8_t*>(PortUNetProducts), 0 }, ProductsName, kept ? 0 : trials.load(), {}, {}, &port };
			job.make = [weights = std::vector(data, data + bytes), of = job.generation, trial = job.trial, targetPort = &port]
				{
					auto made = std::make_shared<const ProductKernels>(MakeProducts(weights));
					std::scoped_lock guard(lock);
					if (of == generation && (!trial || trial == trials))
						targetPort->sets.products.kernels = std::move(made);
				};
			std::vector<Job> jobs;
			jobs.push_back(std::move(job));
			p.making = Enqueue(std::move(jobs));
			return false;
		}

		if (!p.kernels)
			return false;
		Retire(p.weights);
		if (p.kernels->params.empty())
			return off("the weights don't fit in any");

		bool there = true;
		for (size_t n = 0; n < std::size(PortUNetProducts); n++)
		{
			const auto& l = PortUNetProducts[n];
			if (p.kernels->layers[n].code.empty())
				SetNote(std::format("fewer products, {} layer {}: the weights don't fit", PartNames[2], l.layer));
			for (const auto& code : p.kernels->layers[n].code)
			{
				const Made made = MakeKernel(device, { reinterpret_cast<const uint8_t*>(code.data()), code.size() * 4, nullptr,
					l.rootSignature }, ProductsName, kept, p.kernels);
				if (made == Made::No)
				{
					port.sets.banned[1][2][l.layer] = true;
					SetNote(std::format("fewer products, {} layer {}: a kernel couldn't be created", PartNames[2], l.layer));
				}
				there &= made != Made::NotYet;
			}
		}
		if (!there)
			return false;

		const auto& params = p.kernels->params;
		void* mapped = nullptr;
		if (!p.upload)
			p.upload = CreateBuffer(params.size() * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
		if (!p.params)
			p.params = CreateBuffer(params.size() * 4);
		if (!p.upload || !p.params || FAILED(p.upload->Map(0, nullptr, &mapped)))
			return false;
		std::memcpy(mapped, params.data(), params.size() * 4);
		p.upload->Unmap(0, nullptr);
		list->CopyBufferRegion(p.params.Get(), 0, p.upload.Get(), 0, params.size() * 4);
		UavBarrier(list);
		Retire(p.upload);
		p.ready = true;
		return true;
	}

	// The U-Net's kernels of the sets, of a size class
	void SettleUNet(ID3D12GraphicsCommandList* list, ID3D12Device* device, int sizeClass)
	{
		auto& s = CurrentPort().sets;
		if (!s.asked || s.off)
			return;
		const bool fewer = s.asked & Bit(KernelSet::Fewer);
		const bool products = !fewer || PrepareProducts(list, device);
		std::vector<SetKernel> kernels;
		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			// Fewer has the present kernel where one of its own is missing
			const bool own = std::ranges::find(PortUNetProducts, i, &PortUNetProduct::layer) != std::end(PortUNetProducts);
			const uint32_t sets = own ? Bit(KernelSet::Tuned) : ~0u;
			const auto& tuned = PortUNetDotRdna2Layers[sizeClass][i];
			kernels.push_back({ { tuned.blob, tuned.size }, sets, "layer", int(i) });
			if (UNetDefs[i].kind == UNetKind::Up && !tuned.fused)
				kernels.push_back({ UNetDefs[i].skip < 0 ? B(PortUNetUpTexPacked) : B(PortUNetUpPacked), sets, "upsample of layer", int(i) });
		}
		SettlePart(device, 2, sizeClass, kernels, !products);
	}

	// The captured U-Net on CUDA kernels (Path::Cuda): XeFG's input texture -> pm[UNetLayers], channels in order with
	// 0x80808080 added to every dword as XeFG's first layer reads them -> the twelve convs through pm[0 .. 11], an up
	// layer's input (pmUps) from the layer before it and its skip, which for the last one is the input's copy ->
	// XeFG's output texture
	Result RecordCudaUNet(Recording& r, ID3D12Device* device, const std::vector<Capture>& c, D3D12_GPU_DESCRIPTOR_HANDLE input,
		D3D12_GPU_DESCRIPTOR_HANDLE output, uint32_t W, uint32_t H, const uint32_t (&widths)[UNetLayers],
		const uint32_t (&heights)[UNetLayers], int sizeClass)
	{
		auto& port = CurrentPort();
		const CudaPick* picks[UNetLayers];
		std::vector<Blob> wanted = { B(PortRepackUNet), B(PortRepackUNetParams), B(PortCudaIn), B(PortCudaOut), C(CudaUp),
			C(CudaRepackW), C(CudaRepackP) };
		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			picks[i] = &Pick(CudaLayer(uint32_t(CudaLayer::UNet0) + i), sizeClass);
			wanted.push_back(C(picks[i]->spec));
		}
		if (port.failures->cuda)
			return Result::NotReady;
		if (const Result ready = Ready(device, wanted, PartNames[2]); ready != Result::Done)
			return ready;

		auto& part = port.unet;
		auto& pm = part.pm;
		Tensor& copy = pm[UNetLayers];
		bool tensors = EnsurePm(copy, W, H, 16);
		for (uint32_t i = 0; i < UNetLayers && tensors; i++)
		{
			const auto& d = UNetDefs[i];
			tensors = EnsurePm(pm[i], widths[i], heights[i], d.cout) &&
				(d.kind != UNetKind::Up || EnsurePm(part.pmUps[i], widths[i], heights[i], d.cin));
		}
		if (!tensors)
			return CudaStopped();

		auto list = r.list;
		if (!part.repacked)
			if (const Result repacked = RepackUNet(list, c); repacked != Result::Done)
				return repacked;
		if (!CudaRepackDue(part))
			return Result::NotReady;
		if (!part.cudaRepacked)
		{
			CudaLayerShape layers[UNetLayers];
			for (uint32_t i = 0; i < UNetLayers; i++)
				layers[i] = { i, UNetDefs[i].cin, UNetDefs[i].cout, i != 0, true };
			if (!RepackCuda(list, part, layers))
				return CudaStopped();
		}

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): fusion U-Net {}x{} on the port's kernels", PathName(r.path), W, H);
		}

		UavBarrier(list);

		// The texture and the texels around it that the first conv's positions reach
		Use(list, K(PortCudaIn));
		const uint32_t ki[4] = { W, H, copy.padded, 0 };
		setConstants(list, 0, 4, ki, 0);
		setTable(list, 1, input);
		setUav(list, 2, copy.buffer->GetGPUVirtualAddress());
		dispatch(list, (W + 3 + 7) / 8, (H + 4 + 7) / 8, 1);
		UavBarrier(list);

		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto& d = UNetDefs[i];
			const Tensor* in = i ? &pm[i - 1] : &copy;
			if (d.kind == UNetKind::Up)
			{
				// The last one's skip is XeFG's input, as its copy holds it (mode 1)
				const Tensor& skip = d.skip < 0 ? copy : pm[d.skip];
				const Tensor& up = part.pmUps[i];
				if (!Launch(list, CudaUp, PortCuda::Up(up.width, up.height, d.cin, d.skip < 0 ? 1 : 0, in->padded, skip.padded,
					up.padded, Address(*in), Address(skip), Address(up), CudaUp.warps)))
					return CudaStopped();
				in = &up;
			}

			// The layers before an up layer keep their sign (XeFG's 56280, 35316, 28764), the others are clamped at 0
			const int32_t lo = i == 6 || i == 8 || i == 10 ? -128 : 0;
			const CudaPick& pick = *picks[i];
			if (!Launch(list, pick.spec, PortCuda::Conv(*pick.variant, widths[i], heights[i], in->padded, pm[i].padded,
				Address(*in), Address(part.cudaWeights[i]), Address(part.cudaParams[i]), Address(pm[i]), pick.spec.warps,
				pick.pl, { 0, 0, 0, lo })))
				return CudaStopped();
		}

		const Tensor& last = pm[UNetLayers - 1];
		Use(list, K(PortCudaOut));
		const uint32_t ko[4] = { W, H, last.padded, 0 };
		setConstants(list, 0, 4, ko, 0);
		setUav(list, 1, last.buffer->GetGPUVirtualAddress());
		setTable(list, 2, output);
		dispatch(list, (W + 7) / 8, (H + 7) / 8, 1);
		UavBarrier(list);
		return Result::Done;
	}

	// The captured U-Net, the port's way: XeFG's input texture (R81, half resolution, 16 channels) -> its output
	// texture, the 11 textures between them (read by nothing else) stay unwritten. Mismatch: nothing recorded
	Result RecordUNet(Recording& r)
	{
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))))
			return Result::Mismatch;
		Prepare(device.Get());

		const auto& c = r.captured;
		const auto input = Descriptor(c[0], Srv, 0), output = Descriptor(c[11], Uav, 0);
		const std::vector<uint32_t>* k[UNetLayers];
		for (uint32_t i = 0; i < UNetLayers; i++)
			if (k[i] = Constants(c[i]); !k[i] || k[i]->size() < 2)
				return Result::Mismatch;
		if (!input.ptr || !output.ptr)
			return Result::Mismatch;

		// Sizes from the input's: pooling halves (rounding up), up layers take their skip's; XeFG's constants hold each
		// layer's input size for the pooling ones and the output size for the others
		const uint32_t W = (*k[0])[0], H = (*k[0])[1];
#ifdef XEFG_NATIVE_ACO
		const NativeAco::ScopedGridRoute gridRoute(NativeAco::Stage::UNet,W,H);
#endif
		const int sizeClass = UNetSizeClass(W, H);
		const bool dot = r.path == Path::DotProduct;
		const bool early = Early(r);
		const auto& variants = UNetVariants(r.path, early)[sizeClass];
		const auto& dots = (port.dxilDots ? PortUNetDotDxilLayers : PortUNetDotLayers)[port.dotTable][sizeClass];
		// A layer's kernel, and whether it computes the up layer's input itself
		const auto dotsOf = [&](uint32_t i) -> const PortUNetDotVariant&
			{
				const auto& tuned = PortUNetDotRdna2Layers[sizeClass][i];
				return Tuned(2, i, tuned.blob) ? tuned : dots[i];
			};
		const auto blobOf = [&](uint32_t i)
			{ return dot ? Blob{ dotsOf(i).blob, dotsOf(i).size } : Blob{ variants[i].blob, variants[i].size }; };
		const auto fused = [&](uint32_t i) { return dot ? dotsOf(i).fused : variants[i].fused; };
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
				return Result::Mismatch;
			if (d.kind == UNetKind::Pool)
				w = (w + 1) / 2, h = (h + 1) / 2;
			else if (d.kind == UNetKind::Up)
				w = d.skip < 0 ? W : widths[d.skip], h = d.skip < 0 ? H : heights[d.skip];
			if (d.kind != UNetKind::Pool && ((*k[i])[0] != w || (*k[i])[1] != h))
				return Result::Mismatch;
			widths[i] = w, heights[i] = h;
		}

		if (r.path == Path::Cuda)
			return RecordCudaUNet(r, device.Get(), c, input, output, W, H, widths, heights, sizeClass);

		// The SPIR-V paths' up pass is PortUNetUp.comp
		const bool vulkan = r.path == Path::CooperativeMatrix || (dot && !port.dxilDots);
		if (port.rdna4 < 0)
			port.rdna4 = IsRdna4(device.Get());
		const bool quads = !r.strict && QuadUps(port.rdna4 != 0);
		const Blob upKernel = vulkan ? quads ? B(PortUNetUpQuadCoop) : B(PortUNetUpCoop)
			: quads ? B(PortUNetUpQuad) : B(PortUNetUp);
		const Blob upTexKernel = vulkan ? quads ? B(PortUNetUpTexQuadCoop) : B(PortUNetUpTexCoop)
			: quads ? B(PortUNetUpTexQuad) : B(PortUNetUpTex);
		std::vector<Blob> wanted = { B(PortRepackUNet), B(PortRepackUNetParams), upKernel, upTexKernel };
		for (uint32_t i = 0; i < UNetLayers; i++)
			wanted.push_back(blobOf(i));
		if (const Result ready = Ready(device.Get(), wanted, PartNames[2]); ready != Result::Done)
			return ready;
		if (!EnsureMagic())
			return Result::NoMemory;

		// Longer than a test takes to come back to a set that needs them
		constexpr uint32_t IdleEvaluations = 2000;
		for (uint32_t i = 0; i < UNetLayers; i++)
		{
			const auto& d = UNetDefs[i];
			if (d.kind == UNetKind::Up)
			{
				// The set's conv may make its input itself, the present one can be recorded for the comparison
				const Kernels with(r.kernels);
				bool needUp = !fused(i) && (port.sets.checking || recorded != KernelSet::Fewer || !ProductLayer(i));
#ifdef XEFG_NATIVE_ACO
				if (i==5 && r.path==Path::AmdIntrinsics && K(variants[i].blob).splitUp.Active()) needUp=true;
#endif
#ifdef XEFG_LAYER_PROBE
				needUp=needUp || TensorAudit::EdgesEnabled();
#endif
				part.idle[i] = !needUp ? part.idle[i] + 1 : 0;
				if (part.idle[i] > IdleEvaluations)
					Retire(part.ups[i].buffer);
				if (needUp && !EnsureTensor(part.ups[i], widths[i], heights[i], d.cin, 4))
					return Result::NoMemory;
			}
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
				return Result::NoMemory;
		}

		auto list = r.list;
		if (!part.repacked)
			if (const Result repacked = RepackUNet(list, c); repacked != Result::Done)
				return repacked;

		if (!part.logged)
		{
			part.logged = true;
			Log::Info("Network port ({}): fusion U-Net {}x{} on the port's kernels",
				PathName(r.path), W, H);
		}

		SettleUNet(list, device.Get(), sizeClass);
		UavBarrier(list);

		const auto run = [&](KernelSet set)
			{
				const Kernels with(set);
				for (uint32_t i = 0; i < UNetLayers; i++)
				{
					const auto& d = UNetDefs[i];
					const auto& v = variants[i];
					const auto* fewer = recorded == KernelSet::Fewer ? ProductLayer(i) : nullptr; // makes an up layer's input itself
					const bool ownUp = d.kind == UNetKind::Up && (fused(i) || fewer);
					const Tensor* in = i > 0 ? layers[i - 1] : nullptr;
					const Tensor* skip = d.kind == UNetKind::Up && d.skip >= 0 ? layers[d.skip] : nullptr;

#ifdef XEFG_NATIVE_ACO
					if (i<=3 && r.path==Path::AmdIntrinsics &&
						(K(v.blob).alternate.Active() || (NativeAco::ReducedSet() && K(v.blob).columnPool.Active())))
					{
						const auto& dst=*layers[i];
						const auto& kernel=K(v.blob);
						const bool measuredShape=(W==1280 && H==720) || (W==1920 && H==1080) || NativeAco::V2AnyRes();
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
							r.diagTailReason = !scope ? "no-direct-scope" : (!scope->fuseTail && !(scope->motionMap && r.mapped)) ? "frame-gate" :
								!r.activeHeap ? "no-sdk-heap" : (r.markedWidth!=3840 && !r.plainTailWidth) ? "feature-geometry" :
								audit ? "tensor-audit" : tail.resource!=680 ? "different-tail" : "tail-grid";
							const CellTail* cell = nullptr;
							if (scope && (scope->cellTailWidth || r.mapped) && !NativeAco::ReducedSet() && tail.resource == 508 && columns == 16)
								for (const auto& spec : cellTails)
									if ((scope->cellTailWidth == spec.width || r.mapped) && r.plainTailWidth == spec.width &&
										W * 2 == spec.width && H * 2 == spec.height)
										cell = &spec;
							const bool compatibleTail =
								(W == 1920 && H == 1080 && (r.markedWidth == 3840 || r.plainTailWidth == 3840)) ||
								(W == 1280 && H == 720 && r.plainTailWidth == 2560);
							const bool qhdTail = !NativeAco::ReducedSet() && W == 1280 && H == 720 && tail.resource == 681;
							const bool mapTailMatch = scope && scope->motionMap && r.mapped && !NativeAco::ReducedSet() &&
								r.plainTailWidth && r.plainTailHeight && W * 2 == r.plainTailWidth && H * 2 == r.plainTailHeight &&
								(tail.resource == 680 || tail.resource == 681 || tail.resource == 508);
							if (scope && r.activeHeap && !audit && rows == 16 &&
								(mapTailMatch || (scope->fuseTail && (cell || (compatibleTail && (tail.resource == 680 || qhdTail) && columns == 32)))))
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
					if (d.kind == UNetKind::Up && !ownUp)
					{
						// skip + upsampled previous output -> the conv's input
						const Tensor& up = part.ups[i];
						const uint8_t* const packed = skip ? PortUNetUpPacked : PortUNetUpTexPacked;
						const uint8_t* const upBlob = !quads && Tuned(2, i, packed) ? packed : (skip ? upKernel : upTexKernel).data;
						const auto& upPipeline = K(upBlob);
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
						// A thread per pixel, or per low-res one
#ifdef XEFG_NATIVE_ACO
						const uint32_t threads = (!nativeUp && quads) ? (up.width + 1) / 2 * ((up.height + 1) / 2) : up.width * up.height;
#else
						const uint32_t threads = quads ? (up.width + 1) / 2 * ((up.height + 1) / 2) : up.width * up.height;
#endif
						dispatch(list, (threads + 63) / 64, d.cin / 16, 1);
#if defined(XEFG_NATIVE_ACO) && defined(XEFG_LAYER_PROBE)
						if (nativeUp) PROBE_COUNT_END(list);
#endif
						PROBE_END(list);
						PROBE_TENSOR(list, "up", up);
						UavBarrier(list);
						RanKernel(upBlob);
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
					const auto params = fewer ? port.sets.products.params->GetGPUVirtualAddress() + fewer->params : part.params[i]->GetGPUVirtualAddress();
					const auto bind = [&](const uint8_t* blob)
						{
							Use(list, K(blob));
							setConstants(list, 0, 12, kc, 0);
							setUav(list, 1, (in ? in->buffer : port.magic)->GetGPUVirtualAddress());
							setSrv(list, 2, part.weights[i]->GetGPUVirtualAddress());
							setSrv(list, 3, params);
							setSrv(list, 4, params + d.cout * (fewer ? 8 : 4));
							setUav(list, 5, (out ? out->buffer : port.magic)->GetGPUVirtualAddress());
							UINT slot = 6;
							if (i == 0 || (ownUp && !skip))
								setTable(list, slot++, input);
							else if (ownUp)
								setUav(list, slot++, skip->buffer->GetGPUVirtualAddress());
							if (!out)
								setTable(list, slot++, output);
							if (r.path == Path::AmdIntrinsics)
								setUav(list, slot++, port.magic->GetGPUVirtualAddress());
						};
					PROBE_BEGIN(list, "unet", i);
					if (fewer)
					{
						// A kernel for every 16 output channels, side by side: one barrier after all of them
						const auto& l = *std::ranges::find(PortUNetProducts, i, &PortUNetProduct::layer);
						for (const auto& code : fewer->code)
						{
							bind(reinterpret_cast<const uint8_t*>(code.data()));
							dispatch(list, (outW + l.wide - 1) / l.wide, (outH + l.tall - 1) / l.tall, 1);
						}
						ran |= NetworkPort::RanFewer;
					}
					else
					{
						bind(blobOf(i).data);
						if (dot)
							dispatch(list, UNetDotGroups(dotsOf(i), outW, outH), d.cout / (dotsOf(i).OC * dotsOf(i).OSPLIT), 1);
						else
							dispatch(list, (unitsX * unitsY + v.WAVES - 1) / v.WAVES, d.cout / 16 / v.NT, 1);
						RanKernel(blobOf(i).data);
					}
					PROBE_END(list);
					PROBE_TENSOR_IF(out, list, "unet", *out);
					UavBarrier(list);
				}
				for (uint32_t i = 0; i < UNetLayers && port.sets.checking; i++)
				{
					const bool last = i == UNetLayers - 1;
					HashTensor(list, 2, i, last ? Tensor{ nullptr, W, H, 16 } : *layers[i], last ? output : D3D12_GPU_DESCRIPTOR_HANDLE{});
				}
			};
		auto& sets = port.sets;
		if (sets.checking)
		{
			const uint32_t before = ran;
			for (const KernelSet set : { KernelSet::Tuned, KernelSet::Fewer })
				if (sets.checking & Bit(set))
					run(set);
			ran = before;
			sets.pending = sets.checking;
			sets.done = DeferredDestroy::currentDone;
		}
		run(r.kernels);
		sets.ran[uint32_t(r.kernels)] += sets.asked != 0;
		return Result::Done;
	}

	void Apply(ID3D12GraphicsCommandList* list, ID3D12RootSignature* rootSignature, ID3D12PipelineState* pso,
		const RootArguments& args)
	{
		// The pipeline before its root signature. Intel has a second D3D12 driver, igd12umt64.dll, which it loads for a list of
		// games on Battlemage and Panther Lake (Control is one). There, setting a root signature that a CM pipeline was created
		// with reads data of the bound pipeline which only CM pipelines have: after one of the dll's own passes that is a null
		// pointer, and the game is gone
		if (pso)
			setPipelineState(list, pso);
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
		r.failures->mismatched |= 1u << part;
		r.without |= 1u << part;
		Replay(r);
		r.captured.clear();
		// XeFG's state as it left it
		Apply(r.list, r.rootSignature, r.pso, r.args);
	}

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

	// XeFG recorded something else than the first evaluation's flow nets: the dispatches left out run after all, as
	// XeFG set them up (with the frame's own time, so its flows aren't scaled either)
	void Unshare(Recording& r)
	{
		Log::Error("Network port: XeFG recorded {} dispatches where the pair's first evaluation had {} for its flow nets, "
			"every generated frame runs them from now on", r.skipped.size(), r.span);
		r.failures->share = true;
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

	// Shaders can take 16-bit floats on the device
	bool HalfFloats(ID3D12Device* device)
	{
		if (D3D12OnVk::IsDevice(device))
			return D3D12OnVk::HalfFloats(device);

		D3D12_FEATURE_DATA_D3D12_OPTIONS4 options{};
		return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &options, sizeof(options))) &&
			options.Native16BitShaderOpsSupported;
	}

	// The sharp blend for stem s, by its constants: mapped, it warps by the motion map. cm: model 17's. grouped: Choice::newPasses, mapped
	// and not cm
	Blob SharpBlendFor(ID3D12Device* device, bool mapped, bool whole, bool cm, bool grouped = false)
	{
		const bool half = HalfFloats(device);
		if (grouped && whole)
			return half ? B(SharpBlendMapWholeHalfGrouped) : B(SharpBlendMapWholeGrouped);
		if (grouped)
			return half ? B(SharpBlendMapHalfGrouped) : B(SharpBlendMapGrouped);
		if (cm && !mapped)
			return half ? B(SharpBlend17Half) : B(SharpBlend17);
		if (cm && whole)
			return half ? B(SharpBlend17MapWholeHalf) : B(SharpBlend17MapWhole);
		if (cm)
			return half ? B(SharpBlend17MapHalf) : B(SharpBlend17Map);
		if (!mapped)
			return half ? B(SharpBlendHalf) : B(SharpBlend);
		if (whole)
			return half ? B(SharpBlendMapWholeHalf) : B(SharpBlendMapWhole);
		return half ? B(SharpBlendMapHalf) : B(SharpBlendMap);
	}

	// The one with Cleaner UI, only for whole frames with a motion map
	Blob StillBlendFor(ID3D12Device* device, bool grouped)
	{
		const bool half = HalfFloats(device);
		if (grouped)
			return half ? B(SharpBlendStillHalfGrouped) : B(SharpBlendStillGrouped);
		return half ? B(SharpBlendStillHalf) : B(SharpBlendStill);
	}

	// The two real frames are all of their textures, by the stem's constants
	bool WholeFrames(const std::vector<uint32_t>& s)
	{
		const auto whole = [&s](size_t rect, size_t texel)
			{
				return !s[rect] && !s[rect + 1] && std::abs(std::bit_cast<float>(s[texel]) * float(s[rect + 2]) - 1.0f) < 1e-4f &&
					std::abs(std::bit_cast<float>(s[texel + 1]) * float(s[rect + 3]) - 1.0f) < 1e-4f;
			};
		return whole(0, 42) && whole(4, 44);
	}

	// A buffer of XeFG's by its descriptor in the table, for shaders that take it by its address. Null: XeFG didn't write that
	// descriptor for this pair
	const BufferView* View(const Recording& r, D3D12_GPU_DESCRIPTOR_HANDLE table)
	{
		D3D12_CPU_DESCRIPTOR_HANDLE descriptor{};
		if (!table.ptr || !WaveMatrix::Cpu(table, descriptor))
			return nullptr;
		// The last one written there
		const auto& views = *r.blend.views;
		const auto view = std::find_if(views.rbegin(), views.rend(), [&](const BufferView& v) { return v.descriptor == descriptor.ptr; });
		return view == views.rend() ? nullptr : &*view;
	}

	// XeFG's stem by a motion map (shaders/XeFGMotionMap.hlsl), without the textures it stores its four warps in: the sharp
	// blend samples the ones it reads itself. XeFG's own blend couldn't run after it, so only once the sharp one ran after
	// this stem, which says that all it takes is there. Cleaner UI needs it whatever the setting says. Done: r has
	// XeFG's state no more. Else nothing was recorded
	Result RecordStem(Recording& r)
	{
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		const auto* s = Constants(r.stem, 6);
		if (!r.stem.shader->map || !r.stem.shader->blended || !s ||
			!(r.stillUi.on || r.motionMap) || s->size() < 51 || FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))))
			return Result::Mismatch;
		Prepare(device.Get());

		const auto value = [s](size_t i) { return std::bit_cast<float>((*s)[i]); };
		const uint32_t width = (*s)[12], height = (*s)[13];
		// The splat has a cell for every motion vector, and the jitter takes no pixel past the map's border
		if (!width || !height || (*s)[16] != width || (*s)[17] != height || !(std::abs(value(22)) < 1.0f) ||
			!(std::abs(value(23)) < 1.0f) || !(value(50) > 0.0f && value(50) < 1.0f))
			return Result::Mismatch;

		const bool whole = WholeFrames(*s);
		Blob map = r.stem.shader->inverted ? B(XeFGMotionMapInverted) : B(XeFGMotionMap);
		Blob stem = r.cm ? whole ? B(XeFGStemMap17Whole) : B(XeFGStemMap17) : whole ? B(XeFGStemMapWhole) : B(XeFGStemMap);
		std::vector<Blob> kernels{ map, stem, SharpBlendFor(device.Get(), true, whole, r.cm) };
		if (r.cm)
			kernels.push_back(B(XeFGLastLayer));

		bool grouped = r.choice.newPasses && !r.cm;
		if (grouped)
		{
			const std::vector<Blob> others{ r.stem.shader->inverted ? B(XeFGMotionMapInvertedGrouped) : B(XeFGMotionMapGrouped),
				whole ? B(XeFGStemMapWholeGrouped) : B(XeFGStemMapGrouped), SharpBlendFor(device.Get(), true, whole, false, true) };
			const Result ready = Ready(device.Get(), others, GroupedName);
			// While they're created the ones above run if they're there, they aren't created for that
			if (ready == Result::NotReady && !std::ranges::all_of(kernels, [&port](const Blob& k) { return port.kernels.contains(k.data); }))
				return ready;
			if (grouped = ready == Result::Done)
				map = others[0], stem = others[1];
		}
		if (!grouped)
			if (const Result ready = Ready(device.Get(), kernels, "motion map"); ready != Result::Done)
				return ready;

		// Cleaner UI, without it until its kernels are there
		bool still = r.stillUi.on && whole && !r.cm;
		if (r.stillUi.first)
			port.stillMade = port.centreMade = false;
		const uint32_t side = NetworkPort::CentreSide((*s)[8], (*s)[9]);
		if (still)
		{
			still = Ready(device.Get(), { B(XeFGStillUi), B(XeFGStillUiKnown), B(XeFGStillUiGrown), B(XeFGPanels), B(XeFGPanelsFound), StillBlendFor(device.Get(), grouped) },
				"Cleaner UI") == Result::Done;
			// Twenty words for each 16x16 pixels, and for the panels eight for each 4x4
			// And the middle square's tiles, six words each, and two images
			const uint64_t size = uint64_t(((*s)[8] + 15) / 16) * (((*s)[9] + 15) / 16) * 20 * 4 +
				uint64_t(((*s)[8] + 3) / 4) * (((*s)[9] + 3) / 4) * 8 * 4 + (uint64_t(side / 8) * (side / 8) * 6 + uint64_t(side) * side * 2) * 4;
			// A new one for another output, smaller too: what was learned stands elsewhere there. New ones are all 0
			if (still && (!port.stillUi || port.stillSize[0] != (*s)[8] || port.stillSize[1] != (*s)[9]))
			{
				Retire(port.stillUi);
				port.stillUi = CreateBuffer(size);
				port.stillSize[0] = (*s)[8], port.stillSize[1] = (*s)[9];
				port.stillMade = port.centreMade = false;
				still = port.stillUi != nullptr;
			}
		}

		constexpr auto Cbv = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
		const D3D12_GPU_DESCRIPTOR_HANDLE mapInputs[] = { Descriptor(r.stem, Srv, 4), Descriptor(r.stem, Srv, 5),
			Descriptor(r.stem, Srv, 8) };
		const D3D12_GPU_DESCRIPTOR_HANDLE inputs[] = { Descriptor(r.stem, Srv, 0), Descriptor(r.stem, Srv, 2),
			Descriptor(r.stem, Srv, 3), Descriptor(r.stem, Srv, 4), Descriptor(r.stem, Srv, 6), Descriptor(r.stem, Cbv, 2),
			Descriptor(r.stem, Cbv, 3), Descriptor(r.stem, Cbv, 4), Descriptor(r.stem, Uav, 0) };
		const auto missing = [](const auto& d) { return !d.ptr; };
		if (std::ranges::any_of(mapInputs, missing) || std::ranges::any_of(inputs, missing))
			return Result::Mismatch;
		const BufferView* const flows = r.cm ? View(r, inputs[0]) : nullptr;
		if (r.cm && !flows)
			return Result::Mismatch;

		// Four words a cell, two more for its quarters, and one of border on each side
		const uint64_t size = uint64_t(width + 2) * (height + 2) * (r.quarters ? 24 : 16);
		auto constants = *s;
		r.sharperEdge = Plugin::options.sharperEdge;
		constants[49] |= (r.quarters ? 2u : 0u) | (r.sharperEdge ? 4u : 0u);
		if (still)
			constants[49] |= r.stillUi.strength << 8 | (port.stillTurn ^ 1) << 17;
		if (!port.motionMap || port.motionMap->GetDesc().Width < size)
		{
			Retire(port.motionMap);
			port.motionMap = CreateBuffer(size);
			if (!port.motionMap)
				return Result::NoMemory;
		}

		static bool logged = false;
		if (!std::exchange(logged, true))
			Log::Info("Stem: by a motion map of {}x{}, the sharp blend warps the frames itself{}", width, height,
				grouped ? ", with grouped reads" : "");

		Timing::Enter(r.list, Timing::MotionMap);
		UsePass(r.list, K(map.data));
		setConstants(r.list, 0, 51, constants.data(), 0);
		for (UINT i = 0; i < std::size(mapInputs); i++)
			setTable(r.list, 1 + i, mapInputs[i]);
		setUav(r.list, 1 + UINT(std::size(mapInputs)), port.motionMap->GetGPUVirtualAddress());
		// Groups of 16x16 cells
		dispatch(r.list, (width + 2 + 15) / 16, (height + 2 + 15) / 16, 1);
		if (still && !std::exchange(port.stillMade, true))
		{
			// Beside the map, neither reads the other's
			const D3D12_GPU_DESCRIPTOR_HANDLE stillInputs[] = { Descriptor(r.stem, Srv, 2), Descriptor(r.stem, Srv, 3), Descriptor(r.stem, Srv, 4) };
			Timing::Enter(r.list, Timing::StillUi);
			UsePass(r.list, K(XeFGStillUi));
			setConstants(r.list, 0, 51, constants.data(), 0);
			for (UINT i = 0; i < std::size(stillInputs); i++)
				setTable(r.list, 1 + i, stillInputs[i]);
			setUav(r.list, 1 + UINT(std::size(stillInputs)), port.stillUi->GetGPUVirtualAddress());
			const uint32_t columns = ((*s)[8] + 15) / 16, rows = ((*s)[9] + 15) / 16;
			dispatch(r.list, (columns + 1) / 2, rows, 1);
			UsePass(r.list, K(XeFGPanels));
			setConstants(r.list, 0, 51, constants.data(), 0);
			for (UINT i = 0; i < std::size(stillInputs); i++)
				setTable(r.list, 1 + i, stillInputs[i]);
			setUav(r.list, 1 + UINT(std::size(stillInputs)), port.stillUi->GetGPUVirtualAddress());
			dispatch(r.list, (((*s)[8] + 3) / 4 + 15) / 16, (((*s)[9] + 3) / 4 + 7) / 8, 1);
			const auto& centre = r.stillUi.centre;
			const uint32_t square[] = { (*s)[8], (*s)[9], centre.from[0], centre.from[1], side, centre.format };
			if (centre.older && centre.newer && centre.side == side &&
				Ready(device.Get(), { B(XeFGCentre), B(XeFGCentreSums), B(XeFGCentreMoves), B(SharpBlendCentre) }, "Cleaner UI's middle") == Result::Done)
			{
				UsePass(r.list, K(XeFGCentre));
				setConstants(r.list, 0, UINT(std::size(square)), square, 0);
				setTable(r.list, 1, stillInputs[0]);
				setTable(r.list, 2, stillInputs[1]);
				setSrv(r.list, 3, centre.older->GetGPUVirtualAddress());
				setSrv(r.list, 4, centre.newer->GetGPUVirtualAddress());
				setUav(r.list, 5, port.stillUi->GetGPUVirtualAddress());
				dispatch(r.list, side / 8, side / 8, 1);
				port.centreMade = true;
			}
			const uint32_t known[] = { (*s)[8], (*s)[9], port.stillTurn ^= 1 };
			// The panels' cells are 4x4 pixels, and their passes and these don't read each other's
			const uint32_t panelColumns = ((*s)[8] + 3) / 4, panelRows = ((*s)[9] + 3) / 4;
			for (const uint8_t* kernel : { XeFGStillUiKnown, XeFGStillUiGrown })
			{
				UavBarrier(r.list);
				if (kernel == XeFGStillUiKnown)
				{
					UsePass(r.list, K(XeFGPanelsFound));
					setConstants(r.list, 0, 3, known, 0);
					setUav(r.list, 1, port.stillUi->GetGPUVirtualAddress());
					dispatch(r.list, (panelColumns + 15) / 16, (panelRows + 7) / 8, 1);
				}
				UsePass(r.list, K(kernel));
				setConstants(r.list, 0, 3, known, 0);
				setUav(r.list, 1, port.stillUi->GetGPUVirtualAddress());
				dispatch(r.list, (columns + 7) / 8, (rows + 7) / 8, 1);
				// The middle's own two passes, which go by its tiles alone
				if (port.centreMade)
				{
					UsePass(r.list, K(kernel == XeFGStillUiKnown ? XeFGCentreSums : XeFGCentreMoves));
					setConstants(r.list, 0, UINT(std::size(square)), square, 0);
					setUav(r.list, 1, port.stillUi->GetGPUVirtualAddress());
					dispatch(r.list, (side / 8 + 7) / 8, (side / 8 + 7) / 8, 1);
				}
			}
		}
		UavBarrier(r.list);

		Timing::Enter(r.list, Timing::Stem);
		UsePass(r.list, K(stem.data));
		setConstants(r.list, 0, 51, constants.data(), 0);
		if (flows)
			setSrv(r.list, 1, flows->address);
		for (UINT i = flows ? 1 : 0; i < std::size(inputs); i++)
			setTable(r.list, 1 + i, inputs[i]);
		setUav(r.list, 1 + UINT(std::size(inputs)), port.motionMap->GetGPUVirtualAddress());
		dispatch(r.list, r.stem.groups[0], r.stem.groups[1], r.stem.groups[2]);
		r.grouped = grouped;
		r.still = still;
		if (still)
		{
			ran |= NetworkPort::RanClean;
			Plugin::cleanUiRan = true;
		}
		return Result::Done;
	}

	// The root constants of SharpBlend.hlsl, by the stem's and the blend's (b). separate: the blend for 10-bit outputs
	std::vector<uint32_t> BlendConstants(const Recording& r, const std::vector<uint32_t>* b, bool separate)
	{
		const auto* s = Constants(r.stem, 6);
		const float t = std::bit_cast<float>((*s)[50]);
		std::vector<uint32_t> constants{
			(*b)[12], (*b)[13], (*b)[8], (*b)[9],   // the output's size and base
			(*s)[0], (*s)[1], (*s)[4], (*s)[5],     // the two real frames' bases
			(*s)[2], (*s)[3], (*s)[6], (*s)[7],     // and sizes
			(*s)[42], (*s)[43], (*s)[44], (*s)[45], // 1 / their textures' sizes
			(*s)[12], (*s)[13], (*s)[32], (*s)[33], // the motion vectors' size and base
			(*s)[16], (*s)[17], (*s)[20], (*s)[21], // the splat's size, the vectors' scale to it
			(*s)[26], (*s)[27], (*s)[22], (*s)[23], // a cell in output pixels, their offset
			std::bit_cast<uint32_t>(t / (1.0f - t)),
			((r.stem.shader->layer == Layer::Stem || ((*s)[12] == (*b)[12] && (*s)[13] == (*b)[13])) ? 1u : 0u) |
				(r.mapped && r.quarters ? 2u : 0u) |
				(r.mapped && r.sharperEdge ? 4u : 0u) |
				(r.still ? r.stillUi.strength << 8 | (r.stillUi.overlay ? 1u << 16 : 0u) : 0u),
			(*b)[0], (*b)[1], (*b)[2], (*b)[3],     // the back buffer's and the UI's base
			(*b)[4], (*b)[5], (*b)[14] };           // the HUD-less color's, the UI mode
		if (r.mapped)
			constants.insert(constants.end(), {
				(*s)[46],                               // the flow's row
				(*s)[36], (*s)[37], (*s)[38], (*s)[39], // its size and the output's that belongs to it
				(*s)[10], (*s)[11],                     // 1 / the output's size
				(*s)[47], (*s)[50] });                  // the flow's scale, the time
		else
			constants.push_back(separate ? 1u : 0u);
		return constants;
	}

	// XeFG's blend as the dll's sharp one (shaders/SharpBlend.hlsl), which warps with the motion vectors again. All but
	// Done: XeFG's has to run. After a mapped stem its kernel is there, whatever failed since
	Result RecordBlend(Recording& r, const Capture& blend)
	{
		auto& port = CurrentPort();
		ComPtr<ID3D12Device> device;
		if (!r.stem.shader || FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))))
			return Result::Mismatch;
		Prepare(device.Get());

		const auto* s = Constants(r.stem, 6);
		const auto* b = Constants(blend);
		// The blend's word 15 is XeFG's debug lines, which only its own blend draws. After a mapped stem they start with the next frame
		if (!s || !b || s->size() < 51 || b->size() < 16 || ((*b)[15] != 0 && !r.mapped))
			return Result::Mismatch;

		// Only the blend for 10-bit outputs reads its fourth warp from a texture, the other takes it from alphas
		const auto fourth = blend.shader->separate ? Descriptor(blend, Srv, 4) : D3D12_GPU_DESCRIPTOR_HANDLE{};
		if (blend.shader->separate && !fourth.ptr)
			return Result::Mismatch;

		// The stem's inputs, then the blend's, in the order of the shader's registers
		std::vector<D3D12_GPU_DESCRIPTOR_HANDLE> inputs{ Descriptor(r.stem, Srv, 2), Descriptor(r.stem, Srv, 3),
			Descriptor(r.stem, Srv, 4), Descriptor(r.stem, Srv, 6) };
		if (r.mapped)
			inputs.insert(inputs.end(), { Descriptor(blend, Srv, 0), Descriptor(r.stem, Srv, 0) });
		else
			inputs.insert(inputs.end(), { Descriptor(r.stem, Srv, 8), Descriptor(blend, Srv, 0), Descriptor(blend, Srv, 1),
				Descriptor(blend, Srv, 2), Descriptor(blend, Srv, 3) });
		for (UINT i = 5; i <= 10; i++)
			inputs.push_back(Descriptor(blend, Srv, i));
		if (!r.mapped)
			inputs.push_back(fourth.ptr ? fourth : Descriptor(blend, Srv, 3));
		const auto output = Descriptor(blend, Uav, 0);
		if (!output.ptr || std::ranges::any_of(inputs, [](const auto& d) { return !d.ptr; }))
			return Result::Mismatch;

		const float t = std::bit_cast<float>((*s)[50]);
		if (!(t > 0.0f && t < 1.0f))
			return Result::Mismatch;

		// Last: a stem the passes belong to can have the map also where this very kernel is missing, which it doesn't take
		const Blob kernel = r.still ? StillBlendFor(device.Get(), r.grouped)
			: SharpBlendFor(device.Get(), r.mapped, r.mapped && WholeFrames(*s), false, r.grouped);
		if (const Result ready = Ready(device.Get(), { kernel }, "sharp blend"); ready != Result::Done)
			return ready;

		const auto constants = BlendConstants(r, b, blend.shader->separate);
		static bool logged = false;
		if (!std::exchange(logged, true))
			Log::Info("Sharp blend: {}x{}, motion vectors {}x{}, {} bit floats", constants[0], constants[1], constants[16],
				constants[17], HalfFloats(device.Get()) ? 16 : 32);

		// Cleaner UI's go without the splat's size, see SharpBlend.hlsl
		const auto set = [&r](std::vector<uint32_t> words)
			{
				if (r.still)
					words.erase(words.begin() + 20, words.begin() + 22);
				setConstants(r.list, 0, UINT(words.size()), words.data(), 0);
			};

		UsePass(r.list, K(kernel.data));
		set(constants);
		for (UINT i = 0; i < inputs.size(); i++)
			setTable(r.list, 1 + i, inputs[i]);
		setTable(r.list, 1 + UINT(inputs.size()), output);
		if (r.mapped)
			setUav(r.list, 2 + UINT(inputs.size()), port.motionMap->GetGPUVirtualAddress());
		if (r.still)
			setUav(r.list, 3 + UINT(inputs.size()), port.stillUi->GetGPUVirtualAddress());
		// 8x8 threads of 2x2 pixels
		dispatch(r.list, (constants[0] + 15) / 16, (constants[1] + 15) / 16, 1);

		// The middle again where there is interface, over what that wrote
		if (r.still && port.centreMade && constants[36] < 2)
		{
			const auto& centre = r.stillUi.centre;
			auto middle = constants;
			middle[30] = centre.from[0];
			middle[31] = centre.from[1];
			middle[32] = centre.side;
			UavBarrier(r.list);
			UsePass(r.list, K(SharpBlendCentre));
			set(middle);
			for (UINT i = 0; i < inputs.size(); i++)
				setTable(r.list, 1 + i, inputs[i]);
			setTable(r.list, 1 + UINT(inputs.size()), output);
			setUav(r.list, 2 + UINT(inputs.size()), port.motionMap->GetGPUVirtualAddress());
			setUav(r.list, 3 + UINT(inputs.size()), port.stillUi->GetGPUVirtualAddress());
			dispatch(r.list, centre.side / 16, centre.side / 16, 1);
		}

		return Result::Done;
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
		if (r.time <= 0.0f || !r.shader)
			return;

		const Layer layer = r.shader->layer;
		const bool net = layer == Layer::CoarseIn || layer == Layer::RefineIn;
		if (!net && (layer != Layer::FlowUp || !r.shader->scales))
			return;

		if (net)
		{
			// Without the upsample that scales, the nets keep the time. Which context's it is isn't known here, so it takes all
			std::scoped_lock guard(lock);
			const auto upsample = [](const auto& s) { return s.second.layer == Layer::FlowUp; };
			if (std::ranges::none_of(shaders, upsample) || std::ranges::any_of(shaders, [&](const auto& s)
				{ return upsample(s) && !s.second.scales; }))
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

	// Model 17, where the flow nets and the flow upsample are CM kernels: XeFG makes their pipelines through Intel's
	// driver extension, so their blobs aren't seen, and their time is in constant buffers. Only two of its passes are
	// HLSL, the splat and the stem, and they're the only others that take the time, in root constants.
	//
	// So XeFG gets 0.5 as the whole frame's time (BeginCm), and the splat and the stem get the real one back here. The
	// flows are scaled in place just before the stem reads them. The splat comes before the stem and doesn't tell the time
	// it's for, so it waits for the stem: what the two and the flows get always belongs together.
	//
	// The flow nets are the passes before the splat: the features', only in a pair's first evaluation, then FlowPasses, of
	// which the last is the flow upsample. The pair's other evaluations leave all but that one out: like model 18's it only
	// needs the two buffers the others wrote, which nothing else writes. XeFG's barriers and uploads for the ones left out
	// stay, each buffer just goes from written to read and back once more.
	//
	// Anything unexpected: the frame at hand is XeFG's own at the time it ran at, from the next one on it gets its own
	// times again
	constexpr size_t FlowPasses = 22;

	struct CmPairFlows
	{
		const void* key = nullptr;
		std::array<ID3D12PipelineState*, FlowPasses> pipelines{}; // only compared, the extension's context owns them
	};
	CmPairFlows cmPairFlows; // guarded by lock

	void SetCmFailure(Recording& r, std::string why)
	{
		std::scoped_lock guard(failuresLock);
		r.failures->cmFailure = std::move(why);
	}

	void CmFail(Recording& r, std::string_view what)
	{
		SetCmFailure(r, std::string(what));
		if (!r.failures->cm.exchange(true))
			Log::Error("Flow scaling: {}, XeFG's flow nets get each frame's own time from now on", what);
	}

	// A pass's root constants, null unless there are as many as expected
	uint32_t* CmConstants(RootArguments& args, size_t count)
	{
		for (auto& arg : args)
			if (arg.type == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS && arg.constants.size() == count)
				return arg.constants.data();
		return nullptr;
	}

	// The pass before the splat was the flow upsample, and what it wrote is what the stem reads
	bool CmScalable(const Recording& r, const uint32_t* stem)
	{
		if (r.before.size() != FlowPasses + (r.first ? 1 : 0) || !r.written || !r.passed->scale)
			return false;

		const auto desc = r.written->GetDesc();
		const uint32_t width = stem[36], height = stem[37], stride = stem[46];
		return desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) &&
			width && height && stride >= width && desc.Width >= uint64_t(stride) * height * 8;
	}

	void SetCmSharpFailure(Recording& r, std::string_view why)
	{
		std::scoped_lock guard(failuresLock);
		r.failures->cmSharpFailure = why;
	}

	void CmSharpFail(Recording& r, std::string_view what)
	{
		SetCmSharpFailure(r, what);
		if (!r.failures->cmSharp.exchange(true))
			Log::Error("Sharp blend: {}, XeFG's own stem and blend run from now on", what);
	}

	// Model 17's blend is the last U-Net layer and the blend in one CM kernel, whose blob isn't seen either. It's the one pass
	// after the stem with this many tables of one descriptor, the U-Net's others have 8. By root parameter:
	// 1 constants. 2 to 4 weights, scale and bias of the U-Net's layer, 5 to 7 of the blend. 8 the U-Net's output so far, 9 the
	// stem's. 10 to 13 the stem's warps. 14 the output. 15 to 17 HUDless color, UI and back buffer. 18 and 19 the real frames
	constexpr UINT CmBlendTables = 19;

	bool IsCmBlend(const Recording& r)
	{
		if (r.args.size() <= CmBlendTables)
			return false;
		for (UINT i = 1; i <= CmBlendTables; i++)
			if (r.args[i].type != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)
				return false;
		return true;
	}

	// It as two passes: the U-Net's layer into a buffer of the dll's (shaders/XeFGLastLayer.hlsl), and the sharp blend, which takes
	// that and the weights from buffers. Only what the root constants of model 18's blend say has to come from the caller, and
	// only for an interpolated UI. why: what isn't as expected, for Mismatch. All but Done: nothing is recorded, XeFG's has to run
	Result RecordCmBlend(Recording& r, const char*& why)
	{
		ComPtr<ID3D12Device> device;
		const auto* s = Constants(r.stem, 6);
		why = "the stem isn't one it knows";
		if (!s || s->size() < 51 || FAILED(r.list->GetDevice(IID_PPV_ARGS(&device))))
			return Result::Mismatch;
		Prepare(device.Get());
		auto& port = CurrentPort();

		const auto table = [&r](UINT i) { return D3D12_GPU_DESCRIPTOR_HANDLE{ r.args.at(i).value }; };
		const BufferView* buffers[8]; // root parameters 2 to 9
		for (UINT i = 0; i < std::size(buffers); i++)
			if (buffers[i] = View(r, table(2 + i)); !buffers[i])
			{
				why = "a buffer of XeFG's blend wasn't found";
				return Result::Mismatch;
			}
		const auto& [weights, scales, biases, headWeights, headScales, headBiases, low, features] = buffers;
		const BufferView* const flows = View(r, Descriptor(r.stem, Srv, 0));

		// The stem's rows have a border of a pixel on both sides, and so have those of the U-Net's output at half of the size in between
		const uint32_t width = (r.blend.width + 1) / 2, height = (r.blend.height + 1) / 2;
		const uint32_t row = (*s)[30], rows = (*s)[31];
		const uint32_t lowRow = row / 2 + 1, lowRows = rows / 2 + 1;
		if (width < 1 || height < 1 || row < width + 2 || rows < height + 2 || row % 2 || rows % 2 ||
			features->size != uint64_t(row) * rows * 16 || low->size != uint64_t(lowRow) * lowRows * 16)
		{
			why = "XeFG's tensors have another size than expected";
			return Result::Mismatch;
		}

		// 20 outputs of the blend are 2 tiles of 16 or 3 of 8, 512 or 256 bytes each (shaders/XeFGCmWeights.hlsli)
		const bool wide = headWeights->size == 1024;
		if ((!wide && headWeights->size != 768) || weights->size != 9 * 512 || scales->size < 64 || biases->size < 64 ||
			headScales->size < 80 || headBiases->size < 80)
		{
			why = "XeFG's weights have another size than expected";
			return Result::Mismatch;
		}
		const uint32_t tile[2] = { wide ? 32u : 256u, wide ? 64u : 32u };

		std::vector<D3D12_GPU_DESCRIPTOR_HANDLE> tables{ Descriptor(r.stem, Srv, 2), Descriptor(r.stem, Srv, 3), Descriptor(r.stem, Srv, 4),
			Descriptor(r.stem, Srv, 6), table(14) };
		if (!r.mapped)
			tables.insert(tables.end(), { Descriptor(r.stem, Srv, 8), table(10), table(11), table(12), table(13) });
		const float t = std::bit_cast<float>((*s)[50]);
		if (std::ranges::any_of(tables, [](const auto& d) { return !d.ptr; }) || (r.mapped && !flows) || !(t > 0.0f && t < 1.0f))
		{
			why = "an input of the stem wasn't found";
			return Result::Mismatch;
		}

		// After the checks, as in RecordBlend
		const Blob kernel = SharpBlendFor(device.Get(), r.mapped, r.mapped && WholeFrames(*s), true);
		if (const Result ready = Ready(device.Get(), { B(XeFGLastLayer), kernel }, "sharp blend"); ready != Result::Done)
			return ready;

		const uint64_t size = uint64_t(width) * height * 16;
		if (!port.lastLayer || port.lastLayer->GetDesc().Width < size)
		{
			Retire(port.lastLayer);
			port.lastLayer = CreateBuffer(size);
			if (!port.lastLayer)
				return Result::NoMemory;
		}

		// Those of model 18's blend, by their words there: the picture is as large as the real frames', which can be a part of the
		// output's size. The first six are free, nothing of the UI is read
		std::vector<uint32_t> blend(16);
		blend[8] = r.blend.base.x, blend[9] = r.blend.base.y;
		blend[12] = (std::min)((*s)[8], r.blend.width), blend[13] = (std::min)((*s)[9], r.blend.height);
		blend[0] = tile[0], blend[1] = tile[1], blend[2] = width;
		const auto constants = BlendConstants(r, &blend, r.stem.shader->separate);

		static bool logged = false;
		if (!std::exchange(logged, true))
			Log::Info("Sharp blend: {}x{}, motion vectors {}x{}, {} bit floats, model 17's last layer in tiles of {}", constants[0],
				constants[1], constants[16], constants[17], HalfFloats(device.Get()) ? 16 : 32, wide ? 16 : 8);

		// The blend of the evaluation before read this buffer through a UAV, and without the motion map nothing of the dll's came
		// between: the layer may only write it once that read is done
		UavBarrier(r.list);
		Use(r.list, K(XeFGLastLayer));
		const uint32_t layer[] = { width, height, row, lowRow, tile[0], tile[1] };
		setConstants(r.list, 0, UINT(std::size(layer)), layer, 0);
		setSrv(r.list, 1, low->address);
		setSrv(r.list, 2, features->address);
		setSrv(r.list, 3, weights->address);
		setSrv(r.list, 4, scales->address);
		setSrv(r.list, 5, biases->address);
		setUav(r.list, 6, port.lastLayer->GetGPUVirtualAddress());
		dispatch(r.list, (width + 7) / 8, (height + 7) / 8, 1);
		UavBarrier(r.list);

		Use(r.list, K(kernel.data));
		setConstants(r.list, 0, UINT(constants.size()), constants.data(), 0);
		setUav(r.list, 1, port.lastLayer->GetGPUVirtualAddress());
		setSrv(r.list, 2, headWeights->address);
		setSrv(r.list, 3, headScales->address);
		setSrv(r.list, 4, headBiases->address);
		for (UINT i = 0; i < tables.size(); i++)
			setTable(r.list, 5 + i, tables[i]);
		if (r.mapped)
		{
			setSrv(r.list, 10, flows->address);
			setUav(r.list, 11, port.motionMap->GetGPUVirtualAddress());
		}
		// 8x8 threads of 2x2 pixels
		dispatch(r.list, (constants[0] + 15) / 16, (constants[1] + 15) / 16, 1);
		return Result::Done;
	}

	// Model 17's stem and blend as the dll's, like model 18's in DispatchSeen: XeFG's own stem until the sharp blend ran after it,
	// so that XeFG's blend always finds what it reads. True: the pass is recorded, with XeFG's state as it left it
	bool CmSharp(Recording& r, bool stem, UINT x, UINT y, UINT z)
	{
		if (stem)
		{
			r.stem = { r.shader, r.rootSignature, r.pso, r.args, { x, y, z } };
			{
				std::scoped_lock guard(lock);
				r.mapped = RecordStem(r) == Result::Done;
			}
			if (!r.mapped)
				return false;
			ran |= NetworkPort::RanMap;
		}
		else
		{
			if (!r.stem.shader || r.blended || !IsCmBlend(r))
				return false;

			r.blended = true;
			const char* why = "";
			Result result;
			{
				std::scoped_lock guard(lock);
				result = RecordCmBlend(r, why);
				// Refused: only this kernel is missing, the ones for the map may be there
				r.stem.shader->blended = result == Result::Done || result == Result::Refused;
			}
			if (result == Result::Mismatch)
				CmSharpFail(r, why);
			else
				SetCmSharpFailure(r, result == Result::Refused ? "one of its kernels couldn't be created" : "");
			if (result != Result::Done)
				return false;
			ran |= NetworkPort::RanSharp;
		}

		Apply(r.list, r.rootSignature, r.pso, r.args);
		return true;
	}

	void CmRecordSplat(Recording& r)
	{
		const auto& c = r.splatPass;
		Apply(r.list, c.rootSignature, padSplat && r.passed->padded ? r.passed->padded.Get() : c.pso, c.args);
		dispatch(r.list, c.groups[0], c.groups[1], c.groups[2]);
		if (!r.held.empty())
			barrier(r.list, UINT(r.held.size()), r.held.data());
	}

	// The flows of one time as those of another
	void CmScale(Recording& r, const uint32_t* stem, float from, float to)
	{
		const uint32_t width = stem[36], height = stem[37], stride = stem[46];
		D3D12_RESOURCE_BARRIER transition{ D3D12_RESOURCE_BARRIER_TYPE_TRANSITION };
		transition.Transition = { r.written, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
			D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
		barrier(r.list, 1, &transition);

		const uint32_t constants[] = { width, height, stride, std::bit_cast<uint32_t>(to / from),
			std::bit_cast<uint32_t>((1.0f - to) / (1.0f - from)) };
		setRootSignature(r.list, r.passed->scaleRootSignature.Get());
		setPipelineState(r.list, r.passed->scale.Get());
		setConstants(r.list, 0, UINT(std::size(constants)), constants, 0);
		setUav(r.list, 1, r.written->GetGPUVirtualAddress());
		dispatch(r.list, (width + 7) / 8, (height + 7) / 8, 1);

		std::swap(transition.Transition.StateBefore, transition.Transition.StateAfter);
		barrier(r.list, 1, &transition);
		ran |= NetworkPort::RanScaled;

		static bool logged = false;
		if (!std::exchange(logged, true))
			Log::Info("Flow scaling: XeFG's flow nets run at 0.5, their {}x{} flows are scaled to the frame's time", width,
				height);
	}

	// The splat that waited, and what the stem needs before it. stem: that's the pass XeFG has set up now
	void CmResolve(Recording& r, bool stem)
	{
		constexpr float Middle = 0.5f, Near = 1e-4f;
		const auto isMiddle = [](float time) { return std::abs(time - Middle) < Near; };
		uint32_t* const splatWords = CmConstants(r.splatPass.args, 10);
		uint32_t* const stemWords = stem ? CmConstants(r.args, 51) : nullptr;
		r.pending = false;

		if (const float ran = stemWords ? std::bit_cast<float>(stemWords[50]) : 0.0f; splatWords && ran > 0.0f && ran < 1.0f)
		{
			const bool asked = isMiddle(ran), scalable = CmScalable(r, stemWords);
			// The passes left out ran at 0.5
			const float flows = r.left || asked ? Middle : ran;
			const float base = asked ? Middle : ran;
			const float time = !scalable ? flows : asked ? r.time : ran;

			if (!asked)
				CmFail(r, std::format("XeFG ran at {:.4f} instead of 0.5", ran));
			else if (!scalable)
				CmFail(r, std::format("the flows can't be scaled ({} passes before the splat)", r.before.size()));
			r.shareable = asked && scalable;

			if (time != ran)
			{
				// Scales XeFG multiplied by the way from its frame to the next one
				for (uint32_t* words : { splatWords + 4, stemWords + 20 })
					for (uint32_t i = 0; i < 2; i++)
						words[i] = std::bit_cast<uint32_t>(std::bit_cast<float>(words[i]) * ((1.0f - time) / (1.0f - base)));
				stemWords[50] = std::bit_cast<uint32_t>(time);
			}

			CmRecordSplat(r);
			if (std::abs(time - flows) >= Near / 2)
				CmScale(r, stemWords, flows, time);
		}
		else
		{
			CmFail(r, "XeFG's splat and stem aren't the ones it knows");
			CmRecordSplat(r);
		}

		// Back to the pass XeFG has set up
		Apply(r.list, r.rootSignature, r.pso, r.args);
	}

	bool IsStemShader(const Shader& s)
	{
		return s.layer == Layer::Stem || s.layer == Layer::StemLow || s.layer == Layer::FeaturePack
#ifdef XEFG_NATIVE_ACO
			|| s.sdkElf == ID_ACO_FEATURE_FORWARD || s.sdkElf == ID_ACO_FEATURE_8BIT || s.sdkElf == ID_ACO_FEATURE_FORWARD_8BIT
#endif
			;
	}

	void CmDispatch(Recording& r, UINT x, UINT y, UINT z)
	{
		const bool stem = r.shader && IsStemShader(*r.shader);
		if (r.pending)
			CmResolve(r, stem);
		else if (r.flows && !r.passed && r.splat)
		{
			r.passed = r.splat;
			r.splatPass = { nullptr, r.rootSignature, r.pso, r.args, { x, y, z } };
			r.pending = true;
			return;
		}
		else if (r.flows && !r.passed)
		{
			const size_t pass = r.before.size();
			r.before.push_back(r.pso);

			if (r.reuse)
			{
				bool same;
				{
					std::scoped_lock guard(lock);
					same = pass < FlowPasses && cmPairFlows.pipelines[pass] == r.pso;
				}

				if (same && pass < FlowPasses - 1)
				{
					r.left = true;
					return;
				}
				// What was left out so far still has the pair's results in its buffers
				if (!same)
				{
					r.reuse = false;
					SetCmFailure(r, std::format("another pass {} than in the pair's first evaluation", pass));
					if (!r.failures->cmShare.exchange(true))
						Log::Error("Flow scaling: XeFG recorded another pass {} than in the pair's first evaluation, every "
							"generated frame runs the flow nets from now on", pass);
				}
			}
		}

		if (!r.blend.device || !CmSharp(r, stem, x, y, z))
			dispatch(r.list, x, y, z);
	}

	// XeFG writes the views of model 17's buffers right into the heap its passes read, in a pair's first evaluation for all of them
	using CreateSrvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*,
		D3D12_CPU_DESCRIPTOR_HANDLE);
	VtableHooks::Classes<1> deviceClasses;

	__declspec(noinline) void ViewSeen(Recording& r, ID3D12Resource* buffer, const D3D12_SHADER_RESOURCE_VIEW_DESC& desc,
		D3D12_CPU_DESCRIPTOR_HANDLE descriptor)
	{
		const auto& view = desc.Buffer;
		const uint64_t element = view.StructureByteStride ? view.StructureByteStride : view.Flags & D3D12_BUFFER_SRV_FLAG_RAW ? 4 : 0;
		if (element)
			r.blend.views->push_back({ descriptor.ptr, buffer->GetGPUVirtualAddress() + view.FirstElement * element, view.NumElements * element });
	}

	// Like the lists' hooks below: only a tail call for everyone else
	void STDMETHODCALLTYPE HookCreateSrv(ID3D12Device* device, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
		D3D12_CPU_DESCRIPTOR_HANDLE descriptor)
	{
		if (recording && recording->blend.device == device && resource && desc && desc->ViewDimension == D3D12_SRV_DIMENSION_BUFFER)
			ViewSeen(*recording, resource, *desc, descriptor);
		return reinterpret_cast<CreateSrvFn>(deviceClasses.Original(device, 0))(device, resource, desc, descriptor);
	}

	// The hooks below run for every list of the class, the game's and other mods' too. Unless XeFG records into it
	// they only tail call the original, so hooks behind them see their caller's return address and no frame of the
	// dll's. The recording's work is in functions of its own, which keep the hooks free of anything needing a frame

	__declspec(noinline) ID3D12PipelineState* SetPipelineStateSeen(ID3D12GraphicsCommandList* list,
		ID3D12PipelineState* pso)
	{
		auto r = On(list);
		if (r)
		{
            ++r->diagPsoBinds;
			r->pso = pso;
			r->splat = nullptr;
			std::scoped_lock guard(lock);
			auto it = shaders.find(pso);
			r->shader = it == shaders.end() ? nullptr : &it->second;
		}
		if (ownUpsample)
		{
			std::scoped_lock guard(lock);
			if (const auto it = shaders.find(pso); it != shaders.end() && it->second.own)
			{
				pso = it->second.own.Get();
				if (r)
					r->pso = pso;
			}
		}
		if (padSplat || (r && r->cm))
		{
			std::scoped_lock guard(splatLock);
			for (const auto& splat : splats)
			{
				if (splat.xefg.Get() != pso)
					continue;
				if (r)
				{
					r->splat = &splat;
					r->canQuarter = padSplat && splat.quarters;
					r->quarters = r->canQuarter && quarterSplat;
				}
				if (padSplat && splat.padded)
				{
					pso = r && r->quarters ? splat.quarters.Get() : splat.padded.Get();
					ran |= NetworkPort::RanSplat;
				}
				break;
			}
		}
		return pso;
	}

	void STDMETHODCALLTYPE HookSetPipelineState(ID3D12GraphicsCommandList* list, ID3D12PipelineState* pso)
	{
		if (On(list) || padSplat || ownUpsample)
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

	bool DispatchTailCompose(Recording& r, D3D12_GPU_DESCRIPTOR_HANDLE output, bool hudlessCompose = false, bool keepTailForClean = false, bool scrgbOutput = false, ID3D12Resource* destResource = nullptr)
	{
		auto& t = r.tail;
		if (t.pso) r.diagTailReason = !t.transition.Transition.pResource ? "no-tail-transition" :
            t.heap != r.activeHeap ? "different-heap" : r.args.size()<9 ? "compose-arguments" : "checking-scales";
        if (!t.pso || !t.transition.Transition.pResource || t.heap != r.activeHeap || r.args.size() < 9)
			return false;
		const auto scales = Descriptor(r, Srv, 6);
        r.diagTailReason = !scales.ptr ? "missing-scales" : "loading-ELF";
		if (!scales.ptr) return false;
		const auto hudlessDesc = hudlessCompose ? Descriptor(r, Srv, 8) : D3D12_GPU_DESCRIPTOR_HANDLE{};
		const auto backDesc = hudlessCompose ? Descriptor(r, Srv, 10) : D3D12_GPU_DESCRIPTOR_HANDLE{};
		D3D12_GPU_DESCRIPTOR_HANDLE hudBase{};
		UINT hudIndices[2] = {};
		auto& port = CurrentPort();
		const bool stillCompose = r.still && !hudlessCompose && port.stillUi &&
			(scrgbOutput ? port.mapTailStillScrgb.pso != nullptr : port.mapTailStill.pso != nullptr);
		auto& activeMapTail = hudlessCompose
			? (scrgbOutput ? port.mapTailHudlessScrgb : port.mapTailHudless)
			: stillCompose
				? (scrgbOutput ? port.mapTailStillScrgb : port.mapTailStill)
				: (scrgbOutput ? port.mapTailScrgb : port.mapTail);
		if (hudlessCompose)
		{
			const UINT inc = CurrentPort().increment;
			if (!r.mapped || !activeMapTail.pso || !hudlessDesc.ptr || !backDesc.ptr || inc != 32)
				return false;
			hudBase.ptr = std::min(hudlessDesc.ptr, backDesc.ptr);
			const UINT64 hOff = hudlessDesc.ptr - hudBase.ptr;
			const UINT64 bOff = backDesc.ptr - hudBase.ptr;
			if ((hOff % inc) || (bOff % inc) || hOff / inc >= 65536 || bOff / inc >= 65536)
				return false;
			hudIndices[0] = UINT(hOff / inc);
			hudIndices[1] = UINT(bOff / inc);
		}
		if (scrgbOutput && (!r.mapped || !activeMapTail.pso || (hudlessCompose && keepTailForClean)))
			return false;

		const bool qhd = t.words[0] == 1280;
#ifdef XEFG_LAYER_PROBE
		// Exercise the real fallback and preserve its tail as an independent reference.
		if ((qhd || t.cell) && GetEnvironmentVariableW(L"XEFG_REFERENCE_TAIL", nullptr, 0)) return false;
		const UINT auditKeepTail = LayerProbe::AuditTail();
#else
		constexpr UINT auditKeepTail = 0;
#endif
		if ((hudlessCompose || scrgbOutput) && auditKeepTail) return false;
		const bool runCentre = stillCompose && !scrgbOutput && CurrentPort().centreMade &&
			CurrentPort().acoCentreBlend.pso && CurrentPort().acoCentreBlend.root &&
			r.stillUi.centre.side && Descriptor(r, Srv, 0).ptr;
		const UINT fullKeepTail = ((keepTailForClean && !hudlessCompose) ? 1u : auditKeepTail);
		const UINT centreKeepTail = (runCentre && !hudlessCompose && !fullKeepTail) ? (1u << 17u) : 0u;
		const UINT keepTail = fullKeepTail | centreKeepTail |
			(r.mapped && r.quarters ? 2u : 0u) |
			(stillCompose ? ((r.stillUi.strength & 255u) << 8u) | (r.stillUi.overlay ? (1u << 16u) : 0u) : 0u);
		auto& pipe = (r.mapped && activeMapTail.pso) ? activeMapTail :
			t.cell ? CurrentPort().cellCompose[t.cell - cellTails] :
			r.pairProjection ? CurrentPort().pairTail :
			qhd ? CurrentPort().tailCompose1440 : CurrentPort().tailCompose;
		if (r.pairProjection && !r.mapped && (!pipe.pso || qhd)) return false;
		if (!pipe.pso)
		{
			ComPtr<ID3D12Device> device;
			if (FAILED(r.list->GetDevice(IID_PPV_ARGS(&device)))) return false;
			pipe = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT,
				t.cell ? t.cell->resource : qhd ? ID_ACO_TAIL_COMPOSE_1440 : ID_ACO_TAIL_COMPOSE, 128, 1);
			if (!pipe.pso) return false;
		}
		const bool useMapTail = r.mapped && activeMapTail.pso && CurrentPort().motionMap && Constants(r.stem, 6);
		setRootSignature(r.list, pipe.root.Get());
		setPipelineState(r.list, pipe.pso.Get());
		setTable(r.list, 0, useMapTail ? Descriptor(r.stem, Srv, 0) : D3D12_GPU_DESCRIPTOR_HANDLE{r.args[0].value});
		setTable(r.list, 1, {r.args[1].value});
		setTable(r.list, 2, output);
		setTable(r.list, 3, t.skip);
		setTable(r.list, 4, hudlessCompose ? hudBase : t.output);
		setTable(r.list, 5, scales);
		setTable(r.list, 6, {r.args[6].value});
		setTable(r.list, 7, {r.args[7].value});
		setConstants(r.list, 8, 6, t.addresses.data(), 0);
		const UINT layout[] = {t.words[2], keepTail};
		setConstants(r.list, 8, 2, layout, 6);
		if (useMapTail)
		{
			const auto* s = Constants(r.stem, 6);
			const UINT64 mapVa = CurrentPort().motionMap->GetGPUVirtualAddress();
			const float tVal = std::bit_cast<float>((*s)[50]);
			const float backVal = tVal / (1.0f - tVal);
			const UINT mw = (*s)[12], mh = (*s)[13];
			const UINT mapPlane = (mw + 2) * (mh + 2);
			const bool jitterMap = r.stem.shader && r.stem.shader->sdkElf == ID_ACO_FEATURE_JITTER;
			const float jScale = jitterMap ? (1.0f - tVal) : 0.0f;
			const float jDx = jitterMap ? (std::bit_cast<float>((*s)[24]) - std::bit_cast<float>((*s)[22])) * jScale : 0.0f;
			const float jDy = jitterMap ? (std::bit_cast<float>((*s)[25]) - std::bit_cast<float>((*s)[23])) * jScale : 0.0f;
			const UINT mapArgs[26] = {
				UINT(mapVa), UINT(mapVa >> 32),          // DW 8..9: motionMap
				(*s)[46], (*s)[47],                      // DW 10..11: flowWidth, flowScale
				(*s)[36], (*s)[37],                      // DW 12..13: flowSize
				(*s)[22], (*s)[23],                      // DW 14..15: cellOffset
				std::bit_cast<UINT>(backVal),            // DW 16: back
				mapPlane,                                // DW 17: mapPlane
				t.words[0], t.words[1],                  // DW 18..19: halfSize (width, height)
				(*s)[38], (*s)[39],                      // DW 20..21: flowOutput
				mw, mh,                                  // DW 22..23: vectorSize
				(*s)[26], (*s)[27],                      // DW 24..25: toOutput
				(*s)[10], (*s)[11],                      // DW 26..27: texel
				(*s)[42], (*s)[43],                      // DW 28..29: previousTexel
				(*s)[44], (*s)[45],                      // DW 30..31: nextTexel
				std::bit_cast<UINT>(jDx), std::bit_cast<UINT>(jDy), // DW 32..33: jitterDelta
			};
			setConstants(r.list, 8, 26, mapArgs, 8);
			if (hudlessCompose)
				setConstants(r.list, 8, 2, hudIndices, 34);
			else if (stillCompose)
			{
				const UINT64 stillVa = port.stillUi->GetGPUVirtualAddress();
				const UINT stillArgs[4] = {
					UINT(stillVa), UINT(stillVa >> 32),
					(*s)[50],
					port.stillBitmapAt,
				};
				setConstants(r.list, 8, 4, stillArgs, 34);
			}
		}
		r.diagTailReason = useMapTail ? (hudlessCompose
			? (scrgbOutput ? "fused-801-map-hudless-scrgb" : "fused-797-map-hudless")
			: stillCompose
				? (scrgbOutput ? "fused-813-map-still-scrgb" : "fused-812-map-still")
				: (scrgbOutput ? "fused-800-map-scrgb" : "fused-793-map")) : t.cell ? t.cell->reason : r.pairProjection ? "fused-785-pair" :
			qhd ? "fused-759-plain" : r.plainTailWidth ? "fused-758-plain" : "fused-758";
		if (stillCompose && useMapTail && r.stillWait)
			UavBarrier(r.list, port.stillUi.Get());
		// Edge workgroups clip all image stores to the exact half-resolution extent.
		dispatch(r.list, (t.words[0] + 15) / 16, (t.words[1] + 7) / 8, 1);
#ifdef XEFG_LAYER_PROBE
		LayerProbe::CaptureTail(r.list, t.transition.Transition.pResource, barrier);
#endif
		r.fused = true;
		barrier(r.list, 1, &t.transition);
		if (runCentre && useMapTail)
		{
			const auto* s = Constants(r.stem, 6);
			const auto& centre = r.stillUi.centre;
			const UINT64 mapVa = port.motionMap->GetGPUVirtualAddress();
			const UINT64 stillVa = port.stillUi->GetGPUVirtualAddress();
			const float tVal = std::bit_cast<float>((*s)[50]);
			const float backVal = tVal / (1.0f - tVal);
			const UINT mw = (*s)[12], mh = (*s)[13];
			const UINT mapPlane = (mw + 2) * (mh + 2);
			const bool jitterMap = r.stem.shader && r.stem.shader->sdkElf == ID_ACO_FEATURE_JITTER;
			const float jScale = jitterMap ? (1.0f - tVal) : 0.0f;
			const float jDx = jitterMap ? (std::bit_cast<float>((*s)[24]) - std::bit_cast<float>((*s)[22])) * jScale : 0.0f;
			const float jDy = jitterMap ? (std::bit_cast<float>((*s)[25]) - std::bit_cast<float>((*s)[23])) * jScale : 0.0f;
			const UINT centreArgs[34] = {
				UINT(mapVa), UINT(mapVa >> 32),          // DW 0..1: motionMap
				UINT(stillVa), UINT(stillVa >> 32),      // DW 2..3: still
				(*s)[8], (*s)[9],                        // DW 4..5: size
				centre.from[0], centre.from[1],          // DW 6..7: centreFrom
				mw, mh,                                  // DW 8..9: vectorSize
				(*s)[26], (*s)[27],                      // DW 10..11: toOutput
				(*s)[22], (*s)[23],                      // DW 12..13: cellOffset
				(*s)[36], (*s)[37],                      // DW 14..15: flowSize
				(*s)[38], (*s)[39],                      // DW 16..17: flowOutput
				(*s)[10], (*s)[11],                      // DW 18..19: texel
				std::bit_cast<UINT>(jDx), std::bit_cast<UINT>(jDy), // DW 20..21: jitterDelta
				centre.side,                             // DW 22: centreSide
				(*s)[46],                                // DW 23: flowWidth
				(*s)[47],                                // DW 24: flowScale
				std::bit_cast<UINT>(backVal),            // DW 25: back
				(*s)[50],                                // DW 26: time
				mapPlane,                                // DW 27: mapPlane
				(r.stillUi.overlay ? 1u : 0u) | (r.quarters ? 2u : 0u), // DW 28: flags
				0u, 0u, 0u, 0u, 0u,                      // DW 29..33: pad
			};
			UavBarrier(r.list, destResource);
			setRootSignature(r.list, port.acoCentreBlend.root.Get());
			setPipelineState(r.list, port.acoCentreBlend.pso.Get());
			setTable(r.list, 0, Descriptor(r.stem, Srv, 0));
			setTable(r.list, 1, {r.args[1].value});
			setTable(r.list, 2, output);
			setTable(r.list, 3, Descriptor(r, Srv, 0));
			setTable(r.list, 4, output);
			setTable(r.list, 5, scales);
			setTable(r.list, 6, {r.args[6].value});
			setTable(r.list, 7, {r.args[7].value});
			setConstants(r.list, 8, 34, centreArgs, 0);
			dispatch(r.list, centre.side / 16, centre.side / 16, 1);
		}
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
		const bool plain = (id == ID_ACO_COMPOSE || (id == ID_ACO_COMPOSE_8BIT && r.mapped)) && r.plainTailWidth && r.tail.pso;
		const bool compose = id == ID_ACO_COMPOSE_CAMERA || id == ID_ACO_COMPOSE || id == ID_ACO_COMPOSE_8BIT;
		const auto* words = compose ? Constants(r) : nullptr;
		// This SDK variant uses the same composition for modes 0 and 1. Other modes read HUD textures.
		const auto* fusionScope = DirectOutput::Scope::current;
		const UINT fullWidth = plain ? r.plainTailWidth : 3840;
		const UINT fullHeight = plain && r.plainTailHeight ? r.plainTailHeight :
			plain && r.tail.cell ? r.tail.cell->height : fullWidth == 2560 ? 1440 : 2160;
		const bool full = (id == ID_ACO_COMPOSE_CAMERA || plain) && words && words->size() == 18 &&
			x == (fullWidth + 7) / 8 && y == (fullHeight + 7) / 8 && z == 1 &&
			(*words)[12] == fullWidth && (*words)[13] == fullHeight && ((*words)[14] <= 1 || (r.mapped && (*words)[14] == 4)) && (*words)[15] == 0 &&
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
		const auto* mapFeat = (!NativeAco::ReducedSet() && r.nativeImages &&
			(id == ID_ACO_FEATURE_HUDLESS_SDK_ROUNDING || id == ID_ACO_FEATURE_FORWARD_SDK_ROUNDING ||
			 id == ID_ACO_FEATURE_JITTER_SDK_ROUNDING || id == ID_ACO_FEATURE_8BIT || id == ID_ACO_FEATURE_FORWARD_8BIT) && z == 1) ? Constants(r, 6) : nullptr;
		const bool pairEligible = fullFrame && fusionScope && fusionScope->pairProjection && r.plainTailWidth == 3840 &&
			r.shader->sdkElf == ID_ACO_FEATURE && (*featureConstants)[48] == 0 &&
			!(*featureConstants)[0] && !(*featureConstants)[1] && !(*featureConstants)[4] && !(*featureConstants)[5] &&
			!(*featureConstants)[34] && !(*featureConstants)[35] &&
			(*featureConstants)[12] == 2560 && (*featureConstants)[13] == 1440 &&
			(*featureConstants)[16] == 2560 && (*featureConstants)[17] == 1440;
		const bool mapEligible = fusionScope && fusionScope->motionMap && r.plainTailWidth &&
			(r.shader->sdkElf == ID_ACO_FEATURE || r.shader->sdkElf == ID_ACO_FEATURE_FORWARD ||
			 r.shader->sdkElf == ID_ACO_FEATURE_JITTER || r.shader->sdkElf == ID_ACO_FEATURE_8BIT ||
			 r.shader->sdkElf == ID_ACO_FEATURE_FORWARD_8BIT) &&
			mapFeat && mapFeat->size() == 51 && (*mapFeat)[48] <= 1 &&
			!(*mapFeat)[0] && !(*mapFeat)[1] && !(*mapFeat)[4] && !(*mapFeat)[5] &&
			!(*mapFeat)[34] && !(*mapFeat)[35] &&
			(*mapFeat)[8] == r.plainTailWidth && (*mapFeat)[38] == r.plainTailWidth &&
			(*mapFeat)[12] == (*mapFeat)[16] && (*mapFeat)[13] == (*mapFeat)[17];
		if (pairEligible || mapEligible)
		{
			if (!std::exchange(port.triedPair, true))
			{
				ComPtr<ID3D12Device> device;
				if (SUCCEEDED(r.list->GetDevice(IID_PPV_ARGS(&device))) && Prepare(device.Get()))
				{
					port.pairCompose = NativeAco::Import(device.Get(), 0, ID_ACO_COMPOSE_PAIR, 8, 8);
					port.pairTail = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_PAIR, 128, 1);
					port.pairFeature = NativeAco::Import(device.Get(), 0, ID_ACO_FEATURE_PAIR, 16, 8);
					port.mapTail = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_MAP, 128, 1);
					port.mapTailHudless = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_MAP_HUDLESS, 128, 1);
					port.mapTailScrgb = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_MAP_SCRGB, 128, 1);
					port.mapTailHudlessScrgb = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_MAP_HUDLESS_SCRGB, 128, 1);
					port.mapTailStill = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_MAP_STILL, 128, 1);
					port.mapTailStillScrgb = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_MAP_STILL_SCRGB, 128, 1);
					port.acoCentreBlend = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_CENTRE_BLEND, 64, 1);
					port.acoStillUiGrown = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_STILL_UI_GROWN, 64, 1);
					port.acoStillUiDetect = NativeAco::Import(device.Get(), 0, ID_ACO_STILL_UI_DETECT, 8, 8);
					port.acoPanelsDetect = NativeAco::Import(device.Get(), 0, ID_ACO_PANELS_DETECT, 8, 8);
					port.acoStillUiKnown = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_STILL_UI_KNOWN, 64, 1);
					port.acoPanelsFound = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_PANELS_FOUND, 64, 1);
					port.acoMotionMap = NativeAco::Import(device.Get(), 0, ID_ACO_MOTION_MAP_NOEDGE, 16, 16);
					port.acoMotionMapForward = NativeAco::Import(device.Get(), 0, ID_ACO_MOTION_MAP_NOEDGE_FORWARD, 16, 16);
					port.acoMotionMapJitter = NativeAco::Import(device.Get(), 0, ID_ACO_MOTION_MAP_NOEDGE_JITTER, 16, 16);
					port.acoStemMap = NativeAco::Import(device.Get(), 0, ID_ACO_STEM_MAP_WHOLE, 8, 16);
					port.acoStemMapPq = NativeAco::Import(device.Get(), 0, ID_ACO_STEM_MAP_WHOLE_PQ, 8, 16);
					port.acoStemMapJitter = NativeAco::Import(device.Get(), 0, ID_ACO_STEM_MAP_WHOLE_JITTER, 8, 16);
					port.acoStemMapPqJitter = NativeAco::Import(device.Get(), 0, ID_ACO_STEM_MAP_WHOLE_PQ_JITTER, 8, 16);
				}
			}
			r.pairProjection = pairEligible && port.pairCompose.pso && port.pairTail.pso && port.pairTail.root && port.pairFeature.pso;
			static const bool acoMotionMapEnabled = [] {
				char buf[8]{};
				return !GetEnvironmentVariableA("XEFG_ACO_MAP", buf, sizeof(buf)) || atoi(buf) != 0;
			}();
			const bool usePq = mapEligible && (*mapFeat)[48] == 1;
			const bool forwardMap = mapEligible && (r.shader->sdkElf == ID_ACO_FEATURE_FORWARD || r.shader->sdkElf == ID_ACO_FEATURE_FORWARD_8BIT);
			const bool jitterMap = mapEligible && r.shader->sdkElf == ID_ACO_FEATURE_JITTER;
			const auto& mapPipe = forwardMap ? port.acoMotionMapForward : jitterMap ? port.acoMotionMapJitter : port.acoMotionMap;
			const auto& stemPipe = jitterMap ? (usePq ? port.acoStemMapPqJitter : port.acoStemMapJitter)
				: (usePq ? port.acoStemMapPq : port.acoStemMap);
			if (mapEligible && acoMotionMapEnabled &&
				port.mapTail.pso && port.mapTail.root && mapPipe.pso && stemPipe.pso &&
				WholeFrames(*mapFeat))
			{
				const float tVal = std::bit_cast<float>((*mapFeat)[50]);
				if (tVal > 0.0f && tVal < 1.0f)
				{
					const auto flowDesc = Descriptor(r, Srv, 0);
					const UINT mw = (*mapFeat)[12], mh = (*mapFeat)[13];
					const UINT64 mapBytes = UINT64(mw + 2) * (mh + 2) * (r.quarters ? 24 : 16);
					UINT b6Param = UINT_MAX;
					for (UINT i = 0; i < r.shader->params.size(); i++)
					{
						const auto& p = r.shader->params[i];
						if (p.type == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS && p.reg == 6 && p.space == 0)
						{
							b6Param = i;
							break;
						}
					}
					if (flowDesc.ptr && b6Param != UINT_MAX)
					{
						if (!port.motionMap || port.motionMap->GetDesc().Width < mapBytes)
						{
							Retire(port.motionMap);
							port.motionMap = CreateBuffer(mapBytes);
						}
						if (port.motionMap)
						{
							static int loggedMapQuarters = -1;
							if (std::exchange(loggedMapQuarters, r.quarters ? 1 : 0) != (r.quarters ? 1 : 0))
								Log::Info("Full Native ACO MotionMap active ({}x{} out, {}x{} mv, pq={}, fwd={}, jitter={}, quarters={}, b6={})",
									(*mapFeat)[38], (*mapFeat)[39], mw, mh, usePq ? 1 : 0, forwardMap ? 1 : 0, jitterMap ? 1 : 0, r.quarters ? 1 : 0, b6Param);
							r.stem = { r.shader, r.rootSignature, r.pso, r.args, { x, y, z } };
							if (r.stillUi.first)
								port.stillMade = port.centreMade = false;
							bool still = r.stillUi.on && port.mapTailStill.pso && port.mapTailStill.root &&
								port.acoStillUiGrown.pso && port.acoStillUiGrown.root;
							ComPtr<ID3D12Device> stillDevice;
							const D3D12_GPU_DESCRIPTOR_HANDLE stillInputs[] = {
								Descriptor(r.stem, Srv, 2), Descriptor(r.stem, Srv, 3), Descriptor(r.stem, Srv, 4)
							};
							const uint32_t outW = (*mapFeat)[8], outH = (*mapFeat)[9];
							const uint32_t side = NetworkPort::CentreSide(outW, outH);
							const uint32_t columns = (outW + 15) / 16, rows = (outH + 15) / 16;
							const uint32_t bitmapCols = (columns + 7) / 8, bitmapRows = ((rows + 7) / 8) * 2;
							const uint64_t baseWords = uint64_t(columns) * rows * 20 +
								uint64_t((outW + 3) / 4) * ((outH + 3) / 4) * 8 +
								uint64_t(side / 8) * (side / 8) * 6 + uint64_t(side) * side * 2;
							const uint32_t bitmapAt = uint32_t((baseWords + 3) & ~3ull);
							const bool acoDetectReady = port.acoStillUiDetect.pso && port.acoPanelsDetect.pso &&
								port.acoStillUiKnown.pso && port.acoStillUiKnown.root &&
								port.acoPanelsFound.pso && port.acoPanelsFound.root;
							if (still)
							{
								still = SUCCEEDED(r.list->GetDevice(IID_PPV_ARGS(&stillDevice))) &&
									stillInputs[0].ptr && stillInputs[1].ptr && stillInputs[2].ptr &&
									(acoDetectReady || Ready(stillDevice.Get(), { B(XeFGStillUi), B(XeFGStillUiKnown),
										B(XeFGPanels), B(XeFGPanelsFound) }, "Cleaner UI") == Result::Done);
								const uint64_t stillBytes = (uint64_t(bitmapAt) + uint64_t(bitmapCols) * bitmapRows) * 4;
								if (still && (!port.stillUi || port.stillSize[0] != outW || port.stillSize[1] != outH ||
									port.stillUi->GetDesc().Width < stillBytes))
								{
									Retire(port.stillUi);
									port.stillUi = CreateBuffer(stillBytes);
									port.stillSize[0] = outW, port.stillSize[1] = outH;
									port.stillMade = port.centreMade = false;
									still = port.stillUi != nullptr;
								}
								if (still)
									port.stillBitmapAt = bitmapAt;
							}
							const bool runStill = still && !std::exchange(port.stillMade, true);
							r.stillWait = runStill;
							const UINT64 mapAddr = port.motionMap->GetGPUVirtualAddress();
							const uint32_t addrWords[2] = { uint32_t(mapAddr), uint32_t(mapAddr >> 32) };
							r.sharperEdge = Plugin::options.sharperEdge;
							const uint32_t sameSizeWord = (*mapFeat)[49] | (r.quarters ? 2u : 0u) | (r.sharperEdge ? 4u : 0u);
							setConstants(r.list, b6Param, 2, addrWords, 14);
							setConstants(r.list, b6Param, 1, &sameSizeWord, 49);
							setPipelineState(r.list, mapPipe.pso.Get());
							dispatch(r.list, (mw + 2 + 15) / 16, (mh + 2 + 15) / 16, 1);
							UavBarrier(r.list, port.motionMap.Get());
							setPipelineState(r.list, stemPipe.pso.Get());
							dispatch(r.list, x, y, z);
							if (runStill)
							{
								// Launch Cleaner UI detection after acoStemMap so the StemMap -> U-Net critical path is
								// never stalled; targeted port.stillUi UAV barriers allow overlap with StemMap and U-Net.
								const UINT64 stillVa = port.stillUi->GetGPUVirtualAddress();
								const uint32_t stillAddrWords[2] = { uint32_t(stillVa), uint32_t(stillVa >> 32) };
								const uint32_t stillSameSizeWord = sameSizeWord |
									(r.stillUi.strength << 8) | ((port.stillTurn ^ 1) << 17);
								const uint32_t panelColumns = (outW + 3) / 4, panelRows = (outH + 3) / 4;
								Timing::Enter(r.list, Timing::StillUi);
								if (acoDetectReady)
								{
									// Reuse the already-bound 783 stem root signature and descriptor tables (0 root-sig switches).
									setConstants(r.list, b6Param, 2, stillAddrWords, 14);
									setConstants(r.list, b6Param, 1, &stillSameSizeWord, 49);
									setPipelineState(r.list, port.acoStillUiDetect.pso.Get());
									dispatch(r.list, (columns + 1) / 2, rows, 1);
									setPipelineState(r.list, port.acoPanelsDetect.pso.Get());
									dispatch(r.list, (panelColumns + 15) / 16, (panelRows + 7) / 8, 1);
								}
								else
								{
									auto stillConsts = *mapFeat;
									stillConsts[49] = stillSameSizeWord;
									UsePass(r.list, K(XeFGStillUi));
									setConstants(r.list, 0, 51, stillConsts.data(), 0);
									for (UINT i = 0; i < std::size(stillInputs); i++)
										setTable(r.list, 1 + i, stillInputs[i]);
									setUav(r.list, 1 + UINT(std::size(stillInputs)), stillVa);
									dispatch(r.list, (columns + 1) / 2, rows, 1);

									UsePass(r.list, K(XeFGPanels));
									setConstants(r.list, 0, 51, stillConsts.data(), 0);
									for (UINT i = 0; i < std::size(stillInputs); i++)
										setTable(r.list, 1 + i, stillInputs[i]);
									setUav(r.list, 1 + UINT(std::size(stillInputs)), stillVa);
									dispatch(r.list, (panelColumns + 15) / 16, (panelRows + 7) / 8, 1);
								}

								const auto& centre = r.stillUi.centre;
								const uint32_t square[] = { outW, outH, centre.from[0], centre.from[1], side, centre.format };
								if (centre.older && centre.newer && centre.side == side &&
									port.acoCentreBlend.pso && port.acoCentreBlend.root &&
									Ready(stillDevice.Get(), { B(XeFGCentre), B(XeFGCentreSums), B(XeFGCentreMoves) }, "Cleaner UI's middle") == Result::Done)
								{
									UsePass(r.list, K(XeFGCentre));
									setConstants(r.list, 0, UINT(std::size(square)), square, 0);
									setTable(r.list, 1, stillInputs[0]);
									setTable(r.list, 2, stillInputs[1]);
									setSrv(r.list, 3, centre.older->GetGPUVirtualAddress());
									setSrv(r.list, 4, centre.newer->GetGPUVirtualAddress());
									setUav(r.list, 5, stillVa);
									dispatch(r.list, side / 8, side / 8, 1);
									port.centreMade = true;
								}

								const uint32_t nextTurn = (port.stillTurn ^= 1);
								const UINT stillPassArgs[8] = {
									UINT(stillVa), UINT(stillVa >> 32),
									outW | (outH << 16),
									nextTurn,
									bitmapAt,
									0u, 0u, 0u,
								};
								UavBarrier(r.list, port.stillUi.Get());
								if (acoDetectReady)
								{
									setRootSignature(r.list, port.acoPanelsFound.root.Get());
									setConstants(r.list, 8, 8, stillPassArgs, 0);
									setPipelineState(r.list, port.acoPanelsFound.pso.Get());
									dispatch(r.list, (panelColumns + 15) / 16, (panelRows + 7) / 8, 1);
									setPipelineState(r.list, port.acoStillUiKnown.pso.Get());
									dispatch(r.list, (columns + 7) / 8, (rows + 7) / 8, 1);
								}
								else
								{
									const uint32_t known[] = { outW, outH, nextTurn };
									UsePass(r.list, K(XeFGPanelsFound));
									setConstants(r.list, 0, 3, known, 0);
									setUav(r.list, 1, stillVa);
									dispatch(r.list, (panelColumns + 15) / 16, (panelRows + 7) / 8, 1);

									UsePass(r.list, K(XeFGStillUiKnown));
									setConstants(r.list, 0, 3, known, 0);
									setUav(r.list, 1, stillVa);
									dispatch(r.list, (columns + 7) / 8, (rows + 7) / 8, 1);
								}

								if (port.centreMade)
								{
									UsePass(r.list, K(XeFGCentreSums));
									setConstants(r.list, 0, UINT(std::size(square)), square, 0);
									setUav(r.list, 1, stillVa);
									dispatch(r.list, (side / 8 + 7) / 8, (side / 8 + 7) / 8, 1);
								}

								UavBarrier(r.list, port.stillUi.Get());
								if (!acoDetectReady || port.centreMade)
								{
									setRootSignature(r.list, port.acoStillUiGrown.root.Get());
									setConstants(r.list, 8, 8, stillPassArgs, 0);
								}
								setPipelineState(r.list, port.acoStillUiGrown.pso.Get());
								dispatch(r.list, (columns + 7) / 8, (rows + 7) / 8, 1);

								if (port.centreMade)
								{
									UsePass(r.list, K(XeFGCentreMoves));
									setConstants(r.list, 0, UINT(std::size(square)), square, 0);
									setUav(r.list, 1, stillVa);
									dispatch(r.list, (side / 8 + 7) / 8, (side / 8 + 7) / 8, 1);
								}
								// Final stillUi UAV barrier is deferred to DispatchTailCompose (overlaps StillUiGrown/CentreMoves with U-Net).
								Apply(r.list, r.rootSignature, r.pso, r.args);
							}
							else
							{
								setPipelineState(r.list, r.pso);
							}
							if (still)
							{
								r.still = true;
								ran |= NetworkPort::RanClean;
								Plugin::cleanUiRan = true;
							}
							r.mapped = true;
							quartersUsable = r.canQuarter;
							ran |= NetworkPort::RanMap | (r.quarters ? NetworkPort::RanQuarters : 0);
							r.recordedFeature = true;
							return;
						}
					}
				}
			}
		}
		if (id == ID_ACO_FEATURE_FORWARD_8BIT)
		{
			dispatch(r.list, x, y, z);
			r.recordedFeature = true;
			return;
		}
		auto& pipeline = r.pairProjection && fullFrame ? port.pairFeature.pso :
			r.pairProjection && id == ID_ACO_COMPOSE ? port.pairCompose.pso :
			fullFrame ? port.fullFrameFeature : wide ? port.wideFeature : full && !plain ? port.fullCameraCompose : port.sdkImages[id - ID_ACO_LUMA];
		const bool tallFeature = id == ID_ACO_FEATURE_8BIT || id == ID_ACO_FEATURE_FORWARD_SDK_ROUNDING ||
			id == ID_ACO_FEATURE_JITTER_SDK_ROUNDING || id == ID_ACO_FEATURE_HUDLESS_SDK_ROUNDING;
		if (tallFeature || id == ID_ACO_FEATURE_CAMERA)
			quartersUsable = false;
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
		const bool scrgbTarget = target && output.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
		const bool hudlessCompose = words && (*words)[14] == 4;
		const bool allowScrgbDirect = scrgbTarget && full && r.mapped &&
			(hudlessCompose ? port.mapTailHudlessScrgb.pso != nullptr
			 : r.still ? port.mapTailStillScrgb.pso != nullptr
			 : port.mapTailScrgb.pso != nullptr);
		const auto view = (finalPass && (!scrgbTarget || allowScrgbDirect)) ? OutputView(r, target) : D3D12_GPU_DESCRIPTOR_HANDLE{};
		D3D12_RESOURCE_BARRIER order{D3D12_RESOURCE_BARRIER_TYPE_UAV};
		order.UAV.pResource = target;
		if (view.ptr)
			barrier(r.list, 1, &order);
		const D3D12_GPU_DESCRIPTOR_HANDLE fallbackOutput =
			r.args.size() > 2 ? D3D12_GPU_DESCRIPTOR_HANDLE{r.args[2].value} : D3D12_GPU_DESCRIPTOR_HANDLE{};
		const D3D12_GPU_DESCRIPTOR_HANDLE targetOutput = view.ptr ? view : fallbackOutput;
		const bool scrgbDirectDispatch = scrgbTarget && view.ptr != 0;
		const bool dispatchedFused = full && DispatchTailCompose(r, targetOutput, hudlessCompose, false, scrgbDirectDispatch, view.ptr ? target : nullptr);
		if (dispatchedFused && r.mapped)
			ran |= NetworkPort::RanSharp;
		if (!dispatchedFused)
		{
			if (r.tail.pso) FinishTail(r, "combined-dispatch-declined");
			if (view.ptr && !scrgbTarget) setTable(r.list, 2, view);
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
			if (!scrgbTarget || dispatchedFused) {
				scope->written = true;
				static std::once_flag once;
				std::call_once(once, []{ Log::Info("Direct final UAV active"); });
			}
		}
		setPipelineState(r.list, r.pso);
	}

	// The producer marks four identical RGB samples in the spare alpha of u3.
	// The matching ACO consumer also decodes a one-third mark when both camera samples match t3/t4.
	void ImagePass(Recording& r, UINT x, UINT y, UINT z)
	{
		const bool sdkMotionFeature = r.shader->sdkElf == ID_ACO_FEATURE_FORWARD || r.shader->sdkElf == ID_ACO_FEATURE_JITTER;
		const bool eightBitFeature = r.shader->sdkElf == ID_ACO_FEATURE_8BIT || r.shader->sdkElf == ID_ACO_FEATURE_FORWARD_8BIT;
        const bool feature = r.shader->layer == Layer::FeaturePack || sdkMotionFeature || eightBitFeature;
		if (feature)
		{
			r.pairProjection = false;
			r.mapped = false;
			r.still = false;
			r.stillWait = false;
			r.markedWidth = 0;
			r.plainTailWidth = 0;
			r.plainTailHeight = 0;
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
			const auto* activeScope = DirectOutput::Scope::current;
			const bool allowAnyScale = activeScope && activeScope->motionMap;
			if (r.nativeImages && (r.shader->sdkElf == ID_ACO_FEATURE || (allowAnyScale && sdkMotionFeature)) &&
				r.colorMark == NetworkPort::ColorMark::WithCamera && c.size() == 51 &&
				alignedBase && x == 160 && y == 45 && c[8] == 2560 && c[9] == 1440 &&
				!c[0] && !c[1] && !c[4] && !c[5] &&
				((c[12] == 1706 && c[13] == 960 && c[16] == 1706 && c[17] == 960) ||
				 (allowAnyScale && c[12] > 0 && c[13] > 0 && c[12] < 2560 && c[13] < 1440 && c[12] == c[16] && c[13] == c[17])) &&
				c[28] == 1280 && c[29] == 720 && c[30] >= 1280 && c[31] >= 720 &&
				c[36] == 640 && c[37] == 360 && c[38] == 2560 && c[39] == 1440 &&
				c[46] >= 640 && c[48] <= 1)
			{
				r.plainTailWidth = 2560;
				r.plainTailHeight = 1440;
			}
			if (activeScope && (activeScope->cellTailWidth || allowAnyScale) && r.nativeImages &&
				(r.shader->sdkElf == ID_ACO_FEATURE || (allowAnyScale && sdkMotionFeature)) &&
				r.colorMark == NetworkPort::ColorMark::WithCamera && c.size() == 51 && alignedBase &&
				!c[0] && !c[1] && !c[4] && !c[5] && c[48] <= 1)
			{
				for (const auto& spec : cellTails)
				{
					const UINT w = spec.width, h = spec.height;
					const bool scaleMatch = (c[12] == spec.renderWidth && c[13] == spec.renderHeight &&
						c[16] == spec.renderWidth && c[17] == spec.renderHeight) ||
						(allowAnyScale && c[12] > 0 && c[13] > 0 && c[12] < w && c[13] < h && c[12] == c[16] && c[13] == c[17]);
					if ((activeScope->cellTailWidth == w || allowAnyScale) && x == (w + 15) / 16 && y == (h + 31) / 32 &&
						c[8] == w && c[9] == h && scaleMatch &&
						c[28] == w / 2 && c[29] == h / 2 && c[30] >= w / 2 && c[31] >= h / 2 &&
						c[36] == w / 4 && c[37] == ((h / 4 + 3) & ~3u) && c[38] == w && c[39] == h && c[46] >= w / 4)
					{
						r.plainTailWidth = w;
						r.plainTailHeight = h;
					}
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
			{
				r.plainTailWidth = 3840;
				r.plainTailHeight = 2160;
			}
			if (allowAnyScale && !r.plainTailWidth && r.nativeImages &&
				(r.shader->sdkElf == ID_ACO_FEATURE || sdkMotionFeature || eightBitFeature) &&
				c.size() == 51 && alignedBase && !c[0] && !c[1] && !c[4] && !c[5] && c[48] <= 1)
			{
				const UINT mw = c[38], mh = c[39];
				if (mw >= 1280 && mh >= 720 && (mw & 1) == 0 && (mh & 1) == 0 &&
					x == (mw + 15) / 16 && y == (mh + 31) / 32 &&
					c[8] == mw && c[9] == mh &&
					c[12] > 0 && c[13] > 0 && c[12] < mw && c[13] < mh && c[12] == c[16] && c[13] == c[17] &&
					c[28] == mw / 2 && c[29] == mh / 2 && c[30] >= mw / 2 && c[31] >= mh / 2 &&
					c[36] == mw / 4 && c[37] >= mh / 4 && c[37] <= ((mh / 4 + 3) & ~3u) && c[46] >= mw / 4)
				{
					r.plainTailWidth = mw;
					r.plainTailHeight = mh;
				}
			}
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

	Timing::Pass PassOf(const Recording& r)
	{
		if (r.splat)
			return Timing::Splat;
		if (!r.shader || r.shader->layer == Layer::FlowUp)
			return Timing::Rest;
		const Layer layer = r.shader->layer;
		return layer <= Layer::RefineHead ? Timing::FlowNets : layer < Layer::FlowUp ? Timing::UNet
			: layer == Layer::Blend || layer == Layer::Compose
#ifdef XEFG_NATIVE_ACO
			|| r.shader->sdkElf == ID_ACO_COMPOSE_8BIT
#endif
			? Timing::Blend : Timing::Stem;
	}

	__declspec(noinline) void DispatchSeen(ID3D12GraphicsCommandList* list, Recording* r, UINT x, UINT y, UINT z)
	{
		auto& port = CurrentPort();
		if (r->cm)
			return CmDispatch(*r, x, y, z);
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
		if (r->tail.pso && (!r->shader || (r->shader->layer != Layer::Compose
#ifdef XEFG_NATIVE_ACO
			&& r->shader->sdkElf != ID_ACO_COMPOSE_8BIT
#endif
			)))
			FinishTail(*r, "other-dispatch");
		if (Shared(*r, x, y, z))
			return;
		Retime(*r);
		// Also for one that is only captured: its part's kernels are recorded at the last one
		Timing::Enter(list, PassOf(*r));

		if (r->sharp && (!r->nativeImages || r->stillUi.on) && r->shader && r->captured.empty())
		{
			const Layer layer = r->shader->layer;
			const bool isStem = IsStemShader(*r->shader);
			const bool isBlend = layer == Layer::Blend || layer == Layer::Compose
#ifdef XEFG_NATIVE_ACO
				|| r->shader->sdkElf == ID_ACO_COMPOSE_8BIT
#endif
				;
			if (isStem)
			{
				r->stem = { r->shader, r->rootSignature, r->pso, r->args, { x, y, z } };
				{
					std::scoped_lock guard(lock);
					r->mapped = RecordStem(*r) == Result::Done;
				}
				quartersUsable = r->mapped && r->canQuarter;
				if (r->mapped)
					ran |= NetworkPort::RanMap | (r->quarters ? NetworkPort::RanQuarters : 0) | (r->grouped ? NetworkPort::RanGrouped : 0);
				if (!r->mapped)
					return dispatch(list, x, y, z);
				// XeFG's state as it left it
				return Apply(list, r->rootSignature, r->pso, r->args);
			}
			else if (isBlend)
			{
				Result result;
				bool lines = false;
				{
					const Capture blend{ r->shader, r->rootSignature, r->pso, r->args, { x, y, z } };
					const auto* words = Constants(blend);
					std::scoped_lock guard(lock);
					lines = words && words->size() > 15 && (*words)[15] != 0;
					result = RecordBlend(*r, blend);
					if (r->stem.shader)
						r->stem.shader->blended = (result == Result::Done || result == Result::Refused) && !lines;
				}
				// XeFG's debug lines are only in its own blend
				if (result == Result::Mismatch && !lines)
				{
					static bool logged = false;
					if (!std::exchange(logged, true))
						Log::Warn("Sharp blend: XeFG's passes weren't as expected, XeFG's own blend runs");
				}
				if (result != Result::Done)
					dispatch(list, x, y, z);
				else
				{
					Apply(list, r->rootSignature, r->pso, r->args);
					ran |= NetworkPort::RanSharp;
				}
				r->blended = true;
				return;
			}
		}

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
				// XeFG's forward/inverted-depth scatter and our padded/quarters replacements share its original root signature.
				WORD scatter = 0;
				bool padded = false;
				{
					std::scoped_lock guard(splatLock);
					for (const auto& splat : splats)
						if (splat.xefg.Get() == r->pso) {
							r->canQuarter = padSplat && !NativeAco::ReducedSet() && splat.nativeQuartersElf != 0;
							r->quarters = r->canQuarter && quarterSplat;
							if (r->quarters) {
								scatter = splat.nativeQuartersElf;
								padded = true;
							} else if (padSplat && splat.padded && splat.nativePaddedElf) {
								scatter = splat.nativePaddedElf;
								padded = true;
							} else {
								scatter = splat.nativeElf;
							}
							break;
						}
				}
				if (scatter)
				{
					// Classified by the SDK scatter PSO registry, not the layer registry.
					--r->diagUnknown;
					if (padded)
						ran |= NetworkPort::RanSplat;
					return NativeImagePass(*r, scatter, x, y, z);
				}
				r->failed = true;
				Log::Error("Unidentified compute dispatch on the native image path");
				return;
			}
			if (r->shader->sdkElf == ID_ACO_FEATURE_FORWARD || r->shader->sdkElf == ID_ACO_FEATURE_JITTER ||
				r->shader->sdkElf == ID_ACO_FEATURE_8BIT || r->shader->sdkElf == ID_ACO_FEATURE_FORWARD_8BIT)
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
					auto& port = CurrentPort();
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
		if (!r->shader || r->shader->layer >= Layer::FlowUp || (!r->strict && (r->without & 1u << PartOf(r->shader->layer))) ||
			!Ports(r->path, PartOf(r->shader->layer)))
			return dispatch(list, x, y, z);

		r->captured.push_back({ r->shader, r->rootSignature, r->pso, r->args, { x, y, z } });
		// The last dispatch of a part: a head, or the U-Net's second 35852
		const Layer layer = r->shader->layer;
		const bool unet = layer == Layer::UNet9 && r->captured.size() == UNetLayers;
		if (layer != Layer::CoarseHead && layer != Layer::RefineHead && !unet)
			return;

		auto result = Result::Mismatch;
		const uint32_t bit = 1u << PartOf(layer);
		{
			std::scoped_lock guard(lock);
			auto& port = CurrentPort();
			try
			{
				result = layer == Layer::CoarseHead ? IsPart(r->captured, Layer::CoarseIn) ? RecordCoarse(*r) : Result::Mismatch :
					layer == Layer::RefineHead ? IsPart(r->captured, Layer::RefineIn) ? RecordRefine(*r) : Result::Mismatch :
					IsUNet(r->captured) ? RecordUNet(*r) : Result::Mismatch;
			}
			catch (const MissingNativeKernel&)
			{
				result = Result::Mismatch;
			}
			port.starved = result == Result::NoMemory ? port.starved | bit : port.starved & ~bit;
			if (result == Result::Done && Early(*r))
				ran |= NetworkPort::RanEarly;
		}

		partPorted[PartOf(layer)] = result == Result::Done;
		if (result == Result::Mismatch || (r->strict && result != Result::Done))
		{
			Fail(*r, PartOf(layer));
			return;
		}
		if (result != Result::Done)
		{
			// XeFG's own shaders run meanwhile, or until its next context
			Replay(*r);
			if (result == Result::Refused)
				r->failures->refused |= bit;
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
		static constexpr VtableHooks::Classes<Methods>::Hooks hooks{
			{ "SetPipelineState", &HookSetPipelineState }, { "SetComputeRootSignature", &HookSetRootSignature },
			{ "SetComputeRootDescriptorTable", &HookSetTable }, { "SetComputeRoot32BitConstant", &HookSetConstant },
			{ "SetComputeRoot32BitConstants", &HookSetConstants }, { "SetComputeRootConstantBufferView", &HookSetCbv },
			{ "SetComputeRootShaderResourceView", &HookSetSrv }, { "SetComputeRootUnorderedAccessView", &HookSetUav },
			{ "Dispatch", &HookDispatch }, { "SetDescriptorHeaps", &HookSetHeaps },
			{ "ClearUnorderedAccessViewUint", &HookClearUint },
			{ "CopyResource", &ObserveFullCopy }, { "ExecuteIndirect", &ObserveIndirect }, { "ExecuteBundle", &ObserveBundle },
		};
		const size_t count = listClasses.Size();
		if (!listClasses.Hook(list, D3D12Vtables::GraphicsCommandListMethods, hooks))
		{
			if (!off.exchange(true))
				Log::Warn("Network port: XeFG records into a command list class that can't be hooked ({} are), not ported", count);
		}
		else
		{
			BarrierHook::Install(list);
			if (count > 0 && listClasses.Size() > count)
				Log::Info("Network port: XeFG records into another command list class ({} so far)", listClasses.Size());
		}
	}

	// 0 in an environment variable of the dll's turns something off for good
	bool TurnedOff(const char* variable, const char* what)
	{
		const bool zero = Settings::Off(variable);
		if (zero)
			Log::Info("{} (DLSSG_TO_XEFG_{}=0)", what, variable);
		return zero;
	}

	bool OwnFlowTime()
	{
		static const bool own = TurnedOff("FLOW_TIME", "Interpolation time: XeFG's flow nets get the frame's time");
		return own;
	}

	// Until End, XeFG's splat on list is the dll's
	void PadSplat(ID3D12GraphicsCommandList* list)
	{
		static const bool own = TurnedOff("PADDED_SPLAT", "Half-res motion vectors: XeFG's own splat");
		if (own || !list)
			return;

		Hook(list);
		padSplat = true;
	}

	// Until End, XeFG's flow upsample on list is its own shader. Its pipeline is created at the first call
	void OwnUpsample(ID3D12GraphicsCommandList* list)
	{
		if (!list)
			return;

		Hook(list);
		ownUpsample = true;

		std::scoped_lock guard(lock);
		for (auto& [pso, shader] : shaders)
		{
			// The device XeFG's was created on: another context can be on another one
			ComPtr<ID3D12Device> device;
			if (shader.own || shader.code.empty() || FAILED(shader.pso->GetDevice(IID_PPV_ARGS(&device))))
				continue;
			const D3D12_COMPUTE_PIPELINE_STATE_DESC desc{ shader.rootSignature.Get(), { shader.code.data(), shader.code.size() } };
			creatingKernel = true;
			if (FAILED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&shader.own))))
				Log::Warn("Flow upsample: XeFG's own pipeline couldn't be created, the dll's stays");
			creatingKernel = false;
			shader.code.clear();
		}
	}

	// Pairs XeFG released its pipeline of (only this list holds it): XeFG's previous contexts'
	void DropSplats()
	{
		std::scoped_lock guard(splatLock);
		std::erase_if(splats, [](const Splat& s) { s.xefg->AddRef(); return s.xefg->Release() == 1; });
	}

	// The same of the shaders, with lock held
	void DropShaders()
	{
		for (auto it = shaders.begin(); it != shaders.end();)
		{
			it->second.pso->AddRef();
			it = it->second.pso->Release() == 1 ? shaders.erase(it) : std::next(it);
		}
	}
} // namespace

void NetworkPort::OnPipeline(ID3D12PipelineState* pso, ID3D12RootSignature* xefgRootSignature, const void* blob, size_t size,
	bool replaced)
{
	if (!pso || !blob || creatingKernel)
		return;

	const uint64_t hash = Fnv(blob, size);

	for (const auto& known : SplatShaders)
	{
		if (known.size != size || known.hash != hash)
			continue;

		ComPtr<ID3D12Device> device;
		if (FAILED(pso->GetDevice(IID_PPV_ARGS(&device))))
			return;

		const auto create = [&device](const void* signature, size_t signatureSize, std::span<const uint8_t> shader,
			ComPtr<ID3D12RootSignature>& rootSignature, ComPtr<ID3D12PipelineState>& pipeline)
			{
				D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
				desc.CS = { shader.data(), shader.size() };
				creatingKernel = true;
				const bool created = SUCCEEDED(device->CreateRootSignature(0, signature, signatureSize,
					IID_PPV_ARGS(&rootSignature))) && (desc.pRootSignature = rootSignature.Get(), true) &&
					SUCCEEDED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)));
				creatingKernel = false;
				return created;
			};

		Splat splat{ pso };
		splat.nativeElf = known.nativeElf;
		splat.nativePaddedElf = known.nativePaddedElf;
		splat.nativeQuartersElf = known.nativeQuartersElf;

		// It runs under the root signature XeFG sets, which has to be the very one it's created with. The one in XeFG's shader
		// can be another: ReShade addons like RenoDX add parameters to those created through ReShade's device
		D3D12_COMPUTE_PIPELINE_STATE_DESC desc{ xefgRootSignature, { known.padded.data(), known.padded.size() } };
		creatingKernel = true;
		const bool padded = xefgRootSignature && SUCCEEDED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&splat.padded)));
		creatingKernel = false;

		if (!padded)
			Log::Warn("Padded motion vector splat: the pipeline couldn't be created, XeFG's own is used");

		if (padded && !known.quarters.empty())
		{
			desc.CS = { known.quarters.data(), known.quarters.size() };
			creatingKernel = true;
			if (FAILED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&splat.quarters))))
				Log::Warn("Padded motion vector splat: the pipeline for quarters couldn't be created");
			creatingKernel = false;
		}

		if ((known.cmFlows || CmFlowsOnHlsl()) &&
			!create(XeFGFlowScale, sizeof(XeFGFlowScale), XeFGFlowScale, splat.scaleRootSignature, splat.scale))
			Log::Warn("Flow scaling: the pipeline couldn't be created, XeFG's flow nets get each frame's time");

		std::scoped_lock guard(splatLock);
		splats.push_back(std::move(splat));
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

	// The sizes are only those of blends and stems for 10-bit outputs
	Shader shader{ known->layer, known->clamp, known->sdkElf, {},
		size == 6108 || size == 38884 || size == 38888 || size == 42068, pso };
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

	for (const auto& stem : StemShaders)
		if (stem.size == size && stem.hash == hash)
		{
			shader.map = true;
			shader.inverted = stem.inverted;
		}

	if (shader.layer == Layer::FlowUp && replaced)
	{
		shader.scales = true;
		shader.code.assign(static_cast<const uint8_t*>(blob), static_cast<const uint8_t*>(blob) + size);
		shader.rootSignature = xefgRootSignature;
	}

	// A new context of XeFG's can be of another size or variant, which take other kernels
	ComPtr<ID3D12Device> device;
	if (SUCCEEDED(pso->GetDevice(IID_PPV_ARGS(&device))))
		if (const auto failed = KnownFailures(device.Get()))
			failed->refused = 0;

	std::scoped_lock guard(lock);
	shaders[pso] = std::move(shader);
}

void NetworkPort::Shutdown()
{
	std::scoped_lock guard(lock);
	LeaveDevice();
}

void NetworkPort::DropReleased()
{
	DropSplats();
	std::scoped_lock guard(lock);
	DropShaders();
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
		std::erase_if(shaders, [device](const auto& s)
			{
				ComPtr<ID3D12Device> owner;
				return SUCCEEDED(s.second.pso->GetDevice(IID_PPV_ARGS(&owner))) && owner.Get() == device;
			});
		if (portDevice == device)
		{
			ResetPorts(nullptr);
			generation++;
		}

		// What DeferredDestroy still has of it, too
		for (const auto& entry : retired)
			if (const auto r = entry.lock(); r && r->device == device)
			{
				r->buffer.Reset();
				r->port.reset();
			}
	}
	ForgetFailures(device);

	// Its kernels still queued, from before the port moved to another device as well, and the one the worker may be creating
	std::unique_lock guard(queue.mutex);
	Unqueue([device](const Job& job) { return job.device.Get() == device; });
	queue.idle.wait(guard, [device] { return queue.busy != device; });
}

uint32_t NetworkPort::SubgroupSize(const void* blob)
{
	for (const auto& table : PortDotConvs)
		for (const auto& kind : table)
			for (const auto& conv : kind)
				if (conv.blob == blob)
					return conv.LANES;
	for (const auto& kind : PortDotRdna2Convs)
		for (const auto& conv : kind)
			if (conv.blob == blob)
				return conv.LANES;
	for (const auto& sizeClass : PortUNetDotRdna2Layers)
		for (const auto& layer : sizeClass)
			if (layer.blob == blob)
				return layer.LANES;
	for (const auto& table : PortUNetDotLayers)
		for (const auto& sizeClass : table)
			for (const auto& layer : sizeClass)
				if (layer.blob == blob)
					return layer.LANES;
	return 32;
}

bool NetworkPort::HasKernelSets(ID3D12Device* device, Path path)
{
	if (path != Path::DotProduct || !D3D12OnVk::IsDevice(device) || D3D12OnVk::DotSubgroupSize(device) != 32)
		return false;
	const uint32_t ids = RealVendor::PciIds(device);
	// Two of the kernels calculate in 16-bit integers
	return ids >> 16 == RealVendor::Amd && WaveMatrix::IsRdna2(ids & 0xFFFF) && D3D12OnVk::ShortIntegers(device);
}

NetworkPort::KernelSet NetworkPort::DefaultKernels(ID3D12Device* device)
{
	thread_local std::pair<ID3D12Device*, bool> known{};
	if (known.first != device)
		known = { device, HasKernelSets(device, Path::DotProduct) };
	return known.second ? KernelSet::Fewer : KernelSet::Present;
}

bool NetworkPort::KernelSetsSettled()
{
	std::scoped_lock guard(lock);
	const auto& s = CurrentPort().sets;
	return !s.asked || s.off || s.ready;
}

std::string NetworkPort::KernelSetsCheck()
{
	std::scoped_lock guard(lock);
	const auto& s = CurrentPort().sets;
	if (!s.asked)
		return {};
	std::string text = s.off ? "none" : !s.ready ? "not through" : std::format("{} layers alike, {} frames", s.layers, Comparisons);
	for (const auto& note : s.notes)
		text += "; present kernel for " + note;
	return text;
}

void NetworkPort::EndTrials() { trialsEnded = true; }

void NetworkPort::Lost(ID3D12Device* device, const char* what)
{
	const auto failed = FailuresOf(device);
	std::scoped_lock guard(lock);
	failed->lost.insert(what);
}

std::string NetworkPort::NotCreated(ID3D12Device* device)
{
	const auto failed = KnownFailures(device);
	std::scoped_lock guard(lock);
	std::string text;
	for (const auto& what : failed ? failed->lost : std::set<std::string>())
		text += (text.empty() ? "" : ", ") + what;
	return text;
}

bool NetworkPort::MatricesFailed(ID3D12Device* device)
{
	const auto failed = KnownFailures(device);
	return failed && failed->matrices;
}

bool NetworkPort::CudaFailed(ID3D12Device* device)
{
	const auto failed = KnownFailures(device);
	return failed && failed->cuda;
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

std::span<const uint8_t> NetworkPort::Replacement(ID3D12Device* device, const void* blob, size_t size)
{
	if (!blob || std::ranges::none_of(KnownShaders, [&](const Known& k)
		{ return k.layer == Layer::FlowUp && k.size == size && Fnv(blob, size) == k.hash; }))
		return {};
	if (const auto failed = KnownFailures(device); failed && failed->upsample)
		return {};

	static std::atomic_bool failedOnce = false;
	if (FailOnPurpose("upsample") && !failedOnce.exchange(true))
	{
		ReplacementFailed(device, "made to fail");
		return {};
	}
	return XeFGFlowUp;
}

void NetworkPort::ReplacementFailed(ID3D12Device* device, const char* why)
{
	Log::Warn("Flow upsample: {}, using XeFG's shader on this device", why);
	FailuresOf(device)->upsample = true;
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
	case AcoSupport::Unsupported: return "Requires native DX12, AMD RX 9000 (755x/759x) or Navi 31 (744C) and a readable driver version.";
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
	static const bool disabled = TurnedOff("PORT", "Network port: off");
	return disabled;
}

bool NetworkPort::Begin(ID3D12GraphicsCommandList* list, Path path, float time, bool dedicatedAco,
	Pair pair, bool paddedSplat, bool sharp, bool motionMap, bool quarters, bool xefgUpsample, StillUi stillUi, Choice choice,
	ColorMark colorMark, bool nativeImages, ID3D12Resource* cutSource, ID3D12Resource* cutTarget)
{
	ran = 0;
	for (uint32_t part = 0; part < Parts; part++)
		if (!Ports(path, part))
			partPorted[part] = false;

	if (paddedSplat)
		PadSplat(list);
	quarterSplat = quarters;
	DropSplats();

	{
		// Whatever this evaluation turns out to record, a pair's first one ends the flows of the pair before
		std::scoped_lock guard(lock);
		DropShaders();
		if (pair.first || !pair.key)
		{
			pairFlows = {};
			if (trialsEnded.exchange(false) && CurrentPort().device)
				FreeTrials();
		}
	}

	if (xefgUpsample)
		OwnUpsample(list);

	if (DisabledByEnvironment())
		path = Path::None;
	if (OwnFlowTime())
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
	if (off || (path == Path::None && time <= 0.0f && !sharp) || !list)
	{
		if (strict) padSplat = false;
		return !strict;
	}

	Hook(list);
	ComPtr<ID3D12Device> device;
	if (off || FAILED(list->GetDevice(IID_PPV_ARGS(&device))))
	{
		if (strict) padSplat = false;
		return !strict;
	}
	const auto failed = FailuresOf(device.Get());

	// Before XeFG sets anything on the list: the self-test leaves its own pipeline and root signature there
	if (path == Path::CooperativeMatrix && !MatricesTested(list))
		path = Path::None;
	// The same for the CUDA kernels' self-test, whose launches leave nothing on the list
	if (path == Path::Cuda && !CudaTested(list))
		path = Path::None;
	if (path == Path::None)
		for (auto& ported : partPorted)
			ported = false;
	if (path == Path::None && time <= 0.0f && !sharp)
	{
		if (strict) padSplat = false;
		return !strict;
	}

	auto& r = current;
	r = Recording{ list, path, time };
	r.failures = failed;
	r.strict = strict;
	r.colorMark = colorMark;
	r.cutSource = cutSource;
	r.cutTarget = cutTarget;
#ifdef XEFG_NATIVE_ACO
	r.nativeImages = nativeImages && strict && NativeAco::Dedicated(NativeAco::current);
#endif
	r.sharp = sharp;
	r.motionMap = motionMap;
	r.stillUi = stillUi;
	r.choice = choice;
	Plugin::cleanUiRan = false;
	recording = &r;
#if defined(XEFG_LAYER_PROBE) && defined(XEFG_NATIVE_ACO)
	if (LayerProbe::Physical()) { auditList = list; auditPipeline = nullptr; ++auditPhase; }
#endif

	std::scoped_lock guard(lock);
	auto& port = CurrentPort();
	if (path == Path::DotProduct && port.device == device.Get())
		r.kernels = BeginSets(choice, pair.first || !pair.key);
	r.without = failed->mismatched | failed->refused | (port.device == device.Get() && WaitsForMemory() ? port.starved : 0);
	if (time > 0.0f && !failed->share)
	{
		r.pair = pair.key;
		// The buffers hold flows of nets that ran at 0.5, which is what the flow upsample scales
		if (!pair.first && pair.key && pairFlows.key == pair.key && pairFlows.dispatches && pairFlows.strict == strict)
			r.reuse = true, r.retimed = 2, r.span = pairFlows.dispatches;
	}
	return true;
}

bool NetworkPort::QuartersUsable() { return quartersUsable; }

bool NetworkPort::NewPasses(ID3D12Device* device)
{
	thread_local std::pair<ID3D12Device*, bool> known{};
	if (known.first != device)
	{
		const uint32_t ids = HardwarePciIds(device), id = ids & 0xFFFF;
		known = { device, (ids >> 16 == RealVendor::Amd && (WaveMatrix::IsRdna2(id) || IsRdna3(id) || IsRdna4Id(ids))) ||
			(ids >> 16 == RealVendor::Nvidia && IsRtx50(id)) };
	}
	if (known.second)
		return true;
	const auto layout = WaveMatrix::Layout();
	return layout == WaveMatrix::AmdLayout::Rdna4 || layout == WaveMatrix::AmdLayout::Rdna3;
}

bool NetworkPort::CmFlowsOnHlsl()
{
	static const bool on = Settings::Number("CM_FLOWS") == 18;
	return on;
}

std::string NetworkPort::CmFailure(ID3D12Device* device)
{
	const auto failed = KnownFailures(device);
	std::scoped_lock guard(failuresLock);
	return failed ? failed->cmFailure : std::string();
}

std::string NetworkPort::CmSharpFailure(ID3D12Device* device)
{
	const auto failed = KnownFailures(device);
	std::scoped_lock guard(failuresLock);
	return failed ? failed->cmSharpFailure : std::string();
}

float NetworkPort::BeginCm(ID3D12GraphicsCommandList* list, float time, Pair pair, bool paddedSplat, bool flows, const CmBlend& blend)
{
#ifdef XEFG_NATIVE_ACO
	NativeAco::SelectArm(false);
#endif
	ran = 0;
	for (auto& ported : partPorted)
		ported = false;

	if (paddedSplat)
		PadSplat(list);
	DropSplats();

	ComPtr<ID3D12Device> device;
	if (!list || FAILED(list->GetDevice(IID_PPV_ARGS(&device))))
		return 0.0f;
	const auto failed = FailuresOf(device.Get());

	const auto isStem = [](const auto& s) { return IsStemShader(s.second); };
	const auto scales = [](const Splat& s) { return s.scale != nullptr; };
	{
		std::scoped_lock guard(lock, splatLock);
		DropShaders();
		if (pair.first || !pair.key)
			cmPairFlows = {};

		// Without the two passes that need the time back XeFG keeps it
		const bool stem = std::ranges::any_of(shaders, isStem);
		flows = flows && stem && time > 0.0f && !OwnFlowTime() && !failed->cm && std::ranges::any_of(splats, scales);
		if (!flows && (!stem || !blend.device || failed->cmSharp))
			return 0.0f;
	}

	Hook(list);
	if (off)
		return 0.0f;
	if (flows)
		BarrierHook::Install(list);

	auto& r = current;
	r = Recording{ list, Path::None, time };
	r.failures = failed;
	r.cm = true;
	r.first = pair.first;
	r.flows = flows;

	if (blend.device && !failed->cmSharp)
	{
		static constexpr VtableHooks::Classes<1>::Hooks hooks{ { "CreateShaderResourceView", &HookCreateSrv } };
		if (deviceClasses.Hook(blend.device, D3D12Vtables::DeviceMethods, hooks))
		{
			r.blend = blend;
			r.motionMap = blend.motionMap;
			if (pair.first)
				blend.views->clear();
		}
		else
			CmSharpFail(r, "the device's class can't be hooked");
	}
	recording = &r;

	if (!flows)
		return 0.0f;

	std::scoped_lock guard(lock);
	if (!failed->cmShare)
	{
		r.pair = pair.key;
		r.reuse = !pair.first && pair.key && cmPairFlows.key == pair.key;
	}
	return 0.5f;
}

// XeFG makes what a pass wrote readable right after it. The splat's barriers wait with it
bool NetworkPort::TakeBarriers(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers)
{
	auto r = On(list);
	if (!r || !barriers)
		return false;

#ifdef XEFG_LAYER_PROBE
	if (ProjectionAudit::pending)
		ProjectionAudit::Observe(list, count, barriers, barrier);
#endif
	if (r->tail.pso)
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
					return true;
				}
			}
		}
		FinishTail(*r, "barrier-before-compose");
	}

	if (!r->cm)
		return false;

	if (r->pending)
	{
		r->held.insert(r->held.end(), barriers, barriers + count);
		return true;
	}

	for (UINT i = 0; i < count && !r->passed; i++)
		if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
			barriers[i].Transition.StateBefore == D3D12_RESOURCE_STATE_UNORDERED_ACCESS &&
			barriers[i].Transition.StateAfter == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
			r->written = barriers[i].Transition.pResource;
	return false;
}

NetworkPort::AcoStatus NetworkPort::End(bool generated, UINT frameIndex, UINT frameCount, PhaseInfo& info, uint32_t* ranOut)
{
	info = {};
	if (recording && recording->tail.pso) FinishTail(*recording, "end-of-execute");
	padSplat = quarterSplat = ownUpsample = false;

	if (recording && recording->cm)
	{
		auto& r = *std::exchange(recording, nullptr);
		if (r.pending)
			CmResolve(r, false);
		if (!r.passed && !r.before.empty())
			CmFail(r, "XeFG's splat isn't one it knows");
		// An evaluation XeFG records nothing in, after a cut for one, has no stem either
		if (r.blend.device && r.stem.shader && !r.blended)
		{
			r.stem.shader->blended = false;
			CmSharpFail(r, "XeFG's blend isn't the one it knows");
		}
		if (r.left)
			ran |= RanShared;
		std::scoped_lock guard(lock);
		if (r.first && r.pair && r.shareable && !r.failures->cm)
		{
			cmPairFlows.key = r.pair;
			std::ranges::copy(r.before | std::views::drop(1), cmPairFlows.pipelines.begin());
		}
		if (ranOut) *ranOut = ran;
		return generated ? AcoStatus::Off : AcoStatus::Waiting;
	}

	if (recording)
	{
		if (recording->scaled)
			ran |= RanScaled;
		if (recording->left)
			ran |= RanShared;
	}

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
		if (generated && !r.failed && !r.reuse && !r.between && r.span && r.retimed == 2 && r.scaled && !r.failures->share)
			pairFlows = { r.pair, r.span, r.strict };
		else if (!r.left || r.failed || !generated)
			pairFlows = {};
	}

	// An evaluation XeFG records nothing in, after a cut for one, has no stem either
	if (recording && recording->sharp && recording->stem.shader && !recording->blended)
	{
		static bool logged = false;
		if (!std::exchange(logged, true))
			Log::Warn("Sharp blend: XeFG's blend isn't one it knows, XeFG's own runs");
	}

	if (recording && !recording->captured.empty())
	{
		// XeFG stopped in the middle of a ported part: that part is XeFG's from here on, the others stay
		Log::Error("Network port: {} of XeFG's dispatches left over, recording them", recording->captured.size());
		recording->failures->mismatched |= 1u << PartOf(recording->captured.front().shader->layer);
		partPorted[PartOf(recording->captured.front().shader->layer)] = false;
		Replay(*recording);
		Apply(recording->list, recording->rootSignature, recording->pso, recording->args);
	}
	for (uint32_t part = 0; recording && recording->path != Path::None && part < Parts; part++)
		if (partPorted[part])
			ran |= RanPart << part;
#ifdef XEFG_NATIVE_ACO
	if (recording && recording->strict && generated && !recording->failed && NativeAco::Dedicated(NativeAco::current))
	{
		ran |= RanDedicated;
		if (recording->fused)
			ran |= RanFused;
		if (DirectOutput::Scope::current && DirectOutput::Scope::current->written)
			ran |= RanDirect;
	}
#endif
	if (ranOut) *ranOut = ran;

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
