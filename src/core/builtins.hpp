#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace kith {
enum class BuiltinOp {
    None,

    ProcessOpenName,
    ProcessOpenId,
    ProcessClose,
    ProcessModuleBase,
    ProcessModuleSize,
    ProcessMainModule,

    ProcessRead8,
    ProcessRead16,
    ProcessRead32,
    ProcessRead64,
    ProcessWrite8,
    ProcessWrite16,
    ProcessWrite32,
    ProcessWrite64,
    ProcessReadAuto,
    ProcessWriteAuto,
    ProcessReadFloat,
    ProcessReadDouble,
    ProcessWriteFloat,
    ProcessWriteDouble,
    ProcessReadBytes,
    ProcessWriteBytes,
    ProcessList,
    ProcessPid,
    ProcessFind,
    ProcessKill,

    ColorHex,
    ColorRgb,
    ColorRgba,

    DrawBegin,
    DrawCircle,
    DrawLine,
    DrawBox,
    DrawPresent,
    DrawTarget,
    DrawAttach,
    DrawWidth,
    DrawHeight,
    DrawLoadMatrix,
    DrawProject,
    ProjX,
    ProjY
};

enum class BuiltinResult { Integer, Float, Address, StringArray };

enum class BuiltinArgKind {
    Handle,
    Address,
    Value,
    FloatValue,
    Name,
    Buffer,
    Count
};

struct BuiltinInfo {
    BuiltinOp op = BuiltinOp::None;
    std::size_t arity = 0;
    BuiltinResult result = BuiltinResult::Integer;
};

inline BuiltinInfo lookupProcessBuiltin(const std::string& name,
                                        bool processModuleActive,
                                        bool userDeclared) {
    if (userDeclared || !processModuleActive) return {};

    const bool prefixed = name.rfind("process.", 0) == 0;
    const std::string shortName = prefixed ? name.substr(8) : name;

    if (name == "memory.find") return {BuiltinOp::ProcessFind, 4, BuiltinResult::Integer};

    if (!prefixed) {
        static const char* const aliases[] = {
            "open", "open_id", "close", "kill", "module", "module_size", "main_module",
            "read", "write",
            "read8", "read16", "read32", "read64",
            "write8", "write16", "write32", "write64",
            "read_float", "read_double", "write_float", "write_double",
            "read_bytes", "write_bytes"
        };
        bool known = false;
        for (const char* alias : aliases) {
            if (shortName == alias) { known = true; break; }
        }
        if (!known) return {};
    }

    if (shortName == "open") return {BuiltinOp::ProcessOpenName, 1, BuiltinResult::Integer};
    if (shortName == "open_id") return {BuiltinOp::ProcessOpenId, 1, BuiltinResult::Integer};
    if (shortName == "close") return {BuiltinOp::ProcessClose, 1, BuiltinResult::Integer};
    if (shortName == "module") return {BuiltinOp::ProcessModuleBase, 2, BuiltinResult::Address};
    if (shortName == "module_size") return {BuiltinOp::ProcessModuleSize, 2, BuiltinResult::Integer};
    if (shortName == "main_module") return {BuiltinOp::ProcessMainModule, 1, BuiltinResult::Address};

    if (shortName == "read") return {BuiltinOp::ProcessReadAuto, 2, BuiltinResult::Integer};
    if (shortName == "write") return {BuiltinOp::ProcessWriteAuto, 3, BuiltinResult::Integer};

    if (shortName == "read8") return {BuiltinOp::ProcessRead8, 2, BuiltinResult::Integer};
    if (shortName == "read16") return {BuiltinOp::ProcessRead16, 2, BuiltinResult::Integer};
    if (shortName == "read32") return {BuiltinOp::ProcessRead32, 2, BuiltinResult::Integer};
    if (shortName == "read64") return {BuiltinOp::ProcessRead64, 2, BuiltinResult::Integer};
    if (shortName == "write8") return {BuiltinOp::ProcessWrite8, 3, BuiltinResult::Integer};
    if (shortName == "write16") return {BuiltinOp::ProcessWrite16, 3, BuiltinResult::Integer};
    if (shortName == "write32") return {BuiltinOp::ProcessWrite32, 3, BuiltinResult::Integer};
    if (shortName == "write64") return {BuiltinOp::ProcessWrite64, 3, BuiltinResult::Integer};

    if (shortName == "read_float") return {BuiltinOp::ProcessReadFloat, 2, BuiltinResult::Float};
    if (shortName == "read_double") return {BuiltinOp::ProcessReadDouble, 2, BuiltinResult::Float};
    if (shortName == "write_float") return {BuiltinOp::ProcessWriteFloat, 3, BuiltinResult::Integer};
    if (shortName == "write_double") return {BuiltinOp::ProcessWriteDouble, 3, BuiltinResult::Integer};

    if (shortName == "read_bytes") return {BuiltinOp::ProcessReadBytes, 4, BuiltinResult::Integer};
    if (shortName == "write_bytes") return {BuiltinOp::ProcessWriteBytes, 4, BuiltinResult::Integer};

    if (shortName == "list") return {BuiltinOp::ProcessList, 0, BuiltinResult::StringArray};
    if (shortName == "id") return {BuiltinOp::ProcessPid, 1, BuiltinResult::Integer};
    if (shortName == "kill") return {BuiltinOp::ProcessKill, 1, BuiltinResult::Integer};

    return {};
}

inline bool isProcessBuiltinName(const std::string& name) {
    return lookupProcessBuiltin(name, true, false).op != BuiltinOp::None;
}

inline std::vector<BuiltinArgKind> processBuiltinArgs(BuiltinOp op) {
    switch (op) {
        case BuiltinOp::ProcessOpenName: return {BuiltinArgKind::Name};
        case BuiltinOp::ProcessOpenId: return {BuiltinArgKind::Value};
        case BuiltinOp::ProcessClose: return {BuiltinArgKind::Handle};
        case BuiltinOp::ProcessModuleBase:
        case BuiltinOp::ProcessModuleSize:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Name};
        case BuiltinOp::ProcessMainModule: return {BuiltinArgKind::Handle};
        case BuiltinOp::ProcessRead8:
        case BuiltinOp::ProcessRead16:
        case BuiltinOp::ProcessRead32:
        case BuiltinOp::ProcessRead64:
        case BuiltinOp::ProcessReadAuto:
        case BuiltinOp::ProcessReadFloat:
        case BuiltinOp::ProcessReadDouble:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Address};
        case BuiltinOp::ProcessWrite8:
        case BuiltinOp::ProcessWrite16:
        case BuiltinOp::ProcessWrite32:
        case BuiltinOp::ProcessWrite64:
        case BuiltinOp::ProcessWriteAuto:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Address, BuiltinArgKind::Value};
        case BuiltinOp::ProcessWriteFloat:
        case BuiltinOp::ProcessWriteDouble:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Address, BuiltinArgKind::FloatValue};
        case BuiltinOp::ProcessReadBytes:
        case BuiltinOp::ProcessWriteBytes:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Address,
                    BuiltinArgKind::Buffer, BuiltinArgKind::Count};
        case BuiltinOp::ProcessList: return {};
        case BuiltinOp::ProcessPid: return {BuiltinArgKind::Name};
        case BuiltinOp::ProcessKill: return {BuiltinArgKind::Handle};
        case BuiltinOp::ProcessFind:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Address,
                    BuiltinArgKind::Count, BuiltinArgKind::Name};
        case BuiltinOp::ColorHex: return {BuiltinArgKind::Value};
        case BuiltinOp::ColorRgb:
            return {BuiltinArgKind::Value, BuiltinArgKind::Value, BuiltinArgKind::Value};
        case BuiltinOp::ColorRgba:
            return {BuiltinArgKind::Value, BuiltinArgKind::Value,
                    BuiltinArgKind::Value, BuiltinArgKind::Value};
        case BuiltinOp::DrawBegin:
        case BuiltinOp::DrawPresent:
        case BuiltinOp::DrawWidth:
        case BuiltinOp::DrawHeight:
        case BuiltinOp::ProjX:
        case BuiltinOp::ProjY:
            return {};
        case BuiltinOp::DrawTarget:
            return {BuiltinArgKind::Name};
        case BuiltinOp::DrawAttach:
            return {BuiltinArgKind::Handle};
        case BuiltinOp::DrawLoadMatrix:
            return {BuiltinArgKind::Handle, BuiltinArgKind::Address};
        case BuiltinOp::DrawProject:
            return {BuiltinArgKind::FloatValue, BuiltinArgKind::FloatValue,
                    BuiltinArgKind::FloatValue};
        case BuiltinOp::DrawCircle:
            return {BuiltinArgKind::Value, BuiltinArgKind::Value,
                    BuiltinArgKind::Value, BuiltinArgKind::Value};
        case BuiltinOp::DrawLine:
        case BuiltinOp::DrawBox:
            return {BuiltinArgKind::Value, BuiltinArgKind::Value,
                    BuiltinArgKind::Value, BuiltinArgKind::Value,
                    BuiltinArgKind::Value};
        case BuiltinOp::None: return {};
    }
    return {};
}

inline BuiltinInfo lookupDrawBuiltin(const std::string& name,
                                     bool drawModuleActive,
                                     bool userDeclared) {
    if (userDeclared || !drawModuleActive) return {};

    if (name == "color" || name == "draw.color")
        return {BuiltinOp::ColorRgb, 3, BuiltinResult::Integer};
    if (name == "draw.begin") return {BuiltinOp::DrawBegin, 0, BuiltinResult::Integer};
    if (name == "draw.circle") return {BuiltinOp::DrawCircle, 4, BuiltinResult::Integer};
    if (name == "draw.line") return {BuiltinOp::DrawLine, 5, BuiltinResult::Integer};
    if (name == "draw.box") return {BuiltinOp::DrawBox, 5, BuiltinResult::Integer};
    if (name == "draw.present") return {BuiltinOp::DrawPresent, 0, BuiltinResult::Integer};
    if (name == "draw.target") return {BuiltinOp::DrawTarget, 1, BuiltinResult::Integer};
    if (name == "draw.attach") return {BuiltinOp::DrawAttach, 1, BuiltinResult::Integer};
    if (name == "draw.width") return {BuiltinOp::DrawWidth, 0, BuiltinResult::Integer};
    if (name == "draw.height") return {BuiltinOp::DrawHeight, 0, BuiltinResult::Integer};
    if (name == "draw.load_matrix") return {BuiltinOp::DrawLoadMatrix, 2, BuiltinResult::Integer};
    if (name == "draw.project") return {BuiltinOp::DrawProject, 3, BuiltinResult::Integer};
    if (name == "proj.x") return {BuiltinOp::ProjX, 0, BuiltinResult::Float};
    if (name == "proj.y") return {BuiltinOp::ProjY, 0, BuiltinResult::Float};
    return {};
}

inline bool isDrawBuiltinName(const std::string& name) {
    if (name == "color" || name == "draw.color" || name == "proj.x" || name == "proj.y")
        return true;
    return lookupDrawBuiltin(name, true, false).op != BuiltinOp::None;
}

inline BuiltinInfo refineColorBuiltin(std::size_t arity) {
    if (arity == 1) return {BuiltinOp::ColorHex, 1, BuiltinResult::Integer};
    if (arity == 3) return {BuiltinOp::ColorRgb, 3, BuiltinResult::Integer};
    if (arity == 4) return {BuiltinOp::ColorRgba, 4, BuiltinResult::Integer};
    return {};
}

inline const char* drawHelperSymbol(BuiltinOp op) {
    switch (op) {
        case BuiltinOp::ColorHex: return "kith_color_hex";
        case BuiltinOp::ColorRgb: return "kith_color_rgb";
        case BuiltinOp::ColorRgba: return "kith_color_rgba";
        case BuiltinOp::DrawBegin: return "kith_draw_begin";
        case BuiltinOp::DrawCircle: return "kith_draw_circle";
        case BuiltinOp::DrawLine: return "kith_draw_line";
        case BuiltinOp::DrawBox: return "kith_draw_box";
        case BuiltinOp::DrawPresent: return "kith_draw_present";
        case BuiltinOp::DrawTarget: return "kith_draw_target";
        case BuiltinOp::DrawAttach: return "kith_draw_attach";
        case BuiltinOp::DrawWidth: return "kith_draw_width_get";
        case BuiltinOp::DrawHeight: return "kith_draw_height_get";
        case BuiltinOp::DrawLoadMatrix: return "kith_draw_load_matrix";
        case BuiltinOp::DrawProject: return "kith_draw_project";
        case BuiltinOp::ProjX: return "kith_proj_x";
        case BuiltinOp::ProjY: return "kith_proj_y";
        default: return "";
    }
}

inline const char* processHelperSymbol(BuiltinOp op) {
    switch (op) {
        case BuiltinOp::ProcessOpenName: return "kith_process_open_by_name";
        case BuiltinOp::ProcessOpenId: return "kith_process_open_by_id";
        case BuiltinOp::ProcessClose: return "kith_process_close";
        case BuiltinOp::ProcessModuleBase: return "kith_process_module";
        case BuiltinOp::ProcessModuleSize: return "kith_process_module_size";
        case BuiltinOp::ProcessMainModule: return "kith_process_main_module";
        case BuiltinOp::ProcessRead8: return "kith_process_read8";
        case BuiltinOp::ProcessRead16: return "kith_process_read16";
        case BuiltinOp::ProcessRead32: return "kith_process_read32";
        case BuiltinOp::ProcessRead64: return "kith_process_read64";
        case BuiltinOp::ProcessReadAuto: return "kith_process_read_auto";
        case BuiltinOp::ProcessWrite8: return "kith_process_write8";
        case BuiltinOp::ProcessWrite16: return "kith_process_write16";
        case BuiltinOp::ProcessWrite32: return "kith_process_write32";
        case BuiltinOp::ProcessWrite64: return "kith_process_write64";
        case BuiltinOp::ProcessWriteAuto: return "kith_process_write_auto";
        case BuiltinOp::ProcessReadFloat: return "kith_process_read_float";
        case BuiltinOp::ProcessReadDouble: return "kith_process_read_double";
        case BuiltinOp::ProcessWriteFloat: return "kith_process_write_float";
        case BuiltinOp::ProcessWriteDouble: return "kith_process_write_double";
        case BuiltinOp::ProcessReadBytes: return "kith_process_read_bytes";
        case BuiltinOp::ProcessWriteBytes: return "kith_process_write_bytes";
        case BuiltinOp::ProcessList: return "kith_process_list";
        case BuiltinOp::ProcessPid: return "kith_process_id";
        case BuiltinOp::ProcessKill: return "kith_process_kill";
        case BuiltinOp::ProcessFind: return "kith_memory_find";
        case BuiltinOp::ColorHex:
        case BuiltinOp::ColorRgb:
        case BuiltinOp::ColorRgba:
        case BuiltinOp::DrawBegin:
        case BuiltinOp::DrawCircle:
        case BuiltinOp::DrawLine:
        case BuiltinOp::DrawBox:
        case BuiltinOp::DrawPresent:
        case BuiltinOp::DrawTarget:
        case BuiltinOp::DrawAttach:
        case BuiltinOp::DrawWidth:
        case BuiltinOp::DrawHeight:
        case BuiltinOp::DrawLoadMatrix:
        case BuiltinOp::DrawProject:
        case BuiltinOp::ProjX:
        case BuiltinOp::ProjY:
        case BuiltinOp::None: return "";
    }
    return "";
}
}
