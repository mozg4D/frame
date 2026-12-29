"""Project portable C++ functions into synchronous JS storage adapters."""
import re


def value_wire(source, namespace="frame::hash::wire"):
    """Inline the portable operations into hosts that start before WASM."""
    body = source.split("namespace " + namespace + " {", 1)[1].split("\n} // namespace", 1)[0].strip()
    body = re.sub(r"^(?://.*|template<class \w+>)\n", "", body, flags=re.M)

    def signature(match):
        args = ", ".join(p.split()[-1] for p in match[2].split(", ") if p)
        return f"function {match[1]}({args}) {{"

    # Only declarations differ. Keep all decisions, calls and expressions verbatim.
    body = re.sub(r"^(?:inline constexpr )?(?:int|i64|void|bool|auto) (\w+)\(([^()]*)\) \{",
                  signature, body, flags=re.M)
    body = body.replace("const auto ", "const ")
    body = re.sub(r"\b(?:i64|u64|int) (\w+) =", r"let \1 =", body)
    return "\n".join("    " + line if line else "" for line in body.splitlines())
