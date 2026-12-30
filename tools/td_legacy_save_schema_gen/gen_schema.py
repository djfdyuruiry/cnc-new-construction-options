#!/usr/bin/env python3
"""Generate a LegacySchema header from a pinned upstream TD95 checkout.

Models the 32-bit Win32 ABI used by the original Watcom build:
  - 4-byte pointers and vtables (vtable prefix for polymorphic classes)
  - alignment: char/bool 1, short 2, int/long/float/enum/pointer 4
  - bitfields packed into 4-byte units
  - TARGET = unsigned short (2), CELL = signed short (2), COORDINATE = unsigned long (4)

This runs on any host (pure text parsing). Its output is only trustworthy
after validation: the generated `total_size` values must recompute the
upstream SAVEGAME_VERSION sum for the pinned revision, and ideally be
cross-checked with an MSVC sizeof dump on the Windows VM. Unsupported
constructs (nested types by value, doubles, unions) are reported, not guessed.

Usage:
    gen_schema.py <upstream_dir> <output_header> [--validate-version 0x1001897]
"""

import re
import sys
from pathlib import Path

# Target ABI: "watcom" (TD95, -p1, enums packed by range, vtable trails
# the first base class) or "msvc" (Remaster, /Zp1, enums 4 bytes unless an
# explicit underlying type is given, vtable at offset 0). Set by main().
ABI = "watcom"

# Primitive sizes / alignments under the 32-bit ABI.
PRIMITIVES = {
    "char": (1, 1), "signed char": (1, 1), "unsigned char": (1, 1),
    "unsigned": (4, 1), "signed": (4, 1),
    "bool": (1, 1), "short": (2, 1), "signed short": (2, 1), "unsigned short": (2, 1),
    "int": (4, 1), "signed int": (4, 1), "unsigned int": (4, 1),
    "long": (4, 1), "signed long": (4, 1), "unsigned long": (4, 1),
    "long long": (8, 1), "signed long long": (8, 1), "unsigned long long": (8, 1),
    "__int64": (8, 1), "unsigned __int64": (8, 1),
    "float": (4, 1), "enum": (4, 1),
}
TYPEDEFS = {
    "TARGET": ("unsigned short", "target"),
    "CELL": ("signed short", "int16"),
    "COORDINATE": ("unsigned long", "uint32"),
    "BYTE": ("unsigned char", "uint8"),
    "WORD": ("unsigned short", "uint16"),
    "LONG": ("long", "int32"),
    "DWORD": ("unsigned long", "uint32"),
}


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def _eval_preprocessor_if(expr: str, defined: set) -> bool:
    """Evaluate the subset of #if expressions used in the TD95 headers."""
    expr = expr.strip()
    if ABI == "msvc":
        expr = re.sub(r"\b_MSC_VER\b", "1915", expr)  # v141 (VS2017)
    if expr in ("0",):
        return False
    if expr in ("1",):
        return True
    # Substitute defined()/!defined() and bare identifiers.
    def _defined_sub(match):
        return "1" if match.group(1) in defined else "0"
    expr = re.sub(r"defined\s*\(\s*(\w+)\s*\)", _defined_sub, expr)
    expr = re.sub(r"defined\s+(\w+)", _defined_sub, expr)
    expr = re.sub(r"\b([A-Za-z_]\w*)\b", lambda m: "1" if m.group(1) in defined else "0", expr)
    if not re.fullmatch(r"[0-9!&|()<>!=+\-*/% ]+", expr):
        return False
    try:
        return bool(eval(expr, {"__builtins__": {}}, {}))  # noqa: S307 - sanitized above
    except Exception:
        return False


def strip_preprocessor(text: str) -> str:
    """Drop preprocessor lines and inactive conditional branches.

    The TD95 build is Watcom 32-bit: __cplusplus and _CC_WATCOM_ are
    defined; game/feature macros (OBSOLETE, CHEAT_KEYS, ...) are not.
    The Remaster build is MSVC v141 Win32: __cplusplus, _MSC_VER,
    _WIN32, WIN32, _WINDOWS and _USRDLL are defined.
    #define directives encountered in active code update the defined set,
    so include guards behave correctly.
    """
    if ABI == "msvc":
        # USE_RA_AI is #defined unconditionally in DEFINES.H, which is
        # included before every class header; per-header processing
        # would otherwise drop the RA-AI members it gates.
        defined = {"__cplusplus", "_MSC_VER", "_WIN32", "WIN32", "_WINDOWS",
                   "_USRDLL", "TRUE_FALSE_DEFINED", "USE_RA_AI"}
    else:
        defined = {"__cplusplus", "_CC_WATCOM_"}
    out, stack = [], []  # stack entries: [parent_active, branch_taken, active]
    active = True
    for line in text.splitlines():
        stripped = line.lstrip()
        if stripped.startswith("#"):
            directive = re.match(r"#\s*(\w+)\s*(.*)", stripped)
            if not directive:
                continue
            name, arg = directive.group(1), directive.group(2).strip()
            if name == "ifdef":
                cond = arg.split()[0] in defined if arg else False
                stack.append([active, cond, active and cond])
                active = stack[-1][2]
            elif name == "ifndef":
                cond = arg.split()[0] not in defined if arg else True
                stack.append([active, cond, active and cond])
                active = stack[-1][2]
            elif name == "if":
                cond = _eval_preprocessor_if(arg, defined)
                stack.append([active, cond, active and cond])
                active = stack[-1][2]
            elif name == "elif":
                if stack:
                    parent, taken, _ = stack[-1]
                    cond = (not taken) and _eval_preprocessor_if(arg, defined)
                    stack[-1] = [parent, taken or cond, parent and cond]
                    active = stack[-1][2]
            elif name == "else":
                if stack:
                    parent, taken, _ = stack[-1]
                    stack[-1] = [parent, True, parent and not taken]
                    active = stack[-1][2]
            elif name == "endif":
                if stack:
                    stack.pop()
                    active = stack[-1][2] if stack else True
            elif name == "define" and active:
                if arg:
                    defined.add(arg.split()[0])
            elif name == "undef" and active:
                defined.discard(arg.split()[0] if arg else "")
            continue
        if active:
            out.append(line)
    return "\n".join(out)


def find_class_body(text: str, class_name: str):
    """Return (bases, body) for the first real definition of class_name."""
    pattern = re.compile(rf"\bclass\s+{re.escape(class_name)}\b\s*(?::\s*([^{{]+?))?\s*\{{")
    match = pattern.search(text)
    if not match:
        return None, None
    depth = 0
    for i in range(match.end() - 1, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return match.group(1), text[match.end():i]
    return None, None


def split_statements(body: str):
    """Split class body into top-level statements at ';' with depth 0.

    Brace blocks (function bodies, nested types) are returned as one
    statement ending at the matching '}'.
    """
    statements, current, depth = [], [], 0
    for ch in body:
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        current.append(ch)
        if depth == 0 and ch == ";":
            statements.append("".join(current))
            current = []
        elif depth == 0 and ch == "}":
            # end of a nested block; treat as a statement boundary
            pass
    tail = "".join(current).strip()
    if tail:
        statements.append(tail)
    return statements


def parse_array_suffix(suffix: str, constants):
    """Total element count for a (possibly multi-dimensional) `[..][..]` suffix."""
    if not suffix:
        return 1
    total = 1
    for inner in re.findall(r"\[([^\]]*)\]", suffix):
        inner = inner.strip()
        if inner.isdigit():
            total *= int(inner)
        elif inner in constants:
            total *= constants[inner]
        elif inner.split("::")[-1] in constants:
            total *= constants[inner.split("::")[-1]]
        else:
            return None
    return total


def parse_member(statement: str):
    """Parse one data-member statement. Returns (type_tokens, declarators, bit_width) or None."""
    s = statement.strip().rstrip(";").strip()
    # Drop leading access labels glued onto the statement.
    s = re.sub(r"^(?:public|private|protected)\s*:\s*", "", s)
    if not s or s in ("public:", "private:", "protected:"):
        return None
    if s.startswith(("friend ", "typedef ", "static ", "using ")):
        return None
    if "{" in s or "(" in s:
        # function declaration/definition or nested type: not a data member
        return None
    # Bitfield: `unsigned Name:bits;` (checked before stripping initializers).
    bit_width = None
    bm = re.match(r"^(.*?)([A-Za-z_]\w*)\s*:\s*(\d+)\s*;?\s*$", s, flags=re.S)
    if bm:
        return re.sub(r"\s+", " ", bm.group(1).strip()), [(bm.group(2), None)], int(bm.group(3))
    # strip initializer
    s = re.sub(r"=\s*[^;]*$", "", s)
    # split declarators on top-level commas
    parts, depth, current = [], 0, []
    for ch in s:
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append("".join(current))
            current = []
        else:
            current.append(ch)
    parts.append("".join(current))
    first = parts[0].strip()
    m = re.match(r"^(.*?)([A-Za-z_]\w*)\s*((?:\[[^\]]*\])*)\s*$", first, flags=re.S)
    if not m:
        return None
    type_tokens = re.sub(r"\s+", " ", m.group(1).strip())
    declarators = [(m.group(2), m.group(3) or None)]
    for extra in parts[1:]:
        em = re.match(r"^\s*\*?\s*([A-Za-z_]\w*)\s*((?:\[[^\]]*\])*)\s*$", extra)
        if not em:
            return None
        declarators.append((em.group(1), em.group(2) or None))
    return type_tokens, declarators, None


def normalize_type(type_tokens: str, enum_sizes=None):
    """Return (kind, size, align, extra) or None if unsupported."""
    tokens = " ".join(w for w in type_tokens.split() if w not in ("const", "volatile"))
    is_pointer = "*" in tokens
    tokens = tokens.replace("*", " ").strip()
    tokens = " ".join(tokens.split())
    if is_pointer:
        # Pointers are 4-byte slots, whatever the pointee type (including
        # primitive pointees like `unsigned char const *`).
        return "CodedPointer", 4, 1, None
    if tokens in PRIMITIVES:
        size, align = PRIMITIVES[tokens]
        kind = {"char": "Int8", "signed char": "Int8", "unsigned char": "UInt8",
                "bool": "Bool", "short": "Int16", "signed short": "Int16",
                "unsigned short": "UInt16", "int": "Int32", "signed int": "Int32",
                "unsigned": "UInt32", "signed": "Int32",
                "unsigned int": "UInt32", "long": "Int32", "signed long": "Int32",
                "unsigned long": "UInt32", "long long": "Int64", "signed long long": "Int64",
                "unsigned long long": "UInt64", "__int64": "Int64", "unsigned __int64": "UInt64",
                "float": "Float32", "enum": "Int32"}[tokens]
        return kind, size, align, None
    if tokens in TYPEDEFS:
        base, _ = TYPEDEFS[tokens]
        size, align = PRIMITIVES[base]
        if tokens == "TARGET":
            return "Target", size, align, None
        return PRIMITIVES and {"signed short": "Int16", "unsigned short": "UInt16",
                               "unsigned long": "UInt32", "unsigned char": "UInt8",
                               "long": "Int32"}[base], size, align, None
    if is_pointer:
        # All pointers are 4-byte slots; coded vs type-ref refined later.
        return "CodedPointer", 4, 1, None
    # Template instantiation: lay out the template class itself.
    if "<" in tokens:
        base_name = tokens.split("<", 1)[0].strip()
        return "NestedClass", 4, 1, base_name
    if tokens.endswith("Class") and tokens != "FileClass":
        return "NestedClass", 4, 1, tokens  # handled by caller (by-value class)
    # Any other named type (HousesType, StructType, ...) is an enum,
    # packed by Watcom to the smallest integral type holding its values.
    size = (enum_sizes or {}).get(tokens, 4)
    return "Enum", size, 1, tokens


class Layout:
    def __init__(self, name):
        self.name = name
        self.fields = []  # dicts: offset, size, kind, json_name, count, enum_table
        self.synthetic_enums = {}  # "Class::Field" -> {ordinal: member name}
        self.total_size = 0
        self.polymorphic = False
        self.warnings = []
        self.max_align = 1
        # (base_name, offset_delta, field_count) for each base, in order.
        # Base fields were copied into `fields` shifted by offset_delta
        # (running base offset, minus 4 for a polymorphic base under
        # MSVC, whose own layout reserves a vptr slot at offset 0).
        # field_count counts every entry appended for that base,
        # including a synthetic VTable entry. emit_header uses this to
        # splice shared base-class field blocks instead of re-emitting
        # every base field in every derived class.
        self.base_chain = []
        # Set when the MSVC end-of-layout pass inserted a vptr at offset 0
        # and shifted every field by +4 (the base_chain deltas and the
        # base-field prefix length then need +4 / +1 respectively).
        self.msvc_vptr_shifted = False


def eval_define_expr(expr, constants):
    """Evaluate a simple integer #define expression, or return None."""
    expr = re.sub(r"//.*$", "", expr).strip()
    if not re.fullmatch(r"[0-9A-Za-z_+\-*/%<>() ]+", expr):
        return None
    tokens = re.findall(r"\d+|[A-Za-z_]\w*|<<|>>|[-+*/%()]", expr)
    # Reject anything other than numbers, known constants and operators.
    if any(t.isalpha() and t not in constants for t in tokens):
        return None
    try:
        return int(eval(expr, {"__builtins__": {}}, dict(constants)))  # noqa: S307 - sanitized above
    except Exception:
        return None


def load_constants(source_dir):
    """Numeric #define values and enum constants from all headers.

    Returns (constants, enum_sizes) where enum_sizes maps enum type name to
    its Watcom-packed storage size (1, 2 or 4 bytes by value range).
    """
    constants = {}
    enum_sizes = {}
    per_header = {}
    expressions = []
    for header in sorted(source_dir.glob("*.H")):
        text = header.read_text(errors="ignore")
        local = {}
        for match in re.finditer(r"^\s*#define\s+([A-Za-z_]\w*)\s+(.+)$", text, re.M):
            name, expr = match.group(1), match.group(2).strip()
            if re.fullmatch(r"-?\d+", expr):
                local.setdefault(name, int(expr))
                constants.setdefault(name, int(expr))
            else:
                expressions.append((name, expr))
        # Enum bodies: entries with explicit values reset the counter.
        # MSVC enums may carry an explicit underlying type
        # (`enum Name : char { ... }`), which fixes their storage size.
        # Enum bodies: scan preprocessor-stripped text so members inside
        # inactive branches (e.g. STRUCT_ROAD under #ifdef OBSOLETE) do
        # not inflate *_COUNT constants.
        for enum_match in re.finditer(
                r"enum\s+(?:class\s+)?(\w*)\s*(?::\s*([A-Za-z_][\w\s]*?))?\s*\{([^}]*)\}\s*(\w*)",
                strip_preprocessor(text), flags=re.S):
            enum_name, underlying, body = (enum_match.group(1) or enum_match.group(4),
                                           enum_match.group(2), enum_match.group(3))
            body = re.sub(r"//[^\n]*", "", body)
            body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
            body = "\n".join(line for line in body.splitlines() if not line.lstrip().startswith("#"))
            value = -1
            values = []
            for entry in body.split(","):
                entry = entry.strip()
                if not entry:
                    continue
                name, eq, expr = entry.partition("=")
                name = name.strip()
                if eq and re.match(r"^\s*-?\d+\s*$", expr):
                    value = int(expr)
                else:
                    value += 1
                local.setdefault(name, value)
                constants.setdefault(name, value)
                values.append(value)
            if enum_name and values:
                if ABI == "msvc":
                    # MSVC: explicit underlying type fixes the storage size;
                    # otherwise unscoped enums are int-sized (4 bytes).
                    _u = " ".join((underlying or "").split())
                    enum_sizes.setdefault(enum_name, {
                        "char": 1, "signed char": 1, "unsigned char": 1,
                        "short": 2, "signed short": 2, "unsigned short": 2,
                        "int": 4, "signed int": 4, "unsigned int": 4,
                        "long": 4, "signed long": 4, "unsigned long": 4,
                        "__int64": 8, "long long": 8,
                    }.get(_u, 4))
                    continue
                lo, hi = min(values), max(values)
                # Watcom packs enums to the smallest *unsigned* type when all
                # values are >= 0, signed otherwise.
                if lo >= 0:
                    enum_sizes.setdefault(enum_name, 1 if hi <= 255 else 2 if hi <= 65535 else 4)
                else:
                    enum_sizes.setdefault(enum_name, 1 if lo >= -128 and hi <= 127
                                          else 2 if lo >= -32768 and hi <= 32767 else 4)
        per_header[header.stem] = local
    # Evaluate expression #defines to a fixpoint (e.g. MAP_TOTAL_REGIONS).
    for _ in range(8):
        progressed = False
        for name, expr in expressions:
            if name in constants:
                continue
            value = eval_define_expr(expr, constants)
            if value is not None:
                constants[name] = value
                progressed = True
        if not progressed:
            break
    return constants, enum_sizes, per_header
def compute_layout(class_name, source_dir, cache, warnings, constants=None, enum_sizes=None, per_header=None, struct_cache=None):
    if class_name in cache:
        return cache[class_name]
    if constants is None:
        constants, enum_sizes, per_header = load_constants(source_dir)
    stem = class_name[:-5].upper() if class_name.endswith("Class") else class_name.upper()
    header = source_dir / (stem + ".H")
    if not header.exists():
        # Type classes and a few others live in shared headers (TYPE.H, ABSTRACT.H).
        for candidate in sorted(source_dir.glob("*.H")):
            if re.search(rf"\bclass\s+{re.escape(class_name)}\b\s*(?::|\{{)", candidate.read_text(errors="ignore")):
                header = candidate
                break
        else:
            raise KeyError(f"header for {class_name} not found")
    if per_header and header.stem in per_header:
        constants = {**constants, **per_header[header.stem]}
    text = strip_preprocessor(strip_comments(header.read_text(errors="ignore")))
    bases, body = find_class_body(text, class_name)
    if body is None:
        raise KeyError(f"class {class_name} definition not found in {header}")
    layout = layout_from_body(class_name, bases, body, source_dir, cache, warnings, constants, enum_sizes, per_header, struct_cache)
    cache[class_name] = layout
    return layout



def load_global_struct(alias, source_dir, cache, warnings, constants, enum_sizes, per_header, struct_cache):
    """Lay out a file-level `typedef struct { ... } Alias;` (e.g.
    TeamMissionStruct). Returns None if no such typedef exists."""
    if alias in struct_cache:
        return struct_cache[alias]
    for header in sorted(source_dir.glob("*.H")):
        text = strip_preprocessor(strip_comments(header.read_text(errors="ignore")))
        for match in re.finditer(r"typedef\s+struct\s+(\w*)\s*\{", text):
            depth, end = 0, None
            for i in range(match.end() - 1, len(text)):
                if text[i] == "{":
                    depth += 1
                elif text[i] == "}":
                    depth -= 1
                    if depth == 0:
                        end = i
                        break
            if end is None:
                continue
            trailing = re.match(r"\s*(\w+)\s*;?", text[end + 1:])
            if trailing and trailing.group(1) == alias:
                local_constants = constants
                if per_header and header.stem in per_header:
                    local_constants = {**constants, **per_header[header.stem]}
                layout = layout_from_body(alias, None, text[match.end():end], source_dir,
                                          cache, warnings, local_constants, enum_sizes,
                                          per_header, struct_cache)
                struct_cache[alias] = layout
                return layout
    return None


def layout_from_body(class_name, bases, body, source_dir, cache, warnings, constants, enum_sizes, per_header=None, struct_cache=None):
    if struct_cache is None:
        struct_cache = {}
    layout = Layout(class_name)
    offset = 0
    max_align = 1
    bitfield_unit_offset = None
    bitfield_used = 0
    # Polymorphic only if this class itself declares virtual functions:
    # a `virtual` inside a nested class body (e.g. StripClass::SelectClass)
    # must not count, or a spurious vptr would be added after the base.
    is_polymorphic = any("virtual" in stmt and not re.match(r"\s*class\s", stmt)
                         for stmt in split_statements(body))

    def align_up(value, align):
        return (value + align - 1) // align * align

    base_names = []
    if bases:
        for base in bases.split(","):
            base = re.sub(r"^(virtual\s+)?(public|protected|private)\s+", "", base.strip())
            base_names.append(base.split("<")[0].strip())
    # Watcom -Vt: the vtable pointer trails the first base class's data
    # (Read_Object fills it at base_size - 4, with base_size =
    # sizeof(AbstractClass) for every IOOBJ.CPP load). A polymorphic base
    # subobject already carries its vptr in its own layout; a polymorphic
    # derived class whose first base is not polymorphic gains one right
    # after that first base subobject. A root polymorphic class gains one
    # after its own fields (handled at the end of layout_from_body).
    for base_index, base_name in enumerate(base_names):
        base_layout = compute_layout(base_name, source_dir, cache, warnings, constants, enum_sizes, per_header)
        layout.synthetic_enums.update(base_layout.synthetic_enums)
        if base_layout.polymorphic:
            layout.polymorphic = True
        prefix_len = len(layout.fields)
        if ABI == "msvc" and base_layout.polymorphic:
            # MSVC places a single vtable pointer at offset 0 of the
            # most-derived object; a polymorphic base's own layout
            # carries it, so drop it here and let the chain add one
            # vptr at the start once all fields are laid out.
            # The base layout's offsets already reserve its own 4-byte
            # vptr slot at 0; that slot belongs to the most-derived
            # object, so shift base fields back by 4 on embed.
            layout.fields.extend({**f, "offset": f["offset"] - 4 + offset}
                                 for f in base_layout.fields if f["kind"] != "VTable")
            layout.base_chain.append((base_name, offset - 4, len(layout.fields) - prefix_len))
            offset += base_layout.total_size - 4
            if base_index > 0:
                warnings.append(class_name + ": multiple polymorphic bases; "
                                "single-vptr MSVC model assumed")
        else:
            layout.fields.extend({**f, "offset": f["offset"] + offset} for f in base_layout.fields)
            layout.base_chain.append((base_name, offset, len(layout.fields) - prefix_len))
            offset += base_layout.total_size
            max_align = max(max_align, 1)
            if ABI != "msvc" and base_index == 0 and is_polymorphic and not any(f["kind"] == "VTable" for f in layout.fields):
                layout.fields.append({"offset": offset, "size": 4, "kind": "VTable",
                                      "json_name": "", "count": 0, "enum_table": ""})
                offset += 4
                layout.base_chain[-1] = (*layout.base_chain[-1][:2], layout.base_chain[-1][2] + 1)

    local_layouts = {}
    # Pre-register nested typedef structs: `typedef struct [Name] { ... } Alias;`
    # (and the member form `typedef struct { ... } Name[COUNT];` handled below).
    for typedef_match in re.finditer(r"typedef\s+struct\s+(\w*)\s*\{", body):
        depth, end = 0, None
        for i in range(typedef_match.end() - 1, len(body)):
            if body[i] == "{":
                depth += 1
            elif body[i] == "}":
                depth -= 1
                if depth == 0:
                    end = i
                    break
        if end is None:
            continue
        trailing = re.match(r"\s*(\w+)\s*(\[[^\]]*\])?\s*;", body[end + 1:])
        if not trailing:
            continue
        alias, array_suffix = trailing.group(1), trailing.group(2)
        local_layouts[alias] = layout_from_body(
            f"{class_name}::{alias}", None, body[typedef_match.end():end],
            source_dir, cache, warnings, constants, enum_sizes, per_header, struct_cache)
        if array_suffix:
            count = parse_array_suffix(array_suffix, constants) or 0
            if not count:
                warnings.append(f"{class_name}: typedef-struct member '{alias}{array_suffix}' count unknown; skipped")
                continue
            offset = align_up(offset, 1)
            for element in range(count):
                stride = offset + element * local_layouts[alias].total_size
                layout.fields.extend({**f, "offset": f["offset"] + stride,
                                      "json_name": f"{alias}.{f['json_name']}"}
                                     for f in local_layouts[alias].fields if f["kind"] != "VTable")
            offset += local_layouts[alias].total_size * count
            max_align = max(max_align, local_layouts[alias].max_align)
    # Pre-register nested typedef enums: `typedef enum Name { ... } Name;`
    # inside this class (e.g. TriggerClass::ActionType). Members of that
    # type resolve to the qualified synthetic enum, not a global of the
    # same name.
    for enum_match in re.finditer(r"typedef\s+enum\s+(\w*)\s*\{([^}]*)\}\s*(\w*)", body, flags=re.S):
        enum_name = enum_match.group(1) or enum_match.group(3)
        if enum_name:
            layout.synthetic_enums[f"{class_name}::{enum_name}"] = _parse_enum_body(enum_match.group(2), constants)
    statements = split_statements(body)
    for stmt_index, statement in enumerate(statements):
        if "virtual" in statement and not re.match(r"\s*class\s", statement):
            layout.polymorphic = True
        nested_match = re.match(r"\s*class\s+([A-Za-z_]\w*)\s*(?::\s*([^{]+?))?\s*\{(.*)\}\s*([A-Za-z_]\w*(?:\s*\[[^\]]*\])*)?\s*;?\s*$",
                                statement, flags=re.S)
        if nested_match:
            nested_name = nested_match.group(1)
            nested_bases, nested_body = nested_match.group(2), nested_match.group(3)
            local_layouts[nested_name] = layout_from_body(
                f"{class_name}::{nested_name}", nested_bases, nested_body,
                source_dir, cache, warnings, constants, enum_sizes, per_header, struct_cache)
            # `} Column[COLUMNS];` - the definition itself declares a member.
            trailing = nested_match.group(4)
            if trailing:
                decl = re.match(r"([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*$", trailing.strip())
                if decl:
                    member_name, array_suffix = decl.group(1), decl.group(2)
                    count = 1
                    if array_suffix:
                        count = parse_array_suffix(array_suffix, constants) or 0
                        if not count:
                            warnings.append(f"{class_name}: nested member '{member_name}{array_suffix}' "
                                            "count not constant; skipped")
                            continue
                    nested = local_layouts[nested_name]
                    offset = align_up(offset, 1)
                    for element in range(count):
                        stride = offset + element * nested.total_size
                        layout.fields.extend({**f, "offset": f["offset"] + stride,
                                              "json_name": f"{member_name}.{f['json_name']}"}
                                             for f in nested.fields if f["kind"] != "VTable")
                    offset += nested.total_size * count
                    max_align = max(max_align, nested.max_align)
            continue
        union_match = re.match(r"\s*union\s*\{(.*)\}\s*([A-Za-z_]\w*)\s*;?\s*$", statement, flags=re.S)
        if union_match:
            # Union storage: max member size; bitfield members imply 4 bytes.
            inner = union_match.group(1)
            size = 4 if re.search(r":\s*\d+\s*;", inner) else 1
            for m in re.finditer(r"\b(unsigned char|char|short|unsigned short|int|unsigned|long|float)\b", inner):
                size = max(size, PRIMITIVES[m.group(1)][0])
            offset = align_up(offset, 1)
            layout.fields.append({"offset": offset, "size": size,
                                  "kind": "UInt32" if size == 4 else "UInt8",
                                  "json_name": union_match.group(2), "count": 0, "enum_table": ""})
            offset += size
            max_align = max(max_align, size)
            warnings.append(f"{class_name}: union '{union_match.group(2)}' approximated as {size} bytes")
            continue
        anon_enum = re.match(r"\s*enum\s*\{([^}]*)\}\s*([A-Za-z_]\w*)\s*;?\s*$", statement, flags=re.S)
        if anon_enum:
            # Anonymous enum member (e.g. DoorClass::State): pack like a
            # named enum, by value range, and register a synthetic enum
            # table so decoding can name the values.
            values, members, next_value = {}, {}, 0
            for part in anon_enum.group(1).split(","):
                part = part.strip()
                if not part:
                    continue
                member = part.split("=")[0].strip()
                if "=" in part:
                    rhs = part.split("=", 1)[1].strip().strip("()")
                    try:
                        next_value = int(rhs, 0)
                    except ValueError:
                        warnings.append(f"{class_name}: anonymous enum member "
                                                f"'{anon_enum.group(2)}' value '{rhs}' not a constant; skipped")
                        next_value = 0
                values[next_value] = member
                members[next_value] = member
                next_value += 1
            if values:
                if ABI == "msvc":
                    size = 4  # anonymous enums are int-sized under MSVC
                else:
                    lo, hi = min(values), max(values)
                    if lo >= 0:
                        size = 1 if hi <= 255 else 2 if hi <= 65535 else 4
                    else:
                        size = 1 if lo >= -128 and hi <= 127 else 2 if lo >= -32768 and hi <= 32767 else 4
                offset = align_up(offset, 1)
                enum_table = f"{class_name}::{anon_enum.group(2)}"
                layout.synthetic_enums[enum_table] = members
                layout.fields.append({"offset": offset, "size": size, "kind": "Enum",
                                      "json_name": anon_enum.group(2), "count": 0, "enum_table": enum_table})
                offset += size
                max_align = max(max_align, size)
            continue
        struct_def = re.match(r"\s*struct\s+(\w*)\s*\{(.*)\}\s*([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*;?\s*$",
                              statement, flags=re.S)
        if struct_def:
            # Inline struct used by value, e.g.
            # `struct { int AirDefense; ... } ZoneInfo[ZONE_COUNT];`
            # Lay out the body and splice its fields per element.
            inner_layout = layout_from_body(
                f"{class_name}::{struct_def.group(3)}", None, struct_def.group(2),
                source_dir, cache, warnings, constants, enum_sizes, per_header, struct_cache)
            if struct_def.group(1):
                local_layouts[struct_def.group(1)] = inner_layout
            count = 1
            if struct_def.group(4):
                count = parse_array_suffix(struct_def.group(4), constants) or 0
                if not count:
                    warnings.append(f"{class_name}: struct member '{struct_def.group(3)}{struct_def.group(4)}' "
                                    "count not constant; skipped")
                    continue
            offset = align_up(offset, 1)
            for element in range(count):
                stride = offset + element * inner_layout.total_size
                layout.fields.extend({**f, "offset": f["offset"] + stride,
                                      "json_name": f"{struct_def.group(3)}.{f['json_name']}"}
                                     for f in inner_layout.fields if f["kind"] != "VTable")
            offset += inner_layout.total_size * count
            max_align = max(max_align, inner_layout.max_align)
            continue
        parsed = parse_member(statement)
        if parsed is None:
            if "{" in statement and re.search(r"^\s*(struct|class)\s+\w+", statement.strip(), re.S):
                warnings.append(f"{class_name}: nested type skipped: {statement.strip()[:60]}")
            continue
        type_tokens, declarators, bit_width = parsed
        for declarator_name, array_suffix in declarators:
            if bit_width is not None:
                # Bitfield unit = declared type size (unsigned -> 4 bytes);
                # a run continues until the unit's bit capacity is exceeded.
                _bt = type_tokens.split()
                _unit = PRIMITIVES.get(" ".join(_bt), (4, 1))[0]
                if bitfield_unit_offset is None or bitfield_used + bit_width > _unit * 8:
                    bitfield_unit_offset = offset
                    offset = bitfield_unit_offset + _unit
                    bitfield_used = 0
                    bitfield_unit_size = _unit
                layout.fields.append({"offset": bitfield_unit_offset, "size": bitfield_unit_size,
                                      "kind": "Bitfield", "json_name": declarator_name,
                                      "count": bitfield_used, "enum_table": "", "width": bit_width})
                bitfield_used += bit_width
                continue
            bitfield_unit_offset = None
            bitfield_used = 0
            # Global typedef struct used by value (e.g. TeamMissionStruct):
            # splice its layout, expanding array elements individually.
            _bare = " ".join(w for w in type_tokens.split() if w not in ("const", "volatile"))
            if "*" not in type_tokens and _bare not in local_layouts:
                _struct = load_global_struct(_bare, source_dir, cache, warnings,
                                             constants, enum_sizes, per_header, struct_cache)
                if _struct is not None:
                    nested = _struct
                    count = 1
                    if array_suffix:
                        count = parse_array_suffix(array_suffix, constants) or 0
                        if not count:
                            warnings.append(f"{class_name}: struct-array member "
                                            f"'{declarator_name}{array_suffix}' count not constant; skipped")
                            continue
                    for element in range(count):
                        stride = offset + element * nested.total_size
                        layout.fields.extend({**f, "offset": f["offset"] + stride,
                                              "json_name": f"{declarator_name}.{f['json_name']}"}
                                             for f in nested.fields if f["kind"] != "VTable")
                    offset += nested.total_size * count
                    max_align = max(max_align, nested.max_align)
                    continue
            # Nested typedef struct used by value: splice its layout.
            if type_tokens.replace("const ", "").strip() in local_layouts and "*" not in type_tokens:
                nested = local_layouts[type_tokens.replace("const ", "").strip()]
                count = 1
                if array_suffix:
                    count = parse_array_suffix(array_suffix, constants) or 0
                    if not count:
                        warnings.append(f"{class_name}: typedef-struct member '{declarator_name}{array_suffix}' "
                                        "count not constant; skipped")
                        continue
                offset = align_up(offset, 1)
                for element in range(count):
                    stride = offset + element * nested.total_size
                    layout.fields.extend({**f, "offset": f["offset"] + stride,
                                          "json_name": f"{declarator_name}.{f['json_name']}"}
                                         for f in nested.fields if f["kind"] != "VTable")
                offset += nested.total_size * count
                max_align = max(max_align, nested.max_align)
                continue
            info = normalize_type(type_tokens, enum_sizes)
            if info is None:
                warnings.append(f"{class_name}: unsupported member type '{type_tokens}' "
                                f"for '{declarator_name}'; field skipped")
                continue
            kind, size, align, extra = info
            if kind == "NestedClass":
                if extra in local_layouts:
                    nested = local_layouts[extra]
                else:
                    try:
                        nested = compute_layout(extra, source_dir, cache, warnings, constants, enum_sizes, per_header)
                    except KeyError:
                        warnings.append(f"{class_name}: by-value class member '{declarator_name}' "
                                        f"({extra}) not found; field skipped")
                        continue
                count = 1
                if array_suffix:
                    count = parse_array_suffix(array_suffix, constants) or 0
                    if not count:
                        warnings.append(f"{class_name}: nested array '{declarator_name}{array_suffix}' "
                                        "count not constant; skipped")
                        continue
                offset = align_up(offset, 1)
                for element in range(count):
                    stride = offset + element * nested.total_size
                    layout.fields.extend({**f, "offset": f["offset"] + stride,
                                          "json_name": f"{declarator_name}.{f['json_name']}"}
                                         for f in nested.fields if f["kind"] != "VTable")
                offset += nested.total_size * count
                max_align = max(max_align, nested.max_align)
                continue
            count = 0
            if array_suffix:
                count = parse_array_suffix(array_suffix, constants) or 0
                if not count:
                    warnings.append(f"{class_name}: non-constant array '{declarator_name}{array_suffix}'; skipped")
                    continue
            offset = align_up(offset, 1)
            if count:
                layout.fields.append({"offset": offset, "size": size, "kind": kind + "Array",
                                      "json_name": declarator_name, "count": count,
                                      "enum_table": (f"{class_name}::{extra}" if f"{class_name}::{extra}" in layout.synthetic_enums else extra) if kind == "Enum" else ""})
                offset += size * count
            else:
                layout.fields.append({"offset": offset, "size": size, "kind": kind,
                                      "json_name": declarator_name, "count": 0,
                                      "enum_table": (f"{class_name}::{extra}" if f"{class_name}::{extra}" in layout.synthetic_enums else extra) if kind == "Enum" else ""})
                offset += size
            max_align = max(max_align, align)
    if ABI == "msvc" and (is_polymorphic or layout.polymorphic) \
            and not any(f["kind"] == "VTable" for f in layout.fields):
        # MSVC: one vtable pointer at offset 0 of the most-derived
        # object; shift every laid-out field by 4 to make room.
        for field in layout.fields:
            field["offset"] += 4
        layout.fields.insert(0, {"offset": 0, "size": 4, "kind": "VTable",
                                 "json_name": "", "count": 0, "enum_table": ""})
        offset += 4
        layout.msvc_vptr_shifted = True
    elif not base_names and is_polymorphic:
        # Root polymorphic class: vptr trails its own data (Watcom -Vt).
        layout.fields.append({"offset": offset, "size": 4, "kind": "VTable",
                              "json_name": "", "count": 0, "enum_table": ""})
        offset += 4
    if is_polymorphic or any(f["kind"] == "VTable" for f in layout.fields):
        layout.polymorphic = True
    layout.total_size = offset  # Watcom: no trailing class padding under 2-byte packing
    layout.max_align = max_align
    cache[class_name] = layout
    return layout


def _parse_enum_body(body, constants):
    values, next_value, seen = {}, 0, {}
    for part in body.split(","):
        part = part.strip()
        if not part:
            continue
        if "=" in part:
            member, rhs = (piece.strip() for piece in part.split("=", 1))
            if rhs.startswith("(") and rhs.endswith(")"):
                rhs = rhs[1:-1]
            value = None
            try:
                value = int(rhs, 0)
            except ValueError:
                if re.fullmatch(r"[0-9A-Za-z_~!<>+\-*/%()&|^ ]+", rhs) and all(
                        tok in constants or tok in seen or tok.isdigit()
                        for tok in re.findall(r"[A-Za-z_]\w*|\d+", rhs)):
                    try:
                        value = int(eval(rhs, {"__builtins__": {}}, {**constants, **seen}))
                    except Exception:
                        value = None
            if value is None:
                next_value = 0
                continue
            next_value = value
        else:
            member = part.split()[0]
        seen[member] = next_value
        if next_value not in values:
            values[next_value] = member
        next_value += 1
    return values


def extract_enums(source_dir, constants):
    """Map upstream enum name -> {ordinal: member name} for all named enums.

    `typedef enum ... } Name;` (global) definitions win over bare
    `enum { ... } Name;` nested-class enums of the same name (e.g.
    EventClass's queue EventType vs. the global trigger EventType).
    """
    enums = {}
    headers = [(h, strip_preprocessor(strip_comments(h.read_text(errors="ignore"))))
               for h in sorted(source_dir.glob("*.H"))]
    for global_only in (True, False):
        for _, text in headers:
            for match in re.finditer(
                    r"enum\s+(?:class\s+)?(\w*)\s*(?::\s*[A-Za-z_][\w\s]*?)?\s*\{([^}]*)\}\s*(\w*)",
                    text, flags=re.S):
                name = match.group(1) or match.group(3)
                if not name or name in enums:
                    continue
                # Global enums sit at brace depth 0; nested-class enums
                # (e.g. EventClass::EventType) sit inside a class body.
                depth = text[:match.start()].count("{") - text[:match.start()].count("}")
                if global_only != (depth == 0):
                    continue
                values = _parse_enum_body(match.group(2), constants)
                if values:
                    enums[name] = values
    return enums


def _cpp_str(value):
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def emit_header(layouts, source_dir, output_path, warnings, savegame_version, dll_api_version=None,
                base_layouts=None):
    """Emit a legacy schema header: ClassLayout data plus referenced EnumTables."""
    constants, _, _ = load_constants(source_dir)
    all_enums = extract_enums(source_dir, constants)
    for layout in layouts.values():
        all_enums.update(layout.synthetic_enums)
    referenced = set()
    for layout in layouts.values():
        for field in layout.fields:
            if field.get("enum_table"):
                referenced.add(field["enum_table"])
    if ABI == "msvc":
        getter, source_label = "Get_Remaster_Schema", "Remaster checkout in "
        abi_note = ("// Layouts model the 32-bit MSVC ABI (/Zp1, vtable pointer at",
                    "// offset 0 of the most-derived object, enums int-sized unless",
                    "// an explicit underlying type is declared).")
    else:
        getter, source_label = "Get_Td95_Schema", "TD95 checkout in "
        abi_note = ("// Layouts model the 32-bit Watcom ABI (-p1, vtable pointers trailing",
                    "// the first base class data, bitfield units sized by declared type).")
    lines = ["#pragma once", "",
             "// GENERATED by tools/td_legacy_save_schema_gen/gen_schema.py - do not edit by hand.",
             "// Source: " + source_label + str(source_dir),
             *abi_note,
             "// Validate against SAVEGAME_VERSION and real fixtures before relying",
             "// on them. Field JsonName values use upstream names; the converter",
             "// maps them to SaveGame_v1 keys.",
             '#include "legacy_schema.h"', "",
             "namespace LegacySaveParser {", ""]
    scalar_kinds = {"Int8", "Int16", "Int32", "UInt8", "UInt16", "UInt32",
                    "Int64", "UInt64", "Float32", "Bool", "Enum", "Target"}

    def emit_field_lines(fields, owner_name, indent="                "):
        """C++ initialisers for `fields`, at the offsets stored in the
        dicts (base-local for base blocks, absolute for own fields)."""
        out = []
        pending_group = None  # [offset, unit_size, [(name, bit_offset, width)]]
        def flush_group():
            nonlocal pending_group
            if pending_group is None:
                return
            off, unit, subs = pending_group
            out.append(indent + "{" + str(off) + "u, " + str(unit) + "u, FieldKind::BitfieldGroup, "
                       '"", "", 0u, FieldKind::Int32, {')
            for name, bit_off, width in subs:
                out.append(indent + "        {" + _cpp_str(name) + ", " + str(bit_off) + "u, "
                           + str(width) + 'u, "", std::nullopt},')
            out.append(indent + "}, std::nullopt},")
            pending_group = None
        for field in fields:
            kind = field["kind"]
            if kind == "VTable":
                continue
            if kind == "Bitfield":
                if pending_group is None or pending_group[0] != field["offset"]:
                    flush_group()
                    pending_group = [field["offset"], field["size"], []]
                pending_group[2].append((field["json_name"], field["count"], field.get("width", 1)))
                continue
            flush_group()
            # CodedPointer -> HouseOrdinal/TypeOrdinal remapping happens in
            # Make_Class_Layout, once offsets and the derived class are known.
            base = (indent + "{" + str(field["offset"]) + "u, " + str(field["size"]) + "u, "
                    + "FieldKind::" + kind + ", " + _cpp_str(field["json_name"]) + ", ")
            if kind in scalar_kinds:
                out.append(base + _cpp_str(field.get("enum_table", ""))
                           + ", 0u, FieldKind::Int32, {}, std::nullopt},")
            elif kind in ("CodedPointer", "HouseOrdinal", "TypeOrdinal"):
                out.append(base + '"", 0u, FieldKind::Int32, {}, std::nullopt},')
            elif kind == "CodedPointerArray":
                out.append(indent + "{" + str(field["offset"]) + "u, 4u, FieldKind::TargetArray, "
                           + _cpp_str(field["json_name"]) + ', "", ' + str(field["count"])
                           + "u, FieldKind::Int32, {}, std::nullopt},")
            elif kind == "Int8Array":
                out.append(indent + "{" + str(field["offset"]) + "u, 1u, FieldKind::CharBuffer, "
                           + _cpp_str(field["json_name"]) + ', "", ' + str(field["count"])
                           + "u, FieldKind::Int32, {}, std::nullopt},")
            elif kind.endswith("Array"):
                element = kind[:-5]
                out.append(indent + "{" + str(field["offset"]) + "u, " + str(field["size"]) + "u, "
                           "FieldKind::FixedArray, " + _cpp_str(field["json_name"]) + ", "
                           + _cpp_str(field.get("enum_table", "")) + ", " + str(field["count"])
                           + "u, FieldKind::" + element + ", {}, std::nullopt},")
            else:
                warnings.append(owner_name + ": unmapped generator kind '" + kind + "' for '"
                                + field["json_name"] + "'; field skipped")
        flush_group()
        return out

    # Shared base-class field blocks, emitted once at namespace scope
    # (base-local offsets) and spliced into every derived class via
    # Make_Class_Layout.
    used_bases = []
    for layout in layouts.values():
        for base_name, _delta, _count in layout.base_chain:
            if base_name not in used_bases:
                used_bases.append(base_name)
    lines.append("namespace {")
    for base_name in used_bases:
        lines.append("static const std::vector<FieldDescriptor> " + base_name.upper() + "_FIELDS = {")
        lines.extend(emit_field_lines(base_layouts[base_name].fields, base_name))
        lines.append("};")
    lines.append("} // namespace")
    lines.append("")
    lines.append(f"inline const LegacySchema& {getter}() {{")
    lines.append("    static const LegacySchema schema = [] {")
    lines.append("        LegacySchema s;")
    lines.append("        s.SaveGameVersion = 0x" + format(savegame_version, "X") + "u;")
    if dll_api_version is not None:
        lines.append("        s.DllApiVersion = 0x" + format(dll_api_version, "X") + "u;")
    lines.append("        s.Classes = {")
    for layout in layouts.values():
        # The MSVC end-of-layout vptr pass shifted base fields by +4 and
        # inserted a VTable entry at index 0, past the recorded deltas
        # and prefix length.
        shift = 4 if layout.msvc_vptr_shifted else 0
        prefix_len = sum(count for _name, _delta, count in layout.base_chain) + (1 if shift else 0)
        own_fields = layout.fields[prefix_len:]
        bases_args = ", ".join(
            "{" + "&" + base_name.upper() + "_FIELDS, " + str(delta + shift) + "}"
            for base_name, delta, _count in layout.base_chain)
        lines.append("            Make_Class_Layout(" + _cpp_str(layout.name) + ", "
                     + str(layout.total_size) + "u, 4u, {" + bases_args + "}, {")
        lines.extend(emit_field_lines(own_fields, layout.name))
        lines.append("            }),")
    lines.append("        };")
    # INI patch aliases from tiberiandawn/typeconverter.cpp: stripped
    # member name -> patch string TdTypeConverter expects.
    patch_aliases = {
        "HousesType": {"GOOD": "GOODGUY", "BAD": "BADGUY"},
        # PlayerColorType was renumbered between TD95 and NCO
        # (YELLOW->GOLD, RED->LTBLUE, AQUA->RED, ORANGE->GREEN, GREEN->ORANGE).
        "PlayerColorType": {"YELLOW": "GOLD", "RED": "LTBLUE", "AQUA": "RED",
                            "ORANGE": "GREEN", "GREEN": "ORANGE"},
        "StructType": {"GTOWER": "GTWR", "ATOWER": "ATWR", "OBELISK": "OBLI", "RADAR": "HQ",
                       "TURRET": "GUN", "CONST": "FACT", "REFINERY": "PROC", "STORAGE": "SILO",
                       "HELIPAD": "HPAD", "AIRSTRIP": "AFLD", "POWER": "NUKE",
                       "ADVANCED_POWER": "NUK2", "HOSPITAL": "HOSP", "BARRACKS": "PYLE",
                       "TANKER": "ARCO", "REPAIR": "FIX", "BIO_LAB": "BIO", "TEMPLE": "TMPL",
                       "MISSION": "MISS", "PUMP": "V19", "SANDBAG_WALL": "SBAG",
                       "CYCLONE_WALL": "CYCL", "BRICK_WALL": "BRIK", "BARBWIRE_WALL": "BARB",
                       "WOOD_WALL": "WOOD"},
    }
    for forced in ("HousesType", "StructType"):
        referenced.add(forced)
    # Enums whose legacy ordinals are identical to the corresponding NCO
    # enum type need no member-name enumeration: the parser casts the
    # stored ordinal to the C++ type and TdTypeConverter produces the
    # string (prefix stripping / INI patch aliases included). Quirky
    # enums keep by_ordinal tables instead: AnimType (NCO inserted 14 rot
    # animations before ANIM_SMOKE_M) and PlayerColorType (renumbered).
    converter_type_by_name = {
        "AircraftType": "AircraftType", "ArmorType": "ArmorType",
        "BSizeType": "BSizeType", "BStateType": "BStateType",
        "BulletType": "BulletType", "CloakType": "CloakType",
        "DirType": "DirType", "DoorClass::State": "DoorClass::DoorStateType",
        "DoType": "DoType", "EventType": "EventType",
        "FacingType": "FacingType", "HousesType": "HousesType",
        "InfantryType": "InfantryType", "LandType": "LandType",
        "MPHType": "MPHType", "MissionType": "MissionType",
        "MouseType": "MouseType", "OverlayType": "OverlayType",
        "RTTIType": "RTTIType", "RadioMessageType": "RadioMessageType",
        "SmudgeType": "SmudgeType", "SourceType": "SourceType",
        "SpeedType": "SpeedType", "StructType": "StructType",
        "TeamMissionType": "TeamMissionType", "TemplateType": "TemplateType",
        "TerrainType": "TerrainType", "TheaterType": "TheaterType",
        "TriggerClass::ActionType": "TriggerClass::ActionType",
        "TriggerClass::PersistantType": "TriggerClass::PersistantType",
        "UnitType": "UnitType", "VocType": "VocType",
        "VoxType": "VoxType", "WarheadType": "WarheadType",
        "WeaponType": "WeaponType",
    }
    lines.append("        s.Enums = {")
    for name in sorted(referenced):
        values = all_enums.get(name)
        if not values:
            warnings.append("enum table '" + name + "' referenced but not found in headers")
            continue
        if name in converter_type_by_name:
            # No by_ordinal / prefix / renames: resolution goes through
            # TdTypeConverter via EnumTable::converter_type.
            lines.append("            { " + _cpp_str(name) + ", {}, {}, \"\", 0, \"\", {}, "
                         + _cpp_str(converter_type_by_name[name]) + " },")
            continue
        # Common member-name prefix ending in '_' (e.g. "MISSION_").
        prefix = ""
        names = list(values.values())
        common = names[0]
        for member in names[1:]:
            while not member.startswith(common):
                common = common[:-1]
        if "_" in common:
            prefix = common[:common.rindex("_") + 1]
        lines.append("            { " + _cpp_str(name) + ", {")
        first_ordinal = min(values)
        for ordinal in sorted(values):
            lines.append("                " + _cpp_str(values[ordinal]) + ",")
        rename_entries = []
        for stripped, alias in patch_aliases.get(name, {}).items():
            if any(m == prefix + stripped for m in values.values()):
                rename_entries.append("{" + _cpp_str(stripped) + ", " + _cpp_str(alias) + "}")
        ordinals = ", ".join(str(o) + "u" if o >= 0 else str(o) for o in sorted(values))
        if rename_entries:
            lines.append("            }, {" + ", ".join(rename_entries) + "}, \"\", " + str(first_ordinal)
                         + ", " + _cpp_str(prefix) + ", {" + ordinals + '}, "" },')
        else:
            lines.append("            }, {}, \"\", " + str(first_ordinal) + ", " + _cpp_str(prefix)
                         + ", {" + ordinals + '}, "" },')
    lines.append("        };")
    lines.append("        return s;")
    lines.append("    }();")
    lines.append("    return schema;")
    lines.append("}")
    lines.append("} // namespace LegacySaveParser")
    Path(output_path).write_text("\n".join(lines) + "\n")


VERSION_CLASSES = [
    "AircraftClass", "AircraftTypeClass", "AnimClass", "AnimTypeClass",
    "BuildingClass", "BuildingTypeClass", "BulletClass", "BulletTypeClass",
    "HouseClass", "HouseTypeClass", "InfantryClass", "InfantryTypeClass",
    "OverlayClass", "OverlayTypeClass", "SmudgeClass", "SmudgeTypeClass",
    "TeamClass", "TeamTypeClass", "TemplateClass", "TemplateTypeClass",
    "TerrainClass", "TerrainTypeClass", "UnitClass", "UnitTypeClass",
    "MouseClass", "CellClass", "FactoryClass", "BaseClass", "LayerClass",
]


def main(argv):
    global ABI
    source_dir = Path(argv[1])
    output_path = Path(argv[2])
    if "--abi" in argv:
        ABI = argv[argv.index("--abi") + 1]
        if ABI not in ("watcom", "msvc"):
            print(f"ERROR: --abi must be watcom or msvc, got {ABI!r}", file=sys.stderr)
            return 1
    dll_api_version = None
    if "--dll-api-version" in argv:
        dll_api_version = int(argv[argv.index("--dll-api-version") + 1], 0)
    expected_version = None
    if "--validate-version" in argv:
        expected_version = int(argv[argv.index("--validate-version") + 1], 0)
    warnings: list[str] = []
    cache: dict[str, Layout] = {}
    layouts = {}
    for name in VERSION_CLASSES:
        try:
            layouts[name] = compute_layout(name, source_dir, cache, warnings)
        except KeyError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 1
    # Heap-saved classes not summed into SAVEGAME_VERSION (TriggerClass is
    # saved via its heap but absent from the version formula; ScoreClass is
    # decoded by fixed field layout in the converter, not via the schema).
    for name in ["TriggerClass"]:
        try:
            layouts[name] = compute_layout(name, source_dir, cache, warnings)
        except KeyError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 1
    emit_header(layouts, source_dir, output_path, warnings,
                expected_version if expected_version is not None else 44 + 0x01000003 + sum(
                    layouts[n].total_size for n in VERSION_CLASSES) + 512 + 56,
                dll_api_version=dll_api_version, base_layouts=cache)
    print(f"generated {output_path}")
    print("class total_size:")
    total = 0
    for name in VERSION_CLASSES:
        print(f"  {name}: {layouts[name].total_size}")
        total += layouts[name].total_size
    # TD95 formula: DESCRIP_MAX + 0x01000003 + Σsizeof + sizeof(BriefingText)[512]
    # + sizeof(Waypoint)[28 CELLs = 56]
    computed = 44 + 0x01000003 + total + 512 + 56
    print(f"computed SAVEGAME_VERSION: 0x{computed:X} (Σclasses={total})")
    if warnings:
        print(f"\n{len(warnings)} warnings (review before trusting layouts):")
        for warning in warnings:
            print("  -", warning)
    if expected_version is not None:
        status = "MATCH" if computed == expected_version else "MISMATCH"
        print(f"expected 0x{expected_version:X}: {status}")
        if computed != expected_version:
            return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
