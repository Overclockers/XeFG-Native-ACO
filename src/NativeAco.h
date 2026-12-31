#pragma once
#include "D3D12OnVk.h"
#include "Log.h"
#include "NetworkPort.h"
#include <AmdExtD3DDeviceApi.h>
#include <dxcore.h>
#include <cstring>
#include <memory>
#include <vector>
#include <wrl/client.h>

namespace NativeAco
{
	using Microsoft::WRL::ComPtr;
	using WaveMatrix::AmdLayout;

	inline bool IsRdna3Navi31(UINT deviceId)
	{
		return deviceId == 0x744c;
	}

	inline bool IsRdna3Navi32(UINT deviceId)
	{
		return deviceId == 0x747e;
	}

	inline bool IsRdna3DeviceId(UINT deviceId)
	{
		return IsRdna3Navi31(deviceId) || IsRdna3Navi32(deviceId);
	}

	inline bool IsRdna4Navi48(UINT deviceId)
	{
		return deviceId >= 0x7550 && deviceId <= 0x755f;
	}

	inline bool IsRdna4Navi44(UINT deviceId)
	{
		return deviceId >= 0x7590 && deviceId <= 0x759f;
	}

	inline bool IsRdna4DeviceId(UINT deviceId)
	{
		return IsRdna4Navi48(deviceId) || IsRdna4Navi44(deviceId);
	}

	inline const char* TargetName(AmdLayout layout, UINT deviceId = 0)
	{
		return layout == AmdLayout::Rdna3 ? "gfx1100" : IsRdna4Navi44(deviceId) ? "gfx1200" : "gfx1201";
	}

	inline bool V2AnyRes()
	{
		static const bool enabled = [] {
			wchar_t value[8]{};
			return !GetEnvironmentVariableW(L"XEFG_V2_ANY_RES", value, UINT(std::size(value))) || value[0] != L'0';
		}();
		return enabled;
	}

	inline bool ReducedSet()
	{
		return NetworkPort::ReducedAcoSet(WaveMatrix::Layout());
	}

	inline bool Enabled(const wchar_t* key)
	{
		wchar_t value[2]{};
		return GetEnvironmentVariableW(key, value, 2) == 1 && value[0] == L'1';
	}


	enum class Mode {
		Individual, Stock, Two, Full, Fast,
		Dedicated, Previous, Advance, Packed5, Packed7, Packed9, PackedDecoder, RefineRow, RefineTile,
		FusedInt, FusedHalf, Split5, RowInt, RowHalf,
		// These experiments start with the shipping refinement path for the current dimensions.
		ReuseCoarse, ReuseRefine, ReuseBoth, Pair2, Pair3, PairBoth, Double32, Double64, ReusePools, PoolDouble32, PoolDouble64, Cache16, Cache32, ImageRow, ImagePair, PitchCopy, PitchAligned, PitchWide, Matrix16, Matrix32, TwinsX, TwinsY, TailDirect, TailSeparable, ColumnTail, ColumnUNet, ColumnBoth, ColumnPools, ColumnDecoder, ColumnNetwork, CoarseBands, CoarseRows, RefineColumns, RefineBytes, ColumnSelected, TailStrip8, TailStrip4, TailStrip2, TailPair16, TailPair8, TailTile8, BlendShift, BlendPadded, PoolParity, PoolDirect, Scatter, Interior, ReuseTailRows, Optimized, Measured
	};

	inline Mode ReadMode(const wchar_t* variable, Mode fallback)
	{
		wchar_t value[24]{};
		if (!GetEnvironmentVariableW(variable,value,UINT(std::size(value)))) return fallback;
		if (!_wcsicmp(value,L"stock")) return Mode::Stock;
		if (!_wcsicmp(value,L"two")) return Mode::Two;
		if (!_wcsicmp(value,L"full") || !_wcsicmp(value,L"legacy-full")) return Mode::Full;
		if (!_wcsicmp(value,L"fast") || !_wcsicmp(value,L"legacy-fast")) return Mode::Fast;
		if (!_wcsicmp(value,L"tail-direct")) return Mode::TailDirect;
		if (!_wcsicmp(value,L"tail-separable")) return Mode::TailSeparable;
		if (!_wcsicmp(value,L"blend-shift")) return Mode::BlendShift;
		if (!_wcsicmp(value,L"pool-parity")) return Mode::PoolParity;
		if (!_wcsicmp(value,L"pool-direct")) return Mode::PoolDirect;
		if (!_wcsicmp(value,L"blend-padded")) return Mode::BlendPadded;
		if (!_wcsicmp(value,L"tail-pair-16")) return Mode::TailPair16;
		if (!_wcsicmp(value,L"tail-pair-8")) return Mode::TailPair8;
		if (!_wcsicmp(value,L"tail-tile-8")) return Mode::TailTile8;
		if (!_wcsicmp(value,L"tail-strip-8")) return Mode::TailStrip8;
		if (!_wcsicmp(value,L"tail-strip-4")) return Mode::TailStrip4;
		if (!_wcsicmp(value,L"tail-strip-2")) return Mode::TailStrip2;
		if (!_wcsicmp(value,L"column-selected")) return Mode::ColumnSelected;
		if (!_wcsicmp(value,L"refine-columns")) return Mode::RefineColumns;
		if (!_wcsicmp(value,L"refine-bytes")) return Mode::RefineBytes;
		if (!_wcsicmp(value,L"coarse-bands")) return Mode::CoarseBands;
		if (!_wcsicmp(value,L"coarse-rows")) return Mode::CoarseRows;
		if (!_wcsicmp(value,L"column-pools")) return Mode::ColumnPools;
		if (!_wcsicmp(value,L"column-decoder")) return Mode::ColumnDecoder;
		if (!_wcsicmp(value,L"column-network")) return Mode::ColumnNetwork;
		if (!_wcsicmp(value,L"column-tail")) return Mode::ColumnTail;
		if (!_wcsicmp(value,L"column-unet")) return Mode::ColumnUNet;
		if (!_wcsicmp(value,L"column-both")) return Mode::ColumnBoth;
		if (!_wcsicmp(value,L"twins-x")) return Mode::TwinsX;
		if (!_wcsicmp(value,L"twins-y")) return Mode::TwinsY;
		if (!_wcsicmp(value,L"matrix-16")) return Mode::Matrix16;
		if (!_wcsicmp(value,L"matrix-32")) return Mode::Matrix32;
		if (!_wcsicmp(value,L"pitch-copy")) return Mode::PitchCopy;
		if (!_wcsicmp(value,L"pitch-aligned")) return Mode::PitchAligned;
		if (!_wcsicmp(value,L"pitch-wide")) return Mode::PitchWide;
		if (!_wcsicmp(value,L"image-row")) return Mode::ImageRow;
		if (!_wcsicmp(value,L"image-pair")) return Mode::ImagePair;
		if (!_wcsicmp(value,L"cache-16")) return Mode::Cache16;
		if (!_wcsicmp(value,L"cache-32")) return Mode::Cache32;
		if (!_wcsicmp(value,L"pool-double-32")) return Mode::PoolDouble32;
		if (!_wcsicmp(value,L"pool-double-64")) return Mode::PoolDouble64;
		if (!_wcsicmp(value,L"reuse-pools")) return Mode::ReusePools;
		if (!_wcsicmp(value,L"double-32")) return Mode::Double32;
		if (!_wcsicmp(value,L"double-64")) return Mode::Double64;
		if (!_wcsicmp(value,L"pair-2")) return Mode::Pair2;
		if (!_wcsicmp(value,L"pair-3")) return Mode::Pair3;
		if (!_wcsicmp(value,L"pair-both")) return Mode::PairBoth;
		if (!_wcsicmp(value,L"reuse-coarse")) return Mode::ReuseCoarse;
		if (!_wcsicmp(value,L"reuse-refine")) return Mode::ReuseRefine;
		if (!_wcsicmp(value,L"reuse-both")) return Mode::ReuseBoth;
		if (!_wcsicmp(value,L"row-int")) return Mode::RowInt;
		if (!_wcsicmp(value,L"row-half")) return Mode::RowHalf;
		if (!_wcsicmp(value,L"split-5")) return Mode::Split5;
		if (!_wcsicmp(value,L"fused-int")) return Mode::FusedInt;
		if (!_wcsicmp(value,L"fused-half")) return Mode::FusedHalf;
		if (!_wcsicmp(value,L"refine-row")) return Mode::RefineRow;
		if (!_wcsicmp(value,L"refine-tile")) return Mode::RefineTile;
		if (!_wcsicmp(value,L"packed-5")) return Mode::Packed5;
		if (!_wcsicmp(value,L"packed-7")) return Mode::Packed7;
		if (!_wcsicmp(value,L"packed-9")) return Mode::Packed9;
		if (!_wcsicmp(value,L"packed-decoder")) return Mode::PackedDecoder;
		if (!_wcsicmp(value,L"advance")) return Mode::Advance;
		if (!_wcsicmp(value,L"previous")) return Mode::Previous;
		if (!_wcsicmp(value,L"compact")) return Mode::Dedicated;
		if (!_wcsicmp(value,L"dedicated")) return Mode::Optimized;
		if (!_wcsicmp(value,L"fastest")) return Mode::Measured;
		return fallback;
	}

	struct Selection
	{
		Mode test = ReadMode(L"XEFG_NETWORK_BACKEND",Mode::Individual);
		bool paired = Enabled(L"XEFG_PAIRED");
		Mode base = paired ? ReadMode(L"XEFG_BENCH_BASELINE",Mode::Stock) : test;
	};
	inline const Selection& EnvironmentSelection()
	{
#ifdef XEFG_ACO_P0
		// No historical or paired research modes in the limited replay binary.
		static const Selection config{ Mode::Individual, false, Mode::Individual };
#else
		static const Selection config;
#endif
		return config;
	}
	inline bool EnvironmentOverridesMenu()
	{
		const auto& env = EnvironmentSelection();
		return env.paired || env.test != Mode::Individual;
	}

	inline thread_local bool playerDedicated = false;
	inline const Selection& Configuration()
	{
		static const Selection dedicated{ Mode::Optimized, false, Mode::Optimized };
		static const Selection ordinary{ Mode::Individual, false, Mode::Individual };
		const auto& env = EnvironmentSelection();
		// A forced player request must pass the same device tests as the menu.
		// The ordinary kernel worker must never inherit a rejected strict selection.
		if (ReducedSet() || (!env.paired && (env.test == Mode::Individual || env.test == Mode::Optimized)))
			return playerDedicated ? dedicated : ordinary;
		return env;
	}

	inline thread_local Mode current = Mode::Individual;
	inline void SelectArm(bool requested)
	{
		playerDedicated = requested;
		const auto& config=Configuration();
		current=config.paired && !Enabled(L"XEFG_PAIR_ARM") ? config.base : config.test;
	}
	enum class Stage { Coarse, Refine, UNet };
	struct GridRoute { Stage stage; UINT width, height; Mode mode; };
	inline constexpr GridRoute columnRoutes[] = {
		{Stage::Coarse,40,23,Mode::CoarseBands}, {Stage::Coarse,60,34,Mode::CoarseRows},
		{Stage::Refine,160,90,Mode::RefineColumns}, {Stage::Refine,240,135,Mode::RefineColumns},
		{Stage::UNet,1280,720,Mode::ColumnNetwork}, {Stage::UNet,1920,1080,Mode::ColumnNetwork},
	};

	inline WORD SelectedTailResource(Mode mode)
	{
		switch (mode)
		{
		case Mode::TailPair16: return 661;
		case Mode::TailPair8: return 662;
		case Mode::TailTile8: return 663;
		case Mode::Interior: return 680;
		case Mode::ReuseTailRows: return 681;
		case Mode::BlendShift: return 664;
		case Mode::PoolParity:
		case Mode::PoolDirect:
		case Mode::BlendPadded: return 665;
		case Mode::TailStrip8: return 658;
		case Mode::TailStrip4: return 659;
		case Mode::TailStrip2: return 660;
		default: return 0;
		}
	}

	inline Mode StageMode(Mode selection,const GridRoute& route)
	{
		if (selection==Mode::Optimized)
		{
			if (route.stage==Stage::Coarse && route.mode==Mode::CoarseBands) return Mode::Scatter;
			if (route.stage==Stage::UNet) return route.width==1280 ? Mode::ReuseTailRows : Mode::Interior;
			return route.mode;
		}
		return route.stage==Stage::UNet && SelectedTailResource(selection) ? selection : route.mode;
	}

	// Resolve only while recording this network. Other arms and untested
	// shapes retain their existing routing, including on an early return.
	struct ScopedGridRoute
	{
		const Mode saved=current;
		ScopedGridRoute(Stage stage,UINT width,UINT height)
		{
			if (saved!=Mode::Optimized && saved!=Mode::ColumnSelected && !SelectedTailResource(saved)) return;
			// Navi 31 has one complete, size-independent set. The measured
			// gfx1201 grid overrides reference kernels absent from that bank.
			if (saved == Mode::Optimized && ReducedSet())
			{
				current = stage == Stage::Coarse ? Mode::CoarseRows :
					stage == Stage::Refine ? Mode::RowHalf : Mode::Interior;
				return;
			}
			current=Mode::Dedicated;
			bool matched = false;
			for (const auto& route : columnRoutes)
				if (stage==route.stage && width==route.width && height==route.height)
				{
					current=StageMode(saved,route);
					matched = true;
					break;
				}
			if (!matched && saved == Mode::Optimized && V2AnyRes())
			{
				if (stage == Stage::Coarse)
					current = width <= 40 ? Mode::Scatter : Mode::CoarseRows;
				else if (stage == Stage::Refine)
					current = Mode::RefineColumns;
				else
					current = width <= 1280 ? Mode::ReuseTailRows : Mode::Interior;
			}
		}
		~ScopedGridRoute() { current=saved; }
		ScopedGridRoute(const ScopedGridRoute&)=delete;
		ScopedGridRoute& operator=(const ScopedGridRoute&)=delete;
	};

	inline bool Dedicated(Mode mode) { return mode >= Mode::Dedicated && mode < Mode::Measured; }
	inline constexpr Mode Refine1440=Mode::FusedInt;
	inline constexpr Mode Refine4K=Mode::RowHalf;
	// The paired encoder kernels passed both measured grids. The multi-row
	// refine variant is selected separately for the tested 4K hidden grid.
	inline bool UsesSelectedKernels(Mode mode)
	{
		return mode==Mode::Dedicated || mode==Mode::Scatter || mode==Mode::Cache16 || mode==Mode::Cache32 ||
			mode==Mode::ImageRow || mode==Mode::ImagePair || (mode>=Mode::PitchCopy && mode<=Mode::RefineBytes) || SelectedTailResource(mode);
	}
	inline constexpr UINT Shipping4KBlocks=2;
	inline bool UsesShippingRefine(Mode mode)
	{
		return mode==Mode::Dedicated || mode==Mode::Advance || (mode>=Mode::ReuseCoarse && mode<Mode::Measured);
	}
	inline Mode RefineVariant(Mode mode, UINT width, UINT height)
	{
		if (!UsesShippingRefine(mode)) return mode;
		if (width==160 && height==90) return Refine1440;
		if (width==240 && height==135) return Refine4K;
		if (V2AnyRes())
			return width <= 160 && height <= 90 ? Refine1440 : Refine4K;
		return Mode::Previous;
	}
	inline UINT RefineBlocks(Mode mode, UINT width, UINT height)
	{
		if (UsesSelectedKernels(mode) && ((width==240 && height==135) || (V2AnyRes() && RefineVariant(mode, width, height) == Refine4K)))
			return Shipping4KBlocks;
		if (mode==Mode::Double32 || mode==Mode::PoolDouble32) return 2;
		if (mode==Mode::Double64 || mode==Mode::PoolDouble64) return 4;
		return 0;
	}
	inline bool PairedPools(Mode mode)
	{
		return mode==Mode::PairBoth || mode==Mode::ReusePools || mode==Mode::PoolDouble32 || mode==Mode::PoolDouble64;
	}
	inline bool ReuseBothChains(Mode mode)
	{
		return mode==Mode::ReuseBoth || mode==Mode::Double32 || mode==Mode::Double64 ||
			mode==Mode::ReusePools || mode==Mode::PoolDouble32 || mode==Mode::PoolDouble64;
	}
	inline bool RowLayout(Mode mode) { return mode==Mode::RefineRow || mode==Mode::RowInt || mode==Mode::RowHalf; }
	inline bool Strict(Mode mode) { return Dedicated(mode) || mode == Mode::Full; }
	inline bool Strict() { return Strict(current); }
	inline bool Fast() { return current == Mode::Fast || current == Mode::Measured; }

	inline bool Individual(WORD id)
	{
		if (id==502 || id==503) return Enabled(L"XEFG_NATIVE_ACO");
		if (id==504) return Enabled(L"XEFG_ACO_COARSE");
		if (id>=505 && id<=507) return Enabled(L"XEFG_ACO_FLOW_EXT");
		if (id==508) return Enabled(L"XEFG_ACO_TAIL");
		if (id>=512 && id<=514) return Enabled(L"XEFG_ACO_ENCODER");
		if (id>=515 && id<=520) return Enabled(L"XEFG_ACO_DECODER");
		if (id>=530 && id<=537) return Enabled(L"XEFG_ACO_WEIGHTS");
		if (id==540) return Enabled(L"XEFG_ACO_FLOW_CELLS");
		if (id>=541 && id<=544) return Enabled(L"XEFG_ACO_EDGES");
		return false;
	}

	inline bool Allows(Mode mode,WORD id)
	{
		if (mode==Mode::Optimized) return Allows(Mode::BlendPadded,id);
		if (mode==Mode::Scatter) return id==679 || (id!=652 && Allows(Mode::CoarseBands,id));
		if (mode==Mode::ReuseTailRows) return id==681 || (id!=665 && Allows(Mode::PoolDirect,id));
		if (mode==Mode::Interior) return id==680 || (id!=665 && Allows(Mode::BlendPadded,id));
		if (mode==Mode::PoolParity || mode==Mode::PoolDirect)
		{
			if (id>=645 && id<=648) return false;
			if (id>=672 && id<=675) return id==672 || mode==Mode::PoolParity;
			if (id>=676 && id<=678) return mode==Mode::PoolDirect;
			return Allows(Mode::BlendPadded,id);
		}
		if (mode==Mode::BlendShift || mode==Mode::BlendPadded)
		{
			if (id>=649 && id<=651) return false;
			if (id>=666 && id<=671) return (id<=668)==(mode==Mode::BlendShift);
		}
		if (WORD tail=SelectedTailResource(mode))
			return tail==id || (id!=640 && Allows(Mode::ColumnNetwork,id));
		if (Dedicated(mode))
		{
			if (UsesShippingRefine(mode) && id>=610 && id<=623)
				return Allows(Refine1440,id) || Allows(Refine4K,id);
			if (id==634) return mode==Mode::Matrix16;
			if (id==635) return mode==Mode::Matrix32;
			if (id==632) return mode==Mode::ImageRow;
			if (id==633) return mode==Mode::ImagePair;
			if (id==630) return mode==Mode::Cache16;
			const bool network=mode>=Mode::ColumnNetwork && mode<=Mode::RefineBytes;
			if (id==654 || id==655) return mode==Mode::RefineColumns ||
				(id==655 && mode==Mode::RowHalf && ReducedSet());
			if (id==656 || id==657) return mode==Mode::RefineBytes;
			const bool combined=network || mode==Mode::ColumnBoth || mode==Mode::ColumnPools || mode==Mode::ColumnDecoder;
			if (id==652) return mode==Mode::CoarseBands;
			if (id==653) return mode==Mode::CoarseRows;
			if (id==640) return mode==Mode::ColumnTail || combined;
			if (id>=641 && id<=644) return mode==Mode::ColumnUNet || combined;
			if (id>=645 && id<=648) return mode==Mode::ColumnPools || network;
			if (id>=649 && id<=651) return mode==Mode::ColumnDecoder || network;
			if (id==638) return mode==Mode::TailDirect;
			if (id==639) return mode==Mode::TailSeparable;
			if (id==636) return mode==Mode::TwinsX;
			if (id==637) return mode==Mode::TwinsY;
			if (id==631) return mode==Mode::ColumnUNet || mode==Mode::Cache32 || mode==Mode::TwinsX || mode==Mode::TwinsY;
			if (id==626 || id==627) return (UsesSelectedKernels(mode) && Shipping4KBlocks==2 && id==627) || mode==Mode::Double32 || mode==Mode::PoolDouble32;
			if (id==628 || id==629) return (UsesSelectedKernels(mode) && Shipping4KBlocks==4 && id==629) || mode==Mode::Double64 || mode==Mode::PoolDouble64;
			if (id==624) return UsesSelectedKernels(mode) || mode==Mode::Pair2 || PairedPools(mode);
			if (id==625) return UsesSelectedKernels(mode) || mode==Mode::Pair3 || PairedPools(mode);
			if (id==622) return mode==Mode::RowInt;
			if (id==623) return mode==Mode::RowHalf;
			if (id==620 || id==621) return mode==Mode::Split5;
			if (id==618) return mode==Mode::FusedInt;
			if (id==619) return mode==Mode::FusedHalf;
			if (id>=610 && id<=613) return RowLayout(mode);
			if (id>=614 && id<=617) return mode==Mode::RefineTile;
			if (id>=604 && id<=606)
				return mode==Mode::PackedDecoder || (id==604 && mode==Mode::Packed5) ||
					(id==605 && mode==Mode::Packed7) || (id==606 && mode==Mode::Packed9);
			return (id>=502 && id<=544) || (id>=560 && id<=568) || (id>=570 && id<=573) ||
				id==592 || id==593 || id==599;
		}
		switch (mode)
		{
		case Mode::Stock: return false;
		case Mode::Two: return id==412 || id==413;
		case Mode::Full: return id>=412 && id<=444;
		case Mode::Measured:
			if (id==504 || id==541 || id==542) return true;
			[[fallthrough]];
		case Mode::Fast:
			return id==412 || id==413 || id==415 || id==416 || id==417 || id==443 ||
				(id>=420 && id<=422) || id==433;
		default: return Individual(id);
		}
	}

	inline bool MayUse(Mode selection,WORD id)
	{
		if (ReducedSet())
			return selection == Mode::Optimized && (id == 505 || (id >= 530 && id <= 537) ||
				(id >= 540 && id <= 542) || (id >= 610 && id <= 613) || id == 623 ||
				(id >= 641 && id <= 648) || id == 653 || id == 655 || (id >= 669 && id <= 671) || id == 680);
		if (selection!=Mode::Optimized && selection!=Mode::ColumnSelected && !SelectedTailResource(selection)) return Allows(selection,id);
		if (Allows(Mode::Dedicated,id)) return true;
		for (const auto& route : columnRoutes)
			if (Allows(StageMode(selection,route),id)) return true;
		return false;
	}

	inline bool Needed(WORD id)
	{
		const auto& c=Configuration();
		return MayUse(c.test,id) || (c.paired && MayUse(c.base,id));
	}

	inline bool Required(WORD id)
	{
		if (id == 655 && ReducedSet()) return false; // 612 covers the same convolutions.
		const auto& c = Configuration();
		return (Strict(c.test) && MayUse(c.test,id)) || (c.paired && Strict(c.base) && MayUse(c.base,id));
	}

	struct Pipeline
	{
		ComPtr<ID3D12RootSignature> root;
		ComPtr<ID3D12PipelineState> pso;
		WORD resource = 0;
		bool logged = false;
		bool Active() const { return pso && Allows(current,resource); }
	};

	using NetworkPort::AcoSupport;
	// Cached on the device, never on a raw pointer that could be recycled after device recreation.
#ifdef XEFG_ACO_P0
	inline constexpr GUID driverTest = {0x24aa6637,0x71d1,0x452d,{0xad,0xff,0x05,0x86,0xb7,0x03,0x32,0xca}};
#else
	inline constexpr GUID driverTest = {0x3262245e,0x451a,0x4985,{0x99,0x84,0xe0,0x5c,0xd7,0xf9,0xec,0xc2}};
#endif

	struct DriverDetails
	{
		AcoSupport support = AcoSupport::Unsupported;
		AmdLayout expected = AmdLayout::None;
		UINT deviceId = 0;
	};

	inline DriverDetails QueryDriver(ID3D12Device* device, bool log = false)
	{
		if (!device || D3D12OnVk::IsDevice(device)) return {};
		std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> library(
			LoadLibraryExW(L"dxcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), &FreeLibrary);
		if (!library) return {};
		using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
		auto makeFactory = reinterpret_cast<CreateFactory>(GetProcAddress(library.get(), "DXCoreCreateAdapterFactory"));
		ComPtr<IDXCoreAdapterFactory> factory;
		ComPtr<IDXCoreAdapter> adapter;
		DXCoreHardwareID hw{};
		uint64_t version{};
		if (!makeFactory || FAILED(makeFactory(IID_PPV_ARGS(&factory))) ||
			FAILED(factory->GetAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) ||
			FAILED(adapter->GetProperty(DXCoreAdapterProperty::HardwareID, &hw)) ||
			FAILED(adapter->GetProperty(DXCoreAdapterProperty::DriverVersion, &version)) || !version ||
			hw.vendorID != 0x1002)
			return {};
		const auto expected = IsRdna3DeviceId(hw.deviceID) ? AmdLayout::Rdna3 :
			IsRdna4DeviceId(hw.deviceID) ? AmdLayout::Rdna4 : AmdLayout::None;
		if (expected == AmdLayout::None) return {};
#ifdef XEFG_ACO_P0
#ifdef XEFG_ACO_NAVI31
		if (expected != AmdLayout::Rdna3) return {};
#else
		if (expected != AmdLayout::Rdna4) return {};
#endif
		if (!Enabled(L"XEFG_RDNA3_REPLAY")) return {AcoSupport::ReplayOnly, expected, hw.deviceID};
#endif
		// Only exact verified Navi 48 (0x7550) + verified driver skips GPU self-tests.
		// All other RX 9000 GPUs (0x7551..0x755f, 0x7590..0x759f) and new drivers run TestDriver().
		const bool known = !NetworkPort::ReducedAcoSet(expected) && hw.deviceID == 0x7550 && version == 0x002000007d1d07daULL; // 32.0.32029.2010
		if (log)
			Log::Info("Dedicated ACO: PCI 1002:{:04x} driver {}.{}.{}.{} ({}) / {}", hw.deviceID, version >> 48,
				(version >> 32) & 0xffff, (version >> 16) & 0xffff, version & 0xffff,
				known ? "verified" : "requires device tests", TargetName(expected, hw.deviceID));
		if (known) return {AcoSupport::Known, expected, hw.deviceID};
		AcoSupport result{};
		UINT bytes = sizeof(result);
		return {SUCCEEDED(device->GetPrivateData(driverTest, &bytes, &result)) && bytes == sizeof(result)
			? result : AcoSupport::NeedsTest, expected, hw.deviceID};
	}

	inline NetworkPort::AcoDeviceInfo Driver(ID3D12Device* device, bool log = false)
	{
		const auto details = QueryDriver(device, log);
		return {details.support, details.expected};
	}

	inline D3D12_SHADER_BYTECODE Resource(HMODULE module, WORD id)
	{
		auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
		if (!resource) return {};
		return {LockResource(LoadResource(module, resource)), SizeofResource(module, resource)};
	}

#ifdef XEFG_LAYER_PROBE
	// Written only after successful CreateComputePipelineFromElf, read back from the actually bound PSO.
	inline constexpr GUID ImportedResource = {0xe3d43515, 0xd785, 0x42a1, {0x86,0xb5,0x80,0x34,0x67,0x47,0x53,0x0b}};
#endif
	inline Pipeline CreatePipeline(ID3D12Device* device, AmdLayout expected, WORD rootId, WORD elfId, UINT groupX, UINT groupY, UINT deviceId = 0)
	{
		auto create = reinterpret_cast<PFNAmdExtD3DCreateInterface>(
			GetProcAddress(GetModuleHandleW(L"amdxc64.dll"), "AmdExtD3DCreateInterface"));
		ComPtr<IAmdExtD3DFactory> factory;
		ComPtr<IAmdExtD3DDevice5> ext;
		AmdExtD3DCheckFeatureSupportFlags flags{};
		if (!create || FAILED(create(device, IID_PPV_ARGS(&factory))) ||
			FAILED(factory->CreateInterface(device, IID_PPV_ARGS(&ext))) ||
			FAILED(ext->CheckExtFeatureSupport(AmdExtD3DCheckFeatureSupportType::Flags, &flags, sizeof(flags))) ||
			!flags.pipelinePalElf) return {};
		HMODULE module{};
		if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&CreatePipeline), &module)) return {};
		if (expected == AmdLayout::None || expected != WaveMatrix::Layout()) return {};
		// The standalone prototype has one bank. The combined DLL keeps the
		// original gfx1201 IDs and never substitutes them for absent gfx1100 objects.
		WORD resourceId = elfId;
#ifndef XEFG_ACO_P0
		if (expected == AmdLayout::Rdna3) resourceId = WORD(1000 + elfId);
#endif
		const auto elf = Resource(module, resourceId);
		Pipeline pipe;
		pipe.resource=elfId;
		if (!elf.pShaderBytecode) return {};
		// Never submit an object built for the other architecture.
		const auto* bytes = static_cast<const unsigned char*>(elf.pShaderBytecode);
		if (elf.BytecodeLength < 64 || std::memcmp(bytes, "\177ELF", 4) ||
			bytes[4] != 2 || bytes[5] != 1 || bytes[18] != 224 || bytes[19] ||
			bytes[48] != (expected == AmdLayout::Rdna3 ? 0x41 : 0x4e)) return {};
		// SDK image kernels retain the root signature and arguments already bound by XeFG.
		if (rootId)
		{
			const auto root = Resource(module, rootId);
			if (!root.pShaderBytecode || FAILED(device->CreateRootSignature(0, root.pShaderBytecode,
				root.BytecodeLength, IID_PPV_ARGS(&pipe.root)))) return {};
		}
		AmdExtD3DPipelineElfInfo info{};
		info.type = AmdExtD3DStructPipelineElf;
		info.threadsPerGroup = {groupX,groupY,1};
		info.pElfBinary = elf.pShaderBytecode;
		info.elfSizeInBytes = elf.BytecodeLength;
		std::vector<unsigned char> patched;
		HRESULT result = E_FAIL;
		if (expected == AmdLayout::Rdna4 && IsRdna4Navi44(deviceId))
		{
			// Navi 44 (gfx1200, RX 9060 series) expects EF_AMDGPU_MACH_AMDGCN_GFX1200 (0x48).
			// Patch e_flags in memory first; fall back to original 0x4e if the driver accepts it instead.
			patched.assign(bytes, bytes + elf.BytecodeLength);
			patched[48] = 0x48;
			info.pElfBinary = patched.data();
			result = ext->CreateComputePipelineFromElf(&info, IID_PPV_ARGS(&pipe.pso));
			if (FAILED(result) || !pipe.pso)
			{
				pipe.pso.Reset();
				info.pElfBinary = elf.pShaderBytecode;
				result = ext->CreateComputePipelineFromElf(&info, IID_PPV_ARGS(&pipe.pso));
			}
		}
		else
		{
			result = ext->CreateComputePipelineFromElf(&info, IID_PPV_ARGS(&pipe.pso));
		}
		if (FAILED(result) || !pipe.pso)
		{
			Log::Warn("{} ACO resource {} import failed ({:08x})", TargetName(expected, deviceId), elfId, unsigned(result));
			return {};
		}
#ifdef XEFG_LAYER_PROBE
		if (FAILED(pipe.pso->SetPrivateData(ImportedResource, sizeof(elfId), &elfId))) return {};
#endif
		return pipe;
	}

	inline Pipeline Import(ID3D12Device* device, WORD rootId, WORD elfId, UINT groupX, UINT groupY)
	{
		const auto [support, expected, deviceId] = QueryDriver(device);
		if (support != AcoSupport::Known && support != AcoSupport::Passed) return {};
		return CreatePipeline(device, expected, rootId, elfId, groupX, groupY, deviceId);
	}

}
