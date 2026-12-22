#pragma once
// Offline only. No swapchain, replacements or modifications to AMD shaders.
#include "api/include/dx12/ffx_api_dx12.h"
#include "api/include/ffx_api_loader.h"
#include "framegeneration/include/ffx_framegeneration.h"
#if defined(MLFG_PROBE) || defined(MLFG_FIELDS)
#include "probe.h"
#endif

struct Mlfg {
#if defined(MLFG_PROBE) || defined(MLFG_FIELDS)
    ProbeData probe;
#endif
    ffxFunctions api{};
    ffxContext context{};
    static void ok(uint32_t rc, const char* op) {
        if (rc) throw std::runtime_error(std::string(op)+" returned "+std::to_string(rc));
    }

    explicit Mlfg(ID3D12Device* device) {
        auto mod = LoadLibraryExW(L"amd_fidelityfx_loader_dx12.dll", nullptr,
                                  LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) throw std::runtime_error("Missing FidelityFX loader");
        ffxLoadFunctions(&api, mod);
        if (!api.Query || !api.CreateContext || !api.Configure || !api.Dispatch || !api.DestroyContext)
            throw std::runtime_error("Incomplete loader API");

        ffxQueryDescGetVersions query{};
        query.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        query.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
        query.device = device;
        uint64_t count = 0, id = 0;
        query.outputCount = &count;
        ok(api.Query(nullptr, &query.header), "get count");
        if (!count || count > 100) throw std::runtime_error("Unexpected FG provider count");
        std::vector<uint64_t> ids(count);
        std::vector<const char*> names(count);
        query.versionIds = ids.data();
        query.versionNames = names.data();
        ok(api.Query(nullptr, &query.header), "get providers");
        for (size_t i = 0; i < count; ++i) {
            fprintf(harnessLog, "provider,%llx,%s\n", ids[i], names[i] ? names[i] : "?");
            if (names[i] && strstr(names[i], "4.0.2")) id = ids[i];
        }
        if (!id) throw std::runtime_error("No FSR FG 4.0.2 provider");
        ffxOverrideVersion selected{{FFX_API_DESC_TYPE_OVERRIDE_VERSION}, id};
        ffxCreateContextDescFrameGenerationVersion version{
            {FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION, &selected.header},
            FFX_FRAMEGENERATION_VERSION};
        ffxCreateBackendDX12Desc dx{
            {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12, &version.header}, device};
        ffxCreateContextDescFrameGeneration desc{
            {FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, &dx.header}};
        desc.displaySize = {W,H};
        desc.maxRenderSize = {RW,RH};
        desc.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
        desc.backBufferFormat = FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
        ok(api.CreateContext(&context, &desc.header, nullptr), "create FG");
        ffxQueryGetProviderVersion active{{FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION}};
        ok(api.Query(&context, &active.header), "check provider");
        if (id != active.versionId || !active.versionName || !strstr(active.versionName, "4.0.2"))
            throw std::runtime_error("Unexpected fallback");
        fprintf(harnessLog, "active,%llx,%s\n", id, active.versionName);
    }

    void run(ID3D12GraphicsCommandList* cmd, unsigned frame, const View& v, const Street::Frame& in,
             ID3D12Resource* out, ID3D12Resource* real) {
        ffxConfigureDescFrameGeneration g{{FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION}};
        g.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
        g.frameGenerationEnabled = true;
        g.frameID = frame;
        g.generationRect = {0,0,int(W),int(H)};
        ok(api.Configure(&context, &g.header), "configure");
        // Match the NGX contract. Include the real-frame copy and all transitions in the timer.
        if (real) { // In the dual benchmark XeFG already supplies the real frame.
            bar(cmd, in.color.Get(), read, src);
            bar(cmd, real, uav, dest);
            cmd->CopyResource(real, in.color.Get());
            bar(cmd, real, dest, uav);
            bar(cmd, in.color.Get(), src, read);
        }
        bar(cmd, in.depth.Get(), dest, read);
        bar(cmd, in.motion.Get(), dest, read);
        ffxDispatchDescFrameGenerationPrepareV2 prep{
            {FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2}};
        prep.commandList = cmd;
        prep.frameID = frame;
        prep.renderSize = {RW,RH};
        prep.motionVectorScale = {float(RW),float(RH)};
        prep.jitterOffset = {v.timing.z,v.timing.w};
        prep.frameTimeDelta = 1000.f / 60.f;
        prep.reset = frame == 0;
        prep.cameraNear = .1f;
        prep.cameraFar = 140.f;
        prep.cameraFovAngleVertical = 1.f;
        prep.viewSpaceToMetersFactor = 1.f;
        prep.cameraPosition[0] = v.cam.x;
        prep.cameraPosition[1] = v.cam.y;
        prep.cameraPosition[2] = v.cam.z;
        prep.cameraUp[1] = 1.f;
        prep.cameraRight[0] = prep.cameraForward[2] = cosf(v.cam.w);
        prep.cameraRight[2] = -sinf(v.cam.w);
        prep.cameraForward[0] = sinf(v.cam.w);
        prep.depth = ffxApiGetResourceDX12(in.depth.Get());
        prep.motionVectors = ffxApiGetResourceDX12(in.motion.Get());
        ok(api.Dispatch(&context, &prep.header), "prepare");
        ffxDispatchDescFrameGeneration dispatch{{FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION}};
        dispatch.commandList = cmd;
        dispatch.frameID = frame;
        dispatch.reset = prep.reset;
        dispatch.presentColor = ffxApiGetResourceDX12(in.color.Get());
        dispatch.outputs[0] = ffxApiGetResourceDX12(out, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.numGeneratedFrames = 1;
        dispatch.generationRect = g.generationRect;
        dispatch.backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        dispatch.minMaxLuminance[1] = 100.f;
#if defined(MLFG_PROBE) || defined(MLFG_FIELDS)
        ProbeList recorder(cmd,probe);
#ifdef MLFG_FIELDS
        const bool observe=frame!=0 && flag("LAB_ANCHOR");
        probe.captured=false;
        if (observe) dispatch.commandList=static_cast<ID3D12GraphicsCommandList*>(&recorder);
#else
        if (frame==ProbeData::frame) dispatch.commandList=static_cast<ID3D12GraphicsCommandList*>(&recorder);
#endif
#endif
        ok(api.Dispatch(&context, &dispatch.header), "generate");
#ifdef MLFG_FIELDS
        if (observe && !probe.captured) throw std::runtime_error("no MLFI fields");
#endif
        bar(cmd, in.depth.Get(), read, dest);
        bar(cmd, in.motion.Get(), read, dest);
    }

    void close() { ok(api.DestroyContext(&context, nullptr), "destroy"); }
};
