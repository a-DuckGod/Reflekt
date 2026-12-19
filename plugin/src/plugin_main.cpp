// Reflekt exporter for Premiere Pro / Adobe Media Encoder: entry point and selector dispatch.
#include "host.h"
#include "params.h"
#include "render.h"

#include <reflekt/product_config.h>

#include <exception>

namespace {

using namespace rfx;

constexpr csSDK_uint32 kFileType = 'RFLK';  // stable: saved in presets
constexpr csSDK_uint32 kClassID = 'RFLX';

prMALError startup(exExporterInfoRec* info) {
    info->fileType = kFileType;
    copy_u16(REFLEKT_PRODUCT_NAME, info->fileTypeName, 256);
    copy_u16("mp4", info->fileTypeDefaultExtension, 256);
    info->classID = kClassID;
    info->exportReqIndex = 0;
    info->wantsNoProgressBar = kPrFalse;
    info->hideInUI = kPrFalse;
    info->doesNotSupportAudioOnly = kPrFalse;
    info->canExportVideo = kPrTrue;
    info->canExportAudio = kPrTrue;
    info->singleFrameOnly = kPrFalse;
    info->interfaceVersion = EXPORTMOD_VERSION;
    info->isCacheable = kPrFalse;  // re-run startup each launch (hardware / FFmpeg may change)
    info->canConformToMatchParams = kPrTrue;
    info->canEmbedCaptions = kPrFalse;
    info->flags = kExInfoRecFlag_None;
    info->canEmbedColorProfile = kPrFalse;
    info->supportsColorManagement = kPrTrue;  // we answer exSelQueryExportColorSpace
    return malNoError;
}

Instance* instance_of(void* private_data) { return static_cast<Instance*>(private_data); }

template <class Rec>
prMALError with_instance(void* data, prMALError (*handle)(Instance&, Rec*)) {
    auto* rec = static_cast<Rec*>(data);
    auto* in = rec ? instance_of(rec->privateData) : nullptr;
    if (!in) return exportReturn_InternalError;
    if (!in->params) return exportReturn_ErrMemory;
    return handle(*in, rec);
}

const char* selector_name(csSDK_int32 s) {
    switch (s) {
        case exSelStartup: return "Startup";
        case exSelBeginInstance: return "BeginInstance";
        case exSelEndInstance: return "EndInstance";
        case exSelGenerateDefaultParams: return "GenerateDefaultParams";
        case exSelPostProcessParams: return "PostProcessParams";
        case exSelValidateParamChanged: return "ValidateParamChanged";
        case exSelGetParamSummary: return "GetParamSummary";
        case exSelParamButton: return "ParamButton";
        case exSelExport: return "Export";
        case exSelExport2: return "Export2";
        case exSelQueryExportFileExtension: return "QueryExportFileExtension";
        case exSelQueryOutputSettings: return "QueryOutputSettings";
        case exSelValidateOutputSettings: return "ValidateOutputSettings";
        case exSelQueryExportColorSpace: return "QueryExportColorSpace";
        case exSelShutdown: return "Shutdown";
        default: return nullptr;
    }
}

prMALError dispatch(csSDK_int32 selector, exportStdParms* std, void* param1) {
    switch (selector) {
        case exSelStartup:
            if (!param1) return exportReturn_InternalError;
            return startup(reinterpret_cast<exExporterInfoRec*>(param1));

        case exSelBeginInstance: {
            if (!std || !std->getSPBasicSuite || !param1) return exportReturn_InternalError;
            auto* basic = std->getSPBasicSuite();
            if (!basic) return exportReturn_InternalError;
            auto* rec = reinterpret_cast<exExporterInstanceRec*>(param1);
            auto* in = new Instance();
            in->acquire(basic);
            if (in->info) {
                PrParam ch{};
                if (in->info->GetExportSourceInfo(rec->exporterPluginID, kExportInfo_AudioChannelsType, &ch) == malNoError && ch.mInt32 > 0)
                    in->sourceChannelType = ch.mInt32;
            }
            rec->privateData = in;
            core();  // load early so the UI can say if something is wrong
            return malNoError;
        }
        case exSelEndInstance: {
            if (!param1) return exportReturn_InternalError;
            auto* rec = reinterpret_cast<exExporterInstanceRec*>(param1);
            if (auto* in = instance_of(rec->privateData)) {
                in->release();
                delete in;
                rec->privateData = nullptr;
            }
            return malNoError;
        }
        case exSelGenerateDefaultParams:
            return with_instance(param1, generate_default_params);
        case exSelPostProcessParams:
            return with_instance(param1, post_process_params);
        case exSelValidateParamChanged:
            return with_instance(param1, validate_param_changed);
        case exSelParamButton:
            return with_instance(param1, param_button);
        case exSelGetParamSummary:
            return with_instance(param1, param_summary);
        case exSelQueryExportFileExtension:
            return with_instance(param1, file_extension);
        case exSelQueryOutputSettings:
            return with_instance(param1, query_output_settings);
        case exSelValidateOutputSettings:
            return with_instance(param1, validate_output_settings);
        case exSelQueryExportColorSpace:
            return with_instance(param1, query_color_space);
        case exSelExport: {
            if (!param1) return exportReturn_InternalError;
            // exDoExportRec is the leading part of exDoExportRec2; copy into a full record without a LUT.
            auto* r1 = reinterpret_cast<exDoExportRec*>(param1);
            auto* in = instance_of(r1->privateData);
            if (!in) return exportReturn_InternalError;
            exDoExportRec2 r2{};
            memcpy(&r2, r1, sizeof(exDoExportRec));
            return do_export(*in, &r2, false);
        }
        case exSelExport2: {
            if (!param1) return exportReturn_InternalError;
            auto* r2 = reinterpret_cast<exDoExportRec2*>(param1);
            auto* in = instance_of(r2->privateData);
            return in ? do_export(*in, r2, true) : exportReturn_InternalError;
        }
        case exSelShutdown:
            return malNoError;
        default:
            return exportReturn_Unsupported;
    }
}

}  // namespace

extern "C" __declspec(dllexport) PREMPLUGENTRY xSDKExport(csSDK_int32 selector, exportStdParms* stdParms, void* param1, void* /*param2*/) {
    // Never let an exception cross into the host.
    try {
        prMALError r = dispatch(selector, stdParms, param1);
        if (selector != exSelStartup && selector != exSelGetParamSummary) {
            if (const char* n = selector_name(selector); n && core().ok()) {
                // Settings-related selectors are rare; log them at INFO so field logs show the host's call order.
                bool settings = selector == exSelGenerateDefaultParams || selector == exSelPostProcessParams ||
                                selector == exSelValidateParamChanged || selector == exSelParamButton ||
                                selector == exSelBeginInstance || selector == exSelEndInstance;
                core().log(settings ? RK_LOG_INFO : RK_LOG_DEBUG, std::string("selector ") + n + " -> " + std::to_string(r));
            }
        }
        return r;
    } catch (const std::exception& e) {
        if (core().ok()) core().log(RK_LOG_ERROR, std::string("internal error in selector ") + std::to_string(selector) + ": " + e.what());
        return exportReturn_InternalError;
    } catch (...) {
        return exportReturn_InternalError;
    }
}
