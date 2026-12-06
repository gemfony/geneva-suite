################################################################################

#
# Driver of two convention tests (CODING-STYLE.md, section 4):
#
#   ClassTemplatesEndInT              a class template ends with T (4.3)
#   EnumeratorsNotRepeatingType       an enumerator of a scoped enum does not repeat its type's name (4.7)
#
# usage: CheckNamingConventions.py <class-templates|enumerators> <directory> [<directory> ...]
# Every C++ source under the directories is read; the exit status is 1 when a rule is broken, and every
# offence is printed with its file and line. A specialization (class name<...>) is not a declaration of
# its own, and an unscoped enum is exempt (its enumerators live in the enclosing scope).
#
################################################################################

import re
import sys
from pathlib import Path

SUFFIXES = (".hpp", ".h", ".cpp", ".cu", ".cuh")


def sources(roots):
    for root in roots:
        for path in sorted(Path(root).rglob("*")):
            if path.suffix in SUFFIXES and path.is_file():
                yield path


def strip_comments(text):
    """Blanks comments and string literals, keeping the offsets (and so the line numbers) intact."""
    out = []
    for m in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[^/"\']+|.', text, re.S):
        s = m.group(0)
        out.append(re.sub(r"[^\n]", " ", s) if s[0] in "/\"'" and len(s) > 1 else s)
    return "".join(out)


def line_of(text, offset):
    return text.count("\n", 0, offset) + 1


def class_templates(text):
    """(offset, name) of every class template declaration whose name does not end with T."""
    found = []
    for m in re.finditer(r"\btemplate\s*<", text):
        if re.search(r"[<,]\s*$", text[:m.start()]):
            continue  # a template template parameter, not a declaration
        depth, i = 1, m.end()
        while i < len(text) and depth:
            depth += {"<": 1, ">": -1}.get(text[i], 0)
            i += 1
        rest = re.match(r"\s*(?:\[\[[^\]]*\]\]\s*)*class\s+(?:alignas\([^)]*\)\s*)?([A-Za-z_][A-Za-z_0-9]*)\s*([<:{;]?)", text[i:])
        if not rest or rest.group(2) == "<":
            continue
        if not rest.group(1).endswith("T"):
            found.append((i, rest.group(1)))
    return found


def repeats(enumerator, type_name):
    flat = lambda x: x.replace("_", "").upper()
    return len(type_name) > 2 and flat(type_name) in flat(enumerator)


def scoped_enums(text):
    for m in re.finditer(r"\benum\s+(?:class|struct)\s+([A-Za-z_][A-Za-z_0-9]*)[^;{]*\{([^}]*)\}", text):
        yield m.start(), m.group(1), [e.strip().split("=")[0].strip() for e in m.group(2).split(",") if e.strip()]


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("class-templates", "enumerators"):
        print(__doc__ or "usage: CheckNamingConventions.py <class-templates|enumerators> <directory>...")
        return 2
    offences = []
    for path in sources(sys.argv[2:]):
        text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
        if sys.argv[1] == "class-templates":
            for offset, name in class_templates(text):
                offences.append("%s:%d: class template %s does not end with T" % (path, line_of(text, offset), name))
        else:
            for offset, name, enumerators in scoped_enums(text):
                for e in enumerators:
                    if repeats(e, name):
                        offences.append("%s:%d: enumerator %s repeats the name of %s" % (path, line_of(text, offset), e, name))
    for o in offences:
        print(o)
    print("%d offence(s)" % len(offences))
    return 1 if offences else 0


if __name__ == "__main__":
    sys.exit(main())
