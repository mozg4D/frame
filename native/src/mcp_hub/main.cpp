#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "ws_hub.hpp"
#include "mcp_json.hpp"
#include "mcp_register.hpp"

#include <fcntl.h>
#include <io.h>

#include <charconv>
#include <cstdio>
#include <optional>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace frame::mcp {

namespace {

constexpr std::string_view kProtocolVersion = "2025-03-26";
constexpr std::string_view kServerName = "frame-hub";
constexpr std::string_view kServerVersion = "0.1.0";

constexpr std::string_view kFrameGuide =
    "# Frame CAD Agent Guide\n"
    "- Units are millimetres (mm); coordinate system is right-handed Y-up (X length, Y vertical, Z width).\n"
    "- Use `frame_targets` first if multiple Frame.exe windows or PWA browser tabs may be open; pass `target` to disambiguate.\n"
    "- Prefer native parametric `Extrude`, watertight even-odd `spline_patch` (CAD mode), `Lathe`, `Sweep`, `Cloner`, `Symmetry`, and built-in hardware primitives (`bolt`, `nut`, `washer`) over raw polygon meshes.\n"
    "- `spline.replace` uses `{version: 2, vertices: {...}, segments: {...}, sequences: [...], freeHandles: []}` (sequences is an array).\n"
    "- Newly created `spline` cages default to a +90 deg X pivot (`orientEmptySpline`); set parent `spline_patch` rotation to `[-90, 0, 0]` to map cage `(x,y,z)` 1:1 to world `(+X,+Y,+Z)`.\n"
    "- `transform.apply({position})` positions an object's world pivot (not local origin); account for non-zero pivots when offsetting.\n"
    "- Matrix `Cloner` centers `count` copies symmetrically around its own position.\n"
    "- Use `frame_tools_search` to discover schemas for specialized tools (`spline.*`, `uv.*`, `physics.*`, `morph.*`, `render.*`, `programs.*`, `authorData.*`), then call them via `frame_call` or `frame_batch`.\n";

Json makeToolDef(std::string name, std::string desc, Json properties, std::vector<std::string> required = {}) {
    Json t = Json::makeObject();
    t.set("name", Json::makeString(std::move(name)));
    t.set("description", Json::makeString(std::move(desc)));

    // Always allow optional `target` routing parameter
    if (!properties.findKey("target")) {
        Json tp = Json::makeObject();
        tp.set("type", Json::makeString("string"));
        tp.set("description", Json::makeString("Optional Frame target ID, filename, or kind ('native'/'pwa') from frame_targets. Defaults to the last focused window."));
        properties.set("target", std::move(tp));
    }

    Json schema = Json::makeObject();
    schema.set("type", Json::makeString("object"));
    schema.set("properties", std::move(properties));
    if (!required.empty()) {
        Json reqArr = Json::makeArray();
        for (auto& r : required) reqArr.arrayVal.push_back(Json::makeString(std::move(r)));
        schema.set("required", std::move(reqArr));
    }
    t.set("inputSchema", std::move(schema));
    return t;
}

Json propStr(std::string desc) {
    Json p = Json::makeObject();
    p.set("type", Json::makeString("string"));
    p.set("description", Json::makeString(std::move(desc)));
    return p;
}

Json propObj(std::string desc) {
    Json p = Json::makeObject();
    p.set("type", Json::makeString("object"));
    p.set("description", Json::makeString(std::move(desc)));
    return p;
}

Json propArr(std::string desc) {
    Json p = Json::makeObject();
    p.set("type", Json::makeString("array"));
    p.set("description", Json::makeString(std::move(desc)));
    return p;
}

Json propBool(std::string desc) {
    Json p = Json::makeObject();
    p.set("type", Json::makeString("boolean"));
    p.set("description", Json::makeString(std::move(desc)));
    return p;
}

Json buildCuratedToolsList() {
    Json tools = Json::makeArray();

    // 1. frame_targets (Hub-local, no target arg needed)
    {
        Json t = Json::makeObject();
        t.set("name", Json::makeString("frame_targets"));
        t.set("description", Json::makeString("List all currently open Frame.exe native windows and browser PWA tabs connected to the local Hub."));
        Json schema = Json::makeObject();
        schema.set("type", Json::makeString("object"));
        schema.set("properties", Json::makeObject());
        t.set("inputSchema", std::move(schema));
        tools.arrayVal.push_back(std::move(t));
    }

    // 2. frame_tools_search
    {
        Json p = Json::makeObject();
        p.set("query", propStr("Optional case-insensitive keyword filter (e.g. 'spline', 'material', 'render', 'authorData'). Omit to list all tool names."));
        tools.arrayVal.push_back(makeToolDef("frame_tools_search",
            "Search all native/PWA frameAI tools and inspect their exact JSON parameter schemas.", std::move(p)));
    }

    // 3. frame_call
    {
        Json p = Json::makeObject();
        p.set("tool", propStr("Exact frameAI tool name (e.g. 'spline.replace', 'material.assign', 'scene.catalogue', 'authorData.get')."));
        p.set("args", propObj("JSON arguments object for the frameAI tool."));
        tools.arrayVal.push_back(makeToolDef("frame_call",
            "Invoke any Frame frameAI tool by canonical name.", std::move(p), {"tool"}));
    }

    // 4. frame_batch
    {
        Json p = Json::makeObject();
        p.set("calls", propArr("Ordered array of {tool, args} objects executed sequentially in one round-trip."));
        p.set("stopOnError", propBool("Stop batch on first error (default true)."));
        tools.arrayVal.push_back(makeToolDef("frame_batch",
            "Run multiple frameAI calls in a single round-trip.", std::move(p), {"calls"}));
    }

    // 5. scene_inspect
    tools.arrayVal.push_back(makeToolDef("scene_inspect",
        "Inspect scene hierarchy, object IDs/hashes, bounds, transforms, materials, selection, and build errors.", Json::makeObject()));

    // 6. scene_create
    {
        Json p = Json::makeObject();
        p.set("type", propStr("Object type: 'group', 'spline', 'spline_patch', 'extrude', 'lathe', 'sweep', 'cloner', 'symmetry', 'instance', 'bolt', 'nut', 'washer', 'cylinder', 'box', etc."));
        p.set("name", propStr("Optional object name."));
        p.set("parent", propStr("Optional parent object ID or hash."));
        p.set("params", propObj("Optional primitive/generator parameters."));
        tools.arrayVal.push_back(makeToolDef("scene_create",
            "Create a native Frame object, spline, generator, or hardware primitive.", std::move(p), {"type"}));
    }

    // 7. scene_update
    {
        Json p = Json::makeObject();
        p.set("id", propStr("Object ID or hash."));
        p.set("name", propStr("Optional new name."));
        p.set("parent", propStr("Optional new parent ID/hash."));
        p.set("visible", propBool("Optional visibility flag."));
        p.set("params", propObj("Optional parameters to update."));
        tools.arrayVal.push_back(makeToolDef("scene_update",
            "Update an object's metadata or parameters.", std::move(p), {"id"}));
    }

    // 8. scene_delete
    {
        Json p = Json::makeObject();
        p.set("ids", propArr("Array of object IDs or hashes to delete."));
        tools.arrayVal.push_back(makeToolDef("scene_delete",
            "Delete objects and their descendants using recoverable Undo.", std::move(p), {"ids"}));
    }

    // 9. transform_apply
    {
        Json p = Json::makeObject();
        p.set("ids", propArr("Array of object IDs or hashes."));
        p.set("position", propArr("Optional world [x, y, z] position in mm (moves world pivot)."));
        p.set("rotation", propArr("Optional Euler [rx, ry, rz] rotation in degrees."));
        p.set("size", propArr("Optional [sx, sy, sz] size/scale."));
        tools.arrayVal.push_back(makeToolDef("transform_apply",
            "Set world Position, Rotation, and/or Size on objects in one Undo step.", std::move(p), {"ids"}));
    }

    // 10. measure_gap
    {
        Json p = Json::makeObject();
        p.set("from", propStr("First object ID or hash."));
        p.set("to", propStr("Second object ID or hash."));
        p.set("direction", propArr("World direction vector [dx, dy, dz] (e.g. [0,1,0])."));
        tools.arrayVal.push_back(makeToolDef("measure_gap",
            "Measure signed separation between two parts projected along a world direction (mm).", std::move(p), {"from", "to", "direction"}));
    }

    // 11. docs_get
    tools.arrayVal.push_back(makeToolDef("docs_get",
        "Read the scene's embedded Markdown documentation and concurrency version.", Json::makeObject()));

    // 12. docs_update
    {
        Json p = Json::makeObject();
        p.set("version", propStr("Expected documentation version returned by docs_get."));
        p.set("text", propStr("Complete updated Markdown documentation text."));
        tools.arrayVal.push_back(makeToolDef("docs_update",
            "Replace the scene's embedded documentation at the expected version.", std::move(p), {"version", "text"}));
    }

    // 13. scene_save
    tools.arrayVal.push_back(makeToolDef("scene_save",
        "Save the current Frame .hash scene to disk.", Json::makeObject()));

    // 14. view_screenshot
    {
        Json p = Json::makeObject();
        p.set("focus", propStr("Optional object ID/hash to frame before capturing."));
        p.set("shading", propStr("Optional shading mode (e.g. 'solid-isoparms', 'solid', 'render')."));
        tools.arrayVal.push_back(makeToolDef("view_screenshot",
            "Capture the active Frame viewport and return it directly as an MCP image.", std::move(p)));
    }

    return tools;
}

Json makeRpcOk(const Json& id, Json result) {
    Json r = Json::makeObject();
    r.set("jsonrpc", Json::makeString("2.0"));
    r.set("id", id);
    r.set("result", std::move(result));
    return r;
}

Json makeRpcErr(const Json& id, int code, std::string msg) {
    Json r = Json::makeObject();
    r.set("jsonrpc", Json::makeString("2.0"));
    r.set("id", id);
    Json err = Json::makeObject();
    err.set("code", Json::makeInt(code));
    err.set("message", Json::makeString(std::move(msg)));
    r.set("error", std::move(err));
    return r;
}

Json makeToolTextResult(std::string text, bool isError = false) {
    Json res = Json::makeObject();
    Json content = Json::makeArray();
    Json item = Json::makeObject();
    item.set("type", Json::makeString("text"));
    item.set("text", Json::makeString(std::move(text)));
    content.arrayVal.push_back(std::move(item));
    res.set("content", std::move(content));
    if (isError) res.set("isError", Json::makeBool(true));
    return res;
}

std::string handleMcpRequest(FrameHubServer& hub, std::string_view rawJson) {
    Json req;
    if (!parseJson(rawJson, req) || !req.isObject()) {
        return dumpJson(makeRpcErr(Json::makeNull(), -32700, "Parse error"));
    }

    const Json* idPtr = req.findKey("id");
    const bool isNotification = (idPtr == nullptr);
    const Json id = isNotification ? Json::makeNull() : *idPtr;
    const std::string method = req.getString("method");
    const Json* params = req.findKey("params");

    if (method == "notifications/initialized" || method == "notifications/cancelled") {
        return {}; // Notifications get no reply
    }

    if (method == "ping") {
        return dumpJson(makeRpcOk(id, Json::makeObject()));
    }

    if (method == "initialize") {
        Json res = Json::makeObject();
        res.set("protocolVersion", Json::makeString(std::string(kProtocolVersion)));
        Json caps = Json::makeObject();
        caps.set("tools", Json::makeObject());
        caps.set("resources", Json::makeObject());
        res.set("capabilities", std::move(caps));
        Json info = Json::makeObject();
        info.set("name", Json::makeString(std::string(kServerName)));
        info.set("version", Json::makeString(std::string(kServerVersion)));
        res.set("serverInfo", std::move(info));
        res.set("instructions", Json::makeString(std::string(kFrameGuide)));
        return dumpJson(makeRpcOk(id, std::move(res)));
    }

    if (method == "tools/list") {
        Json res = Json::makeObject();
        res.set("tools", buildCuratedToolsList());
        return dumpJson(makeRpcOk(id, std::move(res)));
    }

    if (method == "resources/list") {
        Json res = Json::makeObject();
        Json list = Json::makeArray();
        Json r1 = Json::makeObject();
        r1.set("uri", Json::makeString("frame://guide"));
        r1.set("name", Json::makeString("Frame CAD Modeling Guide"));
        r1.set("mimeType", Json::makeString("text/markdown"));
        list.arrayVal.push_back(std::move(r1));
        res.set("resources", std::move(list));
        return dumpJson(makeRpcOk(id, std::move(res)));
    }

    if (method == "resources/read") {
        const std::string uri = params ? params->getString("uri") : "";
        if (uri == "frame://guide") {
            Json res = Json::makeObject();
            Json contents = Json::makeArray();
            Json item = Json::makeObject();
            item.set("uri", Json::makeString("frame://guide"));
            item.set("mimeType", Json::makeString("text/markdown"));
            item.set("text", Json::makeString(std::string(kFrameGuide)));
            contents.arrayVal.push_back(std::move(item));
            res.set("contents", std::move(contents));
            return dumpJson(makeRpcOk(id, std::move(res)));
        }
        return dumpJson(makeRpcErr(id, -32602, "Unknown resource URI: " + uri));
    }

    if (method == "tools/call") {
        if (!params || !params->isObject()) {
            return dumpJson(makeRpcErr(id, -32602, "Missing tools/call params"));
        }
        const std::string toolName = params->getString("name");
        Json args = Json::makeObject();
        if (const Json* a = params->findKey("arguments"); a && a->isObject()) args = *a;

        // Hub-local tool: frame_targets
        if (toolName == "frame_targets") {
            const auto targets = hub.listTargets();
            Json out = Json::makeObject();
            out.set("hubPort", Json::makeInt(hub.port()));
            out.set("attachUrl", Json::makeString("ws://127.0.0.1:" + std::to_string(hub.port()) + "/attach"));
            Json arr = Json::makeArray();
            for (const auto& t : targets) {
                Json tj = Json::makeObject();
                tj.set("id", Json::makeString(t.id));
                tj.set("kind", Json::makeString(t.kind));
                tj.set("name", Json::makeString(t.name));
                tj.set("file", Json::makeString(t.file));
                tj.set("pid", Json::makeInt(t.pid));
                tj.set("focused", Json::makeBool(t.focused));
                arr.arrayVal.push_back(std::move(tj));
            }
            out.set("targets", std::move(arr));
            return dumpJson(makeRpcOk(id, makeToolTextResult(dumpJson(out, 2))));
        }

        // Extract optional `target` routing parameter before forwarding to Frame
        const std::string targetSel = args.getString("target");
        Json cleanArgs = Json::makeObject();
        for (const auto& [k, v] : args.objectVal) {
            if (k != "target") cleanArgs.set(k, v);
        }

        // Build frameAI payload
        Json payload = Json::makeObject();
        if (toolName == "frame_tools_search") {
            payload.set("op", Json::makeString("listTools"));
        } else if (toolName == "frame_call") {
            const std::string subTool = cleanArgs.getString("tool");
            payload.set("op", Json::makeString("call"));
            payload.set("tool", Json::makeString(subTool));
            if (const Json* sub = cleanArgs.findKey("args"); sub && sub->isObject()) payload.set("args", *sub);
            else payload.set("args", Json::makeObject());
        } else if (toolName == "frame_batch") {
            payload.set("op", Json::makeString("batch"));
            if (const Json* c = cleanArgs.findKey("calls"); c && c->isArray()) {
                payload.set("calls", *c);
            } else {
                payload.set("calls", Json::makeArray());
            }
            payload.set("stopOnError", Json::makeBool(cleanArgs.getBool("stopOnError", true)));
        } else {
            // Convert underscore MCP tool name -> canonical dot frameAI tool name
            std::string canonical = toolName;
            for (char& c : canonical) if (c == '_') c = '.';
            payload.set("op", Json::makeString("call"));
            payload.set("tool", Json::makeString(canonical));
            payload.set("args", std::move(cleanArgs));
        }

        Json result;
        std::string err, chosenId;
        if (!hub.dispatchToTarget(targetSel, payload, result, err, chosenId)) {
            return dumpJson(makeRpcOk(id, makeToolTextResult(err, true)));
        }

        // Post-filter for frame_tools_search (supports both PWA raw array and native {"tools":[...]})
        if (toolName == "frame_tools_search") {
            const Json* toolsArrPtr = result.isArray() ? &result : (result.isObject() ? result.findKey("tools") : nullptr);
            const std::string q = net::toLowerAscii(args.getString("query"));
            if (toolsArrPtr && toolsArrPtr->isArray()) {
                if (!q.empty()) {
                    Json filtered = Json::makeArray();
                    for (const auto& item : toolsArrPtr->arrayVal) {
                        const std::string rawName = item.getString("name");
                        const std::string nm = net::toLowerAscii(rawName);
                        const std::string ds = net::toLowerAscii(item.getString("description"));
                        if (nm.find(q) != std::string::npos || ds.find(q) != std::string::npos) {
                            filtered.arrayVal.push_back(item);
                        }
                    }
                    result = std::move(filtered);
                } else {
                    Json compact = Json::makeArray();
                    for (const auto& item : toolsArrPtr->arrayVal) {
                        const std::string rawName = item.getString("name");
                        Json c = Json::makeObject();
                        c.set("name", Json::makeString(rawName));
                        c.set("description", Json::makeString(item.getString("description")));
                        compact.arrayVal.push_back(std::move(c));
                    }
                    result = std::move(compact);
                }
            }
        }

        // Special case: view_screenshot returns native MCP ImageContent when target provides base64 data
        if (toolName == "view_screenshot" && result.isObject() && result.findKey("data") && result.findKey("mimeType")) {
            Json res = Json::makeObject();
            Json content = Json::makeArray();
            Json img = Json::makeObject();
            img.set("type", Json::makeString("image"));
            img.set("mimeType", Json::makeString(result.getString("mimeType")));
            img.set("data", Json::makeString(result.getString("data")));
            content.arrayVal.push_back(std::move(img));
            res.set("content", std::move(content));
            return dumpJson(makeRpcOk(id, std::move(res)));
        }

        // Native replies carry the frameAI envelope, including batch preflight errors.
        const bool failed = result.isObject() && !result.getBool("ok", true);
        return dumpJson(makeRpcOk(id, makeToolTextResult(dumpJson(result), failed)));
    }

    if (isNotification) return {};
    return dumpJson(makeRpcErr(id, -32601, "Method not found: " + method));
}

std::string getSelfExeUtf8() {
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD n = ::GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0) return {};
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(needed), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace
} // namespace frame::mcp

int main(int argc, char** argv) {
    using namespace frame::mcp;

    bool installOnly = false;
    bool daemonOnly = false;
    std::optional<std::uint16_t> requestedPort;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--install-mcp") installOnly = true;
        else if (arg == "--daemon") daemonOnly = true;
        else if (arg.starts_with("--port=")) {
            const auto value = arg.substr(7);
            std::uint16_t port = 0;
            const auto end = value.data() + value.size();
            const auto [ptr, ec] = std::from_chars(value.data(), end, port);
            if (requestedPort || ec != std::errc{} || ptr != end || (port && port < 1024)) {
                std::fprintf(stderr, "[frame-hub] Expected a single --port=0 or --port=1024..65535\n");
                return 2;
            }
            requestedPort = port;
        }
    }

    if (installOnly) {
        const std::string self = getSelfExeUtf8();
        const RegisterReport rep = installMcpConfigs(self);
        Json out = Json::makeObject();
        out.set("hubExe", Json::makeString(self));
        auto toArr = [](const std::vector<std::string>& v) {
            Json a = Json::makeArray();
            for (const auto& s : v) a.arrayVal.push_back(Json::makeString(s));
            return a;
        };
        out.set("updated", toArr(rep.updated));
        out.set("unchanged", toArr(rep.unchanged));
        out.set("skipped", toArr(rep.skipped));
        out.set("errors", toArr(rep.errors));
        std::printf("%s\n", dumpJson(out, 2).c_str());
        return rep.errors.empty() ? 0 : 1;
    }

    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::fprintf(stderr, "[frame-hub] WSAStartup failed\n");
        return 1;
    }

    // Keep stdout strictly binary UTF-8 for clean JSON-RPC framing
    ::_setmode(::_fileno(stdin), _O_BINARY);
    ::_setmode(::_fileno(stdout), _O_BINARY);

    FrameHubServer hub;
    hub.setMcpHandler([&hub](std::string_view req) { return handleMcpRequest(hub, req); });

    std::uint16_t hubPort = kDefaultHubPort;
    bool isLeader = false;
    if (!hub.startOrDetectExisting(hubPort, isLeader, requestedPort)) {
        std::fprintf(stderr, "[frame-hub] Failed binding or locating Frame Hub on ports %u..%u\n",
                     static_cast<unsigned>(requestedPort.value_or(kDefaultHubPort)),
                     static_cast<unsigned>(requestedPort.value_or(kDefaultHubPort + kMaxHubPortOffset)));
        ::WSACleanup();
        return 1;
    }

    std::fprintf(stderr, "[frame-hub] Ready (%s) on 127.0.0.1:%u\n",
                 isLeader ? "leader" : "proxy", hubPort);

    if (daemonOnly) {
        if (!isLeader) {
            std::fprintf(stderr, "[frame-hub] Another leader is already running on 127.0.0.1:%u\n", hubPort);
            ::WSACleanup();
            return 0;
        }
        while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    // Standard MCP stdio newline-delimited JSON-RPC 2.0 loop
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        std::string reply;
        if (isLeader) {
            reply = handleMcpRequest(hub, line);
        } else {
            int status = 0;
            if (!net::httpPostLoopback(hubPort, "/mcp", line, reply, status)) {
                // Leader exited or crashed — try promoting ourselves to leader seamlessly!
                if (hub.startOrDetectExisting(hubPort, isLeader, requestedPort) && isLeader) {
                    std::fprintf(stderr, "[frame-hub] Promoted to leader on 127.0.0.1:%u\n", hubPort);
                    reply = handleMcpRequest(hub, line);
                } else {
                    Json req;
                    Json id = Json::makeNull();
                    if (parseJson(line, req) && req.findKey("id")) id = *req.findKey("id");
                    reply = dumpJson(makeRpcErr(id, -32000, "Lost connection to local Frame Hub"));
                }
            }
        }

        if (!reply.empty()) {
            std::fwrite(reply.data(), 1, reply.size(), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }
    }

    hub.stop();
    ::WSACleanup();
    return 0;
}
