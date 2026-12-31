"""Read the declarative constexpr subset in the portable command catalogue.

Only the JS discovery projection and the source audit need this build tool.
There are no runtime files to load and no second list of command arguments.
"""
import json
from pathlib import Path
import re


def read_catalog(source):
    if "kMaxExactTimelineFrame" in source:
        types_hdr = (Path(__file__).resolve().parents[1] / "src/core/types.hpp").read_text(encoding="utf-8")
        maximum = re.search(r"kMaxExactTimelineFrame\s*=\s*(\d+)(?:\.0)?;", types_hdr)[1]
        source = source.replace("kMaxExactTimelineFrame", maximum)
    if "TimelineState::maxExactFrame" in source:
        timeline = (Path(__file__).resolve().parents[1] / "src/scene/animation.hpp").read_text(encoding="utf-8")
        maximum = re.search(r"static constexpr f64 maxExactFrame = (\d+)(?:\.0)?;", timeline)[1]
        source = source.replace("TimelineState::maxExactFrame", maximum)
    tokens = {key: json.loads('[' + entries.rstrip().rstrip(',') + ']') for key, entries in
              re.findall(r'constexpr std::string_view (\w+)\[\] = \{([^{}]+)\};', source)}
    if "view::kShadingTokens" in source:
        header = (Path(__file__).resolve().parents[1] / "src/editor/view_state.hpp").read_text(encoding="utf-8")
        entries = re.search(r"kShadingTokens\{([^{}]+)\}", header)[1]
        tokens["view::kShadingTokens"] = json.loads("[" + entries.rstrip().rstrip(",") + "]")
    choices = {key: re.findall(r'&(\w+)', entries) for key, entries in
               re.findall(r'constexpr const Rule\* (\w+)\[\] = \{([^{}]+)\};', source)}
    properties = {}
    for key, entries in re.findall(r'constexpr Property (\w+)\[\] = \{(.*?)\n\};', source, re.S):
        prop = re.compile(r'\{"([\w. -]+)", &(\w+)(?:, (true|false))?(?:, Binding::(?:Entity|Entities|Vector|Value))?\},')
        fields = prop.findall(entries)
        if prop.sub('', entries).strip() or len({p[0] for p in fields}) != len(fields):
            raise ValueError(f"Invalid or duplicate command property in {key}")
        properties[key] = fields

    rules = {}
    for name, args in re.findall(r'constexpr Rule (\w+)\{([^{}]*)\};', source):
        opts = dict(arg.lstrip('.').split(' = ') for arg in args.split(', ') if arg)
        schema = {}
        types = [opts.pop(key).removeprefix("Type::").lower() for key in ("type", "alternate") if key in opts]
        if types:
            schema["type"] = types[0] if len(types) == 1 else types
        if "object" in types:
            props = properties[opts.pop("properties")] if "properties" in opts else []
            schema["properties"] = {key: rules[child] for key, child, _ in props}
            schema["additionalProperties"] = opts.pop("open", "false") == "true"
            required = [key for key, _, req in props if req == "true"]
            if required:
                schema["required"] = required
        if "item" in opts:
            schema["items"] = rules[opts.pop("item").removeprefix("&")]
        if "tokens" in opts:
            schema["enum"] = tokens[opts.pop("tokens")]
        if "choices" in opts:
            schema["anyOf"] = [rules[k] for k in choices[opts.pop("choices")]]
        for key in ("maxCount", "minCount"):
            if key in opts:
                schema[key[:3] + ("Items" if "array" in types else "Length")] = int(opts.pop(key))
        for key, prefix in (("high", "max"), ("low", "min")):
            if key not in opts:
                continue
            attr = prefix + "imum"
            if opts.pop("exclusive" + key.title(), "false") == "true":
                attr = "exclusive" + attr.title()
            schema[attr] = json.loads(opts.pop(key))
        if opts or name in rules:
            raise ValueError(f"Unsupported or duplicate rule {name} {opts}")
        rules[name] = schema
    rows = re.findall(r'\{Operation::(\w+), "([\w.]+)", ([\w |]+), ResultType::\w+,\s*'
                      r'R"help\((.*?)\)help", &(\w+)\},', source, re.S)
    if not rows or len(rows) != source.count("{Operation::") or len(set(row[1] for row in rows)) != len(rows):
        raise ValueError("Incomplete portable command catalogue")
    return [(op, name, flags, description, rules[rule]) for op, name, flags, description, rule in rows]
