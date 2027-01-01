"""Generate the synchronous web material binding from the compiled record layout."""
import re


def material_binding(record, edits, html):
    # Reject unsupported declarations instead of silently dropping an ABI field.
    def block(text, start, end):
        if text.count(start) != 1:
            raise ValueError("Expected one material declaration: " + start)
        tail = text.split(start, 1)[1]
        return tail[:tail.index(end)]

    record = re.sub(r"//[^\n]*", "", record)
    body = block(record, 'std::string name = "Material";', "std::array<u32, kMapSlotCount>")
    fields = {}
    types = []
    for item in body.strip().removesuffix(";").split(";"):
        match = re.fullmatch(r"\s*(f64|u32)\s+(\w+)\s*=\s*(\d+(?:\.\d+)?)\s*", item)
        if not match or match[2] in fields:
            raise ValueError("Unsupported material member " + item)
        types.append(match[1])
        fields[match[2]] = match[3].removesuffix(".0")
    order = block(record, "return visit(", ");")
    if [s.strip() for s in order.split(",")] != ["m." + k for k in fields]:
        raise ValueError("MaterialRecord field order differs from the HASH parameter visitor")
    if types != ["f64"] * 8 + ["u32"] * 5 + ["f64"] * 7:
        raise ValueError("Unexpected HASH or editor session material layout")
    core = list(fields)[:8]
    extra = list(fields)[8:]
    coded = [k for k, t in zip(fields, types) if t == "u32"]
    real = [k for k, t in zip(fields, types) if t == "f64"]
    label = block(record, 'std::string_view generatedName = "', '";')
    if not re.fullmatch(r"\w+", label):
        raise ValueError("Unsupported generated material label")

    enum = block(record, "enum MaterialMapSlot : u32 {", "};")
    slots = {}
    for number, entry in enumerate(enum.strip().removesuffix(",").split(",")):
        match = re.fullmatch(r"\s*kMap(\w+)\s*=\s*(\d+)\s*", entry)
        if not match or int(match[2]) != number or match[1] in slots:
            raise ValueError("Invalid material map slot " + entry)
        name = match[1]
        slots[name] = name[:1].lower() + name[1:] + "Asset"
    if len(slots) != 9 or list(slots)[-1] != "SlotCount":
        raise ValueError("Unexpected map slot ABI")
    del slots["SlotCount"]
    channels = dict(re.findall(r"case kMap(\w+):\s*return &material\.(\w+);", record))
    if sorted(channels.values()) != sorted(coded[:-1]) or any(
            k not in slots or v != slots[k].removesuffix("Asset") + "Channel" for k, v in channels.items()):
        raise ValueError("Material texture channels differ from channelField")

    # Only the UI buttons have a data-map spelling. Derive their slots
    # through the same aliases as the public material.texture operation.
    aliases = {}
    for clause, name in re.findall(r"if \((s == [^\n]+)\) outSlot = kMap(\w+);", edits):
        for token in re.findall(r's == "(\w+)"', clause):
            if token in aliases or name not in slots:
                raise ValueError("Unknown or ambiguous material slot " + token)
            aliases[token] = name
    buttons = {}
    start = html.index("<body>")
    controls_html = html[start:html.index("<script", start)]
    for button in re.findall(r'<button\b[^>]*class="me-tex-btn"[^>]*>', controls_html):
        tag = re.search(r'data-map="(\w+)"', button)
        key = tag[1] if tag else "map"
        name = aliases.get(key.lower())
        if not name or name in buttons:
            raise ValueError("Unknown or duplicate material texture button " + key)
        buttons[name] = key
    if slots.keys() - buttons.keys() != {"MetalRough"}:
        raise ValueError("Expected one material texture button per independent map")

    def defaults(keys):
        return "{" + ",".join(k + ":" + fields[k] for k in keys) + "}"

    controls = []
    for i, name in enumerate(slots):
        if name in buttons:
            channel = "," + repr(channels[name]) if name in channels else ""
            controls.append(f"{buttons[name]}:[frameMapFields[{i}]{channel}]")
    lines = [
        f"const frameDefaultMaterialName={label!r};",
        f"const frameMaterialBase={defaults(core)};",
        f"const frameMaterialDefaults={defaults(extra)};",
        "const frameMaterialKeys=Object.keys(frameMaterialBase).concat(Object.keys(frameMaterialDefaults));",
        f"const frameMaterialCodes=frameMaterialKeys.slice({len(core)},{len(core)+len(coded)});",
        "const frameMapFields=[" + ",".join(map(repr, slots.values())) + "];",
        "const frameTextureSlots={" + ",".join(controls) + "};",
    ]

    # Direct property accesses avoid transient arrays, dynamic lookups and
    # differences between the HASH order and the session's two numeric groups.
    def value(k):
        if fields[k] == "0":
            return "m." + k
        source = "frameMaterialBase" if k in core else "frameMaterialDefaults"
        return f"(m.{k}??{source}.{k})"

    lines.append("function frameMaterialValues(m,out=new Float64Array(frameMaterialKeys.length),i=0){")
    for i in range(0, len(fields), 4):
        entries = []
        for k in list(fields)[i:i+4]:
            fallback = "0" if k in core or fields[k] == "0" else "frameMaterialDefaults." + k
            entries.append(f"out[i++]=m.{k}??{fallback};")
        lines.append("  " + "".join(entries))
    lines.extend(["  return out;", "}"])
    lines.append("function frameWriteMaterial(w,m){")
    for keys, call in [(real, "w.f64(+{}||0);"), (coded, "w.u32({}>>>0);")]:
        for i in range(0, len(keys), 4):
            lines.append("  " + "".join(call.format(value(k)) for k in keys[i:i+4]))
    lines.extend(["}", "function frameReadMaterial(r,uid,name,flags){",
                  "  return {uid,name,isDefault:!!(flags&1),isRuntimeExternal:!!(flags&2),"])
    for keys, call in [(real, "r.f64()"), (coded, "r.u32()")]:
        for i in range(0, len(keys), 5):
            lines.append("    " + "".join(f"{k}:{call}," for k in keys[i:i+5]))
    lines.extend(["    mapAssets:new Uint32Array(frameMapFields.length),mapGuids:new Array(frameMapFields.length)};", "}"])
    return "\n".join(lines)
