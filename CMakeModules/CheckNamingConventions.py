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
# its own, and an unscoped enum is exempt (its enumerators live in the enclosing scope). A directory that
# does not exist or holds no source file ends the run with status 2 and a message: a search that finds
# nothing is broken, not clean.
#
################################################################################

import re
import sys
from pathlib import Path

SUFFIXES = (".hpp", ".h", ".cpp", ".cu", ".cuh")


def fail(message):
    """Ends the run with status 2: the check could not look, which is not the same as finding nothing."""
    print("error: " + message, file=sys.stderr)
    sys.exit(2)


def sources(roots):
    """Every C++ source under the directories; a missing directory or one without source is an error."""
    for root in roots:
        if not Path(root).is_dir():
            fail("no directory %s: the search is broken" % root)
        found = [p for p in sorted(Path(root).rglob("*")) if p.suffix in SUFFIXES and p.is_file()]
        if not found:
            fail("no source file under %s: the search is broken" % root)
        yield from found


def strip_comments(text):
    """Blanks comments and string literals, keeping the offsets (and so the line numbers) intact."""
    out = []
    for m in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[^/"\']+|.', text, re.S):
        s = m.group(0)
        out.append(re.sub(r"[^\n]", " ", s) if s[0] in "/\"'" and len(s) > 1 else s)
    return "".join(out)


def line_of(text, offset):
    return text.count("\n", 0, offset) + 1


def skip_parameters(text, start):
    """The offset after the template parameter list that opens at start (just after its '<'). A '<' or '>'
    inside parentheses (a default argument such as (sizeof(T) > 4)) belongs to an expression."""
    angle, paren, i = 1, 0, start
    while i < len(text) and angle:
        c = text[i]
        if c == "(":
            paren += 1
        elif c == ")":
            paren -= 1
        elif not paren and c == "<":
            angle += 1
        elif not paren and c == ">":
            angle -= 1
        i += 1
    return i


def skip_requires(text, start):
    """The offset after an optional requires-clause that begins at start. The constraint ends at a
    class-key outside any bracket, and never reaches past ';', '{' or a call (a function template)."""
    m = re.match(r"\s*requires\b", text[start:])
    if not m:
        return start
    angle, paren, i = 0, 0, start + m.end()
    while i < len(text):
        c = text[i]
        if c == "(":
            if not (paren or angle) and re.search(r"\w\s*$", text[start + m.end():i]):
                break
            paren += 1
        elif c == ")":
            paren -= 1
        elif not paren and c == "<":
            angle += 1
        elif not paren and c == ">":
            angle -= 1
        elif not (paren or angle) and (c in ";{}" or (re.match(r"(class|struct)\b", text[i:]) and not re.match(r"\w", text[i - 1]))):
            break
        i += 1
    return i


def class_templates(text):
    """(offset, name) of every class template declaration whose name does not end with T. The name is the
    last identifier of the head before ':', '{', ';' or 'final': an attribute, alignas() or an export macro
    in front of it does not count."""
    found = []
    for m in re.finditer(r"\btemplate\s*<", text):
        if re.search(r"[<,]\s*$", text[:m.start()]):
            continue  # a template template parameter, not a declaration
        i = skip_requires(text, skip_parameters(text, m.end()))
        key = re.match(r"\s*(?:\[\[[^\]]*\]\]\s*)*class\b", text[i:])
        if not key:
            continue
        head = re.match(r"[^{;:]*(?:::[^{;:]*)*", text[i + key.end():]).group(0)
        if "<" in head:
            continue  # a specialization
        head = re.sub(r"\[\[[^\]]*\]\]|\balignas\s*\([^)]*\)", " ", head)
        names = [n for n in re.findall(r"[A-Za-z_]\w*", head) if n != "final"]
        if names and not names[-1].endswith("T"):
            found.append((i, names[-1]))
    return found


def repeats(enumerator, type_name):
    flat = lambda x: x.replace("_", "").upper()
    return len(type_name) > 2 and flat(type_name) in flat(enumerator)


def scoped_enums(text):
    for m in re.finditer(r"\benum\s+(?:class|struct)\s+(?:\[\[[^\]]*\]\]\s*)*([A-Za-z_][A-Za-z_0-9]*)[^;{]*\{([^}]*)\}", text):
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
