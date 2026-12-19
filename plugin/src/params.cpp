// Export-settings UI: Premiere's standard video/audio params plus a "Reflekt"
// section (scene dropdown, summary, Open in Studio, Refresh). The chosen scene's
// JSON is snapshotted into a hidden param so presets and AME queue items render
// exactly what was selected, even if the scene is edited later.
#include "params.h"

#include <reflekt/product_config.h>

#include <PrSDKColorSpaces.h>

#include <windows.h>
#include <shellapi.h>

#include <filesystem>

namespace rfx {

namespace {

void set_text(prUTF16Char* dst, const std::string& s) { copy_u16(s, dst, 256); }

std::u16string u16(const std::string& s) { return to_u16(s); }
const prUTF16Char* p16(const std::u16string& s) { return reinterpret_cast<const prUTF16Char*>(s.c_str()); }

void add_group(Instance& in, csSDK_uint32 exID, const char* parent, const char* id, const std::string& name) {
    auto n = u16(name);
    in.params->AddParamGroup(exID, 0, parent, id, p16(n), kPrFalse, kPrFalse, kPrFalse);
}

void add_param(Instance& in, csSDK_uint32 exID, const char* group, const char* id, exParamType type, const exParamValues& v,
               csSDK_int32 flags = exParamFlag_none) {
    exNewParamInfo p{};
    p.structVersion = 1;
    strncpy_s(p.identifier, id, _TRUNCATE);
    p.paramType = type;
    p.flags = flags;
    p.paramValues = v;
    p.paramValues.structVersion = 1;
    in.params->AddParam(exID, 0, group, &p);
}

csSDK_int32 selected_value(Instance& in, csSDK_uint32 exID) {
    exParamValues v{};
    v.structVersion = 1;
    if (in.params->GetParamValue(exID, 0, kSceneParam, &v) != malNoError) return 0;
    return v.value.intValue;
}

std::string status_line(const SceneInfo& si, long long store_revision) {
    if (!core().ok()) return "Reflekt core not available: " + core().error;
    if (!si.valid) return si.firstError.empty() ? "No scene selected" : "Invalid scene: " + si.firstError;
    std::string s = si.summary;
    if (si.errors) s += "  —  ✖ " + si.firstError;
    else if (si.warnings) s += "  —  ⚠ " + std::to_string(si.warnings) + " warning(s)";
    else s += "  —  ✓ ready";
    if (store_revision > si.revision) s += "  (scene changed since it was chosen — press Refresh)";
    return s;
}

// Rebuilds the dropdown from the store, keeps the current choice (even if the
// scene was deleted: the snapshot still renders), and refreshes the summary.
void sync_ui(Instance& in, csSDK_uint32 exID) {
    auto list = scenes();
    csSDK_int32 current = selected_value(in, exID);
    std::string snap = in.snapshot(exID);
    SceneInfo si = in.inspect_cached(snap);

    core().log(RK_LOG_INFO, "scene dropdown rebuilt: " + std::to_string(list.size()) + " scene(s), selected value " + std::to_string(current) +
                                 (si.valid ? " ('" + si.name + "' in snapshot)" : " (no snapshot)"));
    in.params->ClearConstrainedValues(exID, 0, kSceneParam);
    bool current_listed = false;
    long long store_rev = 0;
    for (auto& s : list) {
        exOneParamValueRec v{};
        v.intValue = s.value;
        auto n = u16(s.name);
        in.params->AddConstrainedValuePair(exID, 0, kSceneParam, &v, p16(n));
        if (s.value == current) {
            current_listed = true;
            store_rev = s.revision;
        }
    }
    if (!current_listed && si.valid) {
        exOneParamValueRec v{};
        v.intValue = current;
        auto n = u16(si.name + " (saved copy — not in the scene library)");
        in.params->AddConstrainedValuePair(exID, 0, kSceneParam, &v, p16(n));
    } else if (list.empty()) {
        exOneParamValueRec v{};
        v.intValue = 0;
        auto n = u16(core().ok() ? "(no scenes — create one in Reflekt Studio)" : "(Reflekt core not available)");
        in.params->AddConstrainedValuePair(exID, 0, kSceneParam, &v, p16(n));
    }

    exParamValues sv{};
    sv.structVersion = 1;
    in.params->GetParamValue(exID, 0, kSummaryParam, &sv);
    set_text(sv.paramString, status_line(si, store_rev));
    sv.disabled = kPrTrue;
    in.params->ChangeParam(exID, 0, kSummaryParam, &sv);
}

// Takes a fresh snapshot of the selected scene from the store.
void snapshot_selected(Instance& in, csSDK_uint32 exID) {
    csSDK_int32 value = selected_value(in, exID);
    for (auto& s : scenes())
        if (s.value == value) {
            std::string j = read_scene_json(s.id);
            if (!j.empty()) {
                in.set_snapshot(exID, j);
                core().log(RK_LOG_INFO, "scene selected: " + s.name + " rev " + std::to_string(s.revision));
            }
            return;
        }
}

// The standard params start at 720x480 / 25 fps; start from the sequence instead, as
// Premiere's own exporters do. (AME first calls us with a dummy 0x0 source: keep defaults.)
void apply_source_defaults(Instance& in, csSDK_uint32 exID) {
    if (!in.info) return;
    PrParam w{}, h{}, fps{}, parN{}, parD{}, field{};
    in.info->GetExportSourceInfo(exID, kExportInfo_VideoWidth, &w);
    in.info->GetExportSourceInfo(exID, kExportInfo_VideoHeight, &h);
    if (w.mInt32 <= 0 || h.mInt32 <= 0) return;
    in.info->GetExportSourceInfo(exID, kExportInfo_VideoFrameRate, &fps);
    in.info->GetExportSourceInfo(exID, kExportInfo_PixelAspectNumerator, &parN);
    in.info->GetExportSourceInfo(exID, kExportInfo_PixelAspectDenominator, &parD);
    in.info->GetExportSourceInfo(exID, kExportInfo_VideoFieldType, &field);
    auto change = [&](const char* id, auto&& set) {
        exParamValues v{};
        v.structVersion = 1;
        if (in.params->GetParamValue(exID, 0, id, &v) != malNoError) return;
        set(v);
        in.params->ChangeParam(exID, 0, id, &v);
    };
    change(ADBEVideoWidth, [&](exParamValues& v) { v.value.intValue = w.mInt32; });
    change(ADBEVideoHeight, [&](exParamValues& v) { v.value.intValue = h.mInt32; });
    if (fps.mInt64 > 0) change(ADBEVideoFPS, [&](exParamValues& v) { v.value.timeValue = fps.mInt64; });
    if (parN.mInt32 > 0 && parD.mInt32 > 0)
        change(ADBEVideoAspect, [&](exParamValues& v) {
            v.value.ratioValue.numerator = parN.mInt32;
            v.value.ratioValue.denominator = parD.mInt32;
        });
    change(ADBEVideoFieldType, [&](exParamValues& v) { v.value.intValue = field.mInt32; });
    core().log(RK_LOG_INFO, "video defaults from the source: " + std::to_string(w.mInt32) + "x" + std::to_string(h.mInt32));
}

// SDKStdParams_Video also adds a codec popup and a quality slider that mean nothing
// for Reflekt (the scene decides both).
void hide_unused_std_params(Instance& in, csSDK_uint32 exID) {
    for (const char* id : {ADBEVideoCodec, "ADBEVideoQuality"}) {
        exParamValues v{};
        v.structVersion = 1;
        if (in.params->GetParamValue(exID, 0, id, &v) != malNoError) continue;
        v.hidden = kPrTrue;
        in.params->ChangeParam(exID, 0, id, &v);
    }
}

}  // namespace

std::string effective_scene_json(Instance& in, csSDK_uint32 exID) {
    std::string s = in.snapshot(exID);
    if (!s.empty()) return s;
    csSDK_int32 value = selected_value(in, exID);
    for (auto& e : scenes())
        if (e.value == value) return read_scene_json(e.id);
    return {};
}

prMALError generate_default_params(Instance& in, exGenerateDefaultParamRec* rec) {
    if (!in.params || !in.stdParams) return exportReturn_ErrMemory;
    const csSDK_uint32 exID = rec->exporterPluginID;
    csSDK_int32 mg = 0;
    in.params->AddMultiGroup(exID, &mg);

    // Premiere's own frame size / rate / field order / PAR / max depth, and audio rate / channels.
    in.stdParams->AddStandardParams(exID, SDKStdParams_Video);
    in.stdParams->AddStandardParams(exID, SDKStdParams_Audio);
    apply_source_defaults(in, exID);
    hide_unused_std_params(in, exID);

    add_group(in, exID, ADBETopParamGroup, kTabGroup, REFLEKT_PRODUCT_NAME);
    add_group(in, exID, kTabGroup, kSceneGroup, "Scene");

    auto list = scenes();
    exParamValues v{};
    v.value.intValue = list.empty() ? 0 : list.front().value;
    add_param(in, exID, kSceneGroup, kSceneParam, exParamType_int, v);

    exParamValues s{};
    s.disabled = kPrTrue;
    add_param(in, exID, kSceneGroup, kSummaryParam, exParamType_string, s, exParamFlag_multiLine);

    exParamValues b{};
    add_param(in, exID, kSceneGroup, kOpenStudioParam, exParamType_button, b, exParamFlag_actionButton);
    add_param(in, exID, kSceneGroup, kRefreshParam, exParamType_button, b);

    exParamValues hidden{};
    hidden.hidden = kPrTrue;
    add_param(in, exID, kSceneGroup, kSnapshotParam, exParamType_button, hidden);

    in.params->SetParamsVersion(exID, kParamsVersion);
    if (!list.empty()) {
        std::string j = read_scene_json(list.front().id);
        if (!j.empty()) in.set_snapshot(exID, j);
    }
    return malNoError;
}

prMALError post_process_params(Instance& in, exPostProcessParamsRec* rec) {
    if (!in.params) return exportReturn_ErrMemory;
    const csSDK_uint32 exID = rec->exporterPluginID;
    if (in.stdParams) in.stdParams->PostProcessParamNames(exID, static_cast<PrAudioChannelType>(in.sourceChannelType));
    hide_unused_std_params(in, exID);  // presets saved before this fix carry them visible

    auto name = [&](const char* id, const std::string& n, const std::string& tip = {}) {
        auto a = u16(n);
        in.params->SetParamName(exID, 0, id, p16(a));
        if (!tip.empty()) {
            auto t = u16(tip);
            in.params->SetParamDescription(exID, 0, id, p16(t));
        }
    };
    name(kTabGroup, REFLEKT_PRODUCT_NAME);
    name(kSceneGroup, "Scene");
    name(kSceneParam, "Scene", "The Reflekt scene (encoders, filters, container) used for this export. Scenes are shared with Reflekt Studio and Media Encoder.");
    name(kSummaryParam, "Summary");
    name(kOpenStudioParam, "Open in " REFLEKT_EDITOR_NAME "…", "Edit this scene in " REFLEKT_EDITOR_NAME ".");
    name(kRefreshParam, "Refresh", "Reload the scene list and take a fresh copy of the selected scene.");
    name(kSnapshotParam, "Scene snapshot");
    sync_ui(in, exID);
    return malNoError;
}

prMALError validate_param_changed(Instance& in, exParamChangedRec* rec) {
    if (!in.params) return exportReturn_ErrMemory;
    const csSDK_uint32 exID = rec->exporterPluginID;
    if (strcmp(rec->changedParamIdentifier, kSceneParam) == 0) snapshot_selected(in, exID);
    sync_ui(in, exID);
    return malNoError;
}

prMALError param_button(Instance& in, exParamButtonRec* rec) {
    const csSDK_uint32 exID = rec->exporterPluginID;
    if (strcmp(rec->buttonParamIdentifier, kRefreshParam) == 0) {
        if (!in.params) return exportReturn_ErrMemory;
        invalidate_scenes();
        in.invalidate_inspect_cache();
        snapshot_selected(in, exID);
        sync_ui(in, exID);
        return malNoError;
    }
    if (strcmp(rec->buttonParamIdentifier, kOpenStudioParam) == 0) {
        SceneInfo si = in.inspect_cached(effective_scene_json(in, exID));
        std::filesystem::path studio = std::filesystem::path(core_dir()) / L"ReflektStudio.exe";
        HWND parent = in.window ? in.window->GetMainWindow() : nullptr;
        std::error_code ec;
        if (std::filesystem::exists(studio, ec)) {
            std::wstring args = si.id.empty() ? std::wstring() : L"--scene " + std::filesystem::path(to_u16(si.id)).wstring();
            // Premiere is in front: let Studio (a new process, or the running one it hands over to) come forward.
            AllowSetForegroundWindow(ASFW_ANY);
            ShellExecuteW(parent, L"open", studio.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
        } else {
            // Reflekt Studio not installed (e.g. a build without Qt): open the scene file itself.
            for (auto& s : scenes())
                if (s.id == si.id) {
                    std::filesystem::path p(to_u16(s.path));
                    ShellExecuteW(parent, L"open", L"notepad.exe", (L"\"" + p.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
                }
        }
        // Nothing in the export settings changed: keep a selected preset from turning into "Custom".
        return exportReturn_ParamButtonCancel;
    }
    return exportReturn_ParamButtonCancel;
}

prMALError param_summary(Instance& in, exParamSummaryRec* rec) {
    const csSDK_uint32 exID = rec->exporterPluginID;
    if (in.stdParams)
        in.stdParams->MakeParamSummary(exID, rec->exportVideo, rec->exportAudio, kPrFalse, rec->videoSummary, rec->audioSummary);
    SceneInfo si = in.inspect_cached(effective_scene_json(in, exID));
    set_text(rec->bitrateSummary, si.valid ? std::string(REFLEKT_PRODUCT_NAME ": ") + si.name + " — " + si.summary
                                           : std::string(REFLEKT_PRODUCT_NAME ": no scene"));
    return malNoError;
}

prMALError file_extension(Instance& in, exQueryExportFileExtensionRec* rec) {
    SceneInfo si = in.inspect_cached(effective_scene_json(in, rec->exporterPluginID));
    set_text(rec->outFileExtension, si.valid && !si.extension.empty() ? si.extension : "mp4");
    return malNoError;
}

prMALError query_output_settings(Instance& in, exQueryOutputSettingsRec* rec) {
    if (in.stdParams) in.stdParams->QueryOutputSettings(rec->exporterPluginID, rec);
    SceneInfo si = in.inspect_cached(effective_scene_json(in, rec->exporterPluginID));
    if (si.valid && si.hints.is_object()) rec->outUseMaximumRenderPrecision = si.hints["video"].value("deepColor", false) ? kPrTrue : kPrFalse;
    return malNoError;
}

prMALError validate_output_settings(Instance& in, exValidateOutputSettingsRec* rec) {
    const csSDK_uint32 exID = rec->exporterPluginID;
    if (!core().ok()) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, core().error);
        return exportReturn_ErrLastErrorSet;
    }
    in.invalidate_inspect_cache();
    SceneInfo si = in.inspect_cached(effective_scene_json(in, exID));
    if (!si.valid || si.errors) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, std::string(REFLEKT_PRODUCT_NAME ": ") + (si.valid ? si.name : "scene"),
                  si.firstError.empty() ? "No scene selected." : si.firstError);
        return exportReturn_ErrLastErrorSet;
    }
    return malNoError;
}

prMALError query_color_space(Instance& in, exQueryExportColorSpaceRec* rec) {
    SceneInfo si = in.inspect_cached(effective_scene_json(in, rec->exporterPluginID));
    std::string hdr = si.valid && si.hints.is_object() ? si.hints["video"].value("hdr", "none") : "none";
    // We take RGB frames; the core converts to the encoder's YUV with the matching matrix.
    const char* name = hdr == "pq" ? kPrRec2100PQRGB : hdr == "hlg" ? kPrRec2100HLGRGB : kPrRec709RGB;
    rec->outExportColorSpace.outColorSpaceType = kPrSDKColorSpaceType_Predefined;
    rec->outExportColorSpace.ioProfileRec.ioBufferSize = 0;
    rec->outExportColorSpace.ioProfileRec.inDestinationBuffer = nullptr;
    if (in.strings) in.strings->AllocateFromUTF8(reinterpret_cast<const prUTF8Char*>(name), &rec->outExportColorSpace.ioProfileRec.outName);
    core().log(RK_LOG_INFO, std::string("export colour space: ") + name);
    return malNoError;
}

}  // namespace rfx
