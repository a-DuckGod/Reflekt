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
Instance* inst(void* param1) {
    return instance_of(reinterpret_cast<Rec*>(param1)->privateData);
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
            return startup(reinterpret_cast<exExporterInfoRec*>(param1));

        case exSelBeginInstance: {
            auto* rec = reinterpret_cast<exExporterInstanceRec*>(param1);
            auto* in = new Instance();
            in->acquire(std->getSPBasicSuite());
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
            auto* rec = reinterpret_cast<exExporterInstanceRec*>(param1);
            if (auto* in = instance_of(rec->privateData)) {
                in->release();
                delete in;
                rec->privateData = nullptr;
            }
            return malNoError;
        }
        case exSelGenerateDefaultParams:
            return generate_default_params(*inst<exGenerateDefaultParamRec>(param1), reinterpret_cast<exGenerateDefaultParamRec*>(param1));
        case exSelPostProcessParams:
            return post_process_params(*inst<exPostProcessParamsRec>(param1), reinterpret_cast<exPostProcessParamsRec*>(param1));
        case exSelValidateParamChanged:
            return validate_param_changed(*inst<exParamChangedRec>(param1), reinterpret_cast<exParamChangedRec*>(param1));
        case exSelParamButton:
            return param_button(*inst<exParamButtonRec>(param1), reinterpret_cast<exParamButtonRec*>(param1));
        case exSelGetParamSummary:
            return param_summary(*inst<exParamSummaryRec>(param1), reinterpret_cast<exParamSummaryRec*>(param1));
        case exSelQueryExportFileExtension:
            return file_extension(*inst<exQueryExportFileExtensionRec>(param1), reinterpret_cast<exQueryExportFileExtensionRec*>(param1));
        case exSelQueryOutputSettings:
            return query_output_settings(*inst<exQueryOutputSettingsRec>(param1), reinterpret_cast<exQueryOutputSettingsRec*>(param1));
        case exSelValidateOutputSettings:
            return validate_output_settings(*inst<exValidateOutputSettingsRec>(param1), reinterpret_cast<exValidateOutputSettingsRec*>(param1));
        case exSelQueryExportColorSpace:
            return query_color_space(*inst<exQueryExportColorSpaceRec>(param1), reinterpret_cast<exQueryExportColorSpaceRec*>(param1));
        case exSelExport: {
            // exDoExportRec is the leading part of exDoExportRec2; copy into a full record without a LUT.
            auto* r1 = reinterpret_cast<exDoExportRec*>(param1);
            exDoExportRec2 r2{};
            memcpy(&r2, r1, sizeof(exDoExportRec));
            return do_export(*instance_of(r1->privateData), &r2, false);
        }
        case exSelExport2: {
            auto* r2 = reinterpret_cast<exDoExportRec2*>(param1);
            return do_export(*instance_of(r2->privateData), r2, true);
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
